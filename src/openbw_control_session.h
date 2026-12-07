#ifndef FABLE_OPENBW_CONTROL_SESSION_H
#define FABLE_OPENBW_CONTROL_SESSION_H

#include "actions.h"
#include "replay_saver.h"
#include "openbw_modern_replay.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <random>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace fable {

enum class control_game_mode { melee, one_on_one };

struct control_player {
    int slot;
    bwgame::race_t race;
    int force; // Raw replay force (0..4). This does not configure alliances.
    std::string name;
    int color = -1; // Displayed replay color ID, or -1 to retain the CHK color.
};

struct control_player_result {
    int victory_state = 0;
    int frame = -1;
};

// A small synchronous input boundary around the existing engine. Callers read
// state, submit one ordinary wire command at the current frame, then advance.
// No unit/resource setters, event system, or replay-specific recovery is added.
class control_session {
    struct control_actions : bwgame::action_functions {
        using bwgame::action_functions::action_functions;
        std::array<bwgame::replay_player_result, 8> results{};

        void on_victory_state(int owner, int value) override {
            results.at(owner).record(value, st.current_frame);
        }
    };

    std::unique_ptr<bwgame::game_player> game_ = std::make_unique<bwgame::game_player>();
    std::unique_ptr<bwgame::action_state> actions_ = std::make_unique<bwgame::action_state>();
    std::unique_ptr<control_actions> functions_;
    bwgame::replay_saver_state recording_;
    std::vector<uint8_t> map_;
    std::vector<uint8_t> submitted_;
    std::array<bool, 8> active_{};
    std::array<std::string, 12> recording_names_{};
    bool failed_ = false;
    bool legacy_commands_ = true;
    std::array<int, 8> explicit_colors_;
    bool legacy_colors_encodable_ = true;

    template<typename Encode>
    static void write_new_replay(const std::string& path, Encode encode) {
        namespace fs = std::filesystem;
        if (path.empty() || path.find('\0') != std::string::npos)
            throw std::invalid_argument("invalid replay output path");
        const fs::path destination = fs::absolute(path);
        if (fs::exists(fs::symlink_status(destination)))
            throw std::runtime_error("cannot create new replay '" + path + "': destination exists");

        // The stream is destroyed before its temporary name on every exception.
        struct temporary_recording {
            std::string name;
            bool created = false;
            ~temporary_recording() { if (created) std::remove(name.c_str()); }
        } temporary;
        bwgame::data_loading::file_writer<> out;
        out.filename = path.c_str();
        std::random_device random;
        const char* prefix = destination.filename().string().find('.') == 0 ? "_openbw-replay-" : ".openbw-replay-";
        do {
            temporary.name = (destination.parent_path() /
                (prefix + std::to_string(random()) + "-" + std::to_string(random()) + ".tmp")).string();
            out.f = std::fopen(temporary.name.c_str(), "wbx");
        } while (!out.f && errno == EEXIST);
        if (!out.f) throw std::runtime_error("cannot stage new replay '" + path + "': " + std::strerror(errno));
        temporary.created = true;

        encode(out);
        if (std::fflush(out.f) != 0 || std::ferror(out.f))
            throw std::runtime_error("failed to finish writing replay '" + path + "'");
        if (std::fclose(std::exchange(out.f, nullptr)) != 0)
            throw std::runtime_error("failed to close replay '" + path + "'");

#ifdef __APPLE__
        if (::renamex_np(temporary.name.c_str(), destination.c_str(), RENAME_EXCL) == 0) {
            temporary.created = false;
            return;
        }
        if (errno != ENOTSUP && errno != ENOSYS)
            throw std::system_error(errno, std::generic_category(), "cannot publish replay '" + path + "'");
#endif
        // A same-directory hard link atomically installs a completed file at a new name.
        fs::create_hard_link(temporary.name, destination);
    }

    void require_healthy() const {
        if (failed_) throw std::runtime_error("control session stopped after a malformed command or engine error");
    }

public:
    template<typename asset_loader>
    control_session(asset_loader&& load_asset, std::vector<uint8_t> map,
                    uint32_t seed, const std::vector<control_player>& players,
                    bwgame::unit_capacity_profile capacity = bwgame::unit_capacity_profile::legacy_1700(),
                    bwgame::projectile_capacity_profile projectiles = bwgame::projectile_capacity_profile::legacy_100(),
                    bwgame::visual_capacity_profile visuals = bwgame::visual_capacity_profile::legacy_2500_5000(),
                    bwgame::order_capacity_profile orders = bwgame::order_capacity_profile::legacy_2000(),
                    bwgame::lone_sprite_capacity_profile lone_sprites = bwgame::lone_sprite_capacity_profile::legacy_500(),
                    bwgame::fog_view_profile fog_view = bwgame::fog_view_profile::disabled())
        : control_session(std::forward<asset_loader>(load_asset), std::move(map), seed, players,
                          control_game_mode::melee, capacity, projectiles, visuals, orders, lone_sprites, fog_view) {}

    template<typename asset_loader>
    control_session(asset_loader&& load_asset, std::vector<uint8_t> map,
                    uint32_t seed, const std::vector<control_player>& players, control_game_mode mode,
                    bwgame::unit_capacity_profile capacity = bwgame::unit_capacity_profile::legacy_1700(),
                    bwgame::projectile_capacity_profile projectiles = bwgame::projectile_capacity_profile::legacy_100(),
                    bwgame::visual_capacity_profile visuals = bwgame::visual_capacity_profile::legacy_2500_5000(),
                    bwgame::order_capacity_profile orders = bwgame::order_capacity_profile::legacy_2000(),
                    bwgame::lone_sprite_capacity_profile lone_sprites = bwgame::lone_sprite_capacity_profile::legacy_500(),
                    bwgame::fog_view_profile fog_view = bwgame::fog_view_profile::disabled())
        : map_(std::move(map)) {
        if (map_.empty() || players.size() < 2 || players.size() > 8)
            throw std::invalid_argument("ladder control requires a map and two to eight players");
        if (mode != control_game_mode::melee && mode != control_game_mode::one_on_one)
            throw std::invalid_argument("unknown ladder control game mode");
        if (mode == control_game_mode::one_on_one &&
            (players.size() != 2 || players[0].force != 0 || players[1].force != 0))
            throw std::invalid_argument("standard One on One requires two players with unassigned forces");
        explicit_colors_.fill(-1);
        for (const auto& p : players) {
            if (p.slot < 0 || p.slot >= 8 || active_[p.slot] ||
                (int)p.race < 0 || (int)p.race > 2 || p.force < 0 || p.force > 4 ||
                p.color < -1 || p.color > 23)
                throw std::invalid_argument("invalid or duplicate ladder player");
            active_[p.slot] = true;
            explicit_colors_[p.slot] = p.color;
        }
        if (!fog_view.valid()) throw std::invalid_argument("invalid fog view profile");
        game_->init(std::forward<asset_loader>(load_asset));
        game_->st().unit_capacity = capacity;
        game_->st().projectile_capacity = projectiles;
        game_->st().visual_capacity = visuals;
        game_->st().order_capacity = orders;
        game_->st().lone_sprite_capacity = lone_sprites;
        game_->st().fog_view = fog_view;
        bwgame::game_load_functions loader(game_->st());
        loader.setup_info.victory_condition = 1;
        loader.setup_info.starting_units = 2; // Native Melee: workers plus resource depot.
        loader.setup_info.resource_type = 1;
        loader.setup_info.starting_minerals = 50;
        for (const auto& p : players) loader.setup_info.create_melee_units_for_player[p.slot] = true;
        // screp displays two unassigned Melee humans as teams 1 and 2 in
        // physical-slot order. Replay analysis already uses those derived
        // labels. Preserve the input force separately for the actual file.
        const bool two_unassigned = players.size() == 2 && players[0].force == 0 && players[1].force == 0;
        loader.load_map_data(map_.data(), map_.size(), [&] {
            auto& st = game_->st();
            st.lcg_rand_state = seed;
            for (size_t i = 0; i < 8; ++i) st.players[i].controller = bwgame::player_t::controller_closed;
            for (const auto& p : players) {
                st.players[p.slot].controller = bwgame::player_t::controller_occupied;
                st.players[p.slot].race = p.race;
                st.players[p.slot].force = p.force;
                if (two_unassigned)
                    st.players[p.slot].force = p.slot == std::min(players[0].slot, players[1].slot) ? 1 : 2;
            }
        });
        auto& st = game_->st();
        for (const auto& player : players) {
            const auto& units = st.player_units[player.slot];
            const bool has_depot = std::any_of(units.begin(), units.end(), [&](const bwgame::unit_t& unit) {
                return loader.ut_resource_depot(&unit) && loader.u_completed(&unit);
            });
            if (!has_depot)
                throw std::invalid_argument("ladder map did not place a starting resource depot for physical slot " +
                                            std::to_string(player.slot));
        }
        for (size_t i = 0; i < actions_->player_id.size(); ++i) actions_->player_id[i] = (int)i;
        functions_ = std::make_unique<control_actions>(st, *actions_);

        recording_.map_data = map_.data();
        recording_.map_data_size = map_.size();
        recording_.random_seed = seed; // The supplied seed, before map initialization consumes RNG.
        // OpenBW's saver calls the title field at 0x18 "player_name" and
        // the host field at 0x48 "game_name" in its shared replay header.
        recording_.player_name = "programmatic ladder game";
        recording_.game_name = players.front().name.substr(0, 24).c_str();
        recording_.map_tile_width = st.game->map_tile_width;
        recording_.map_tile_height = st.game->map_tile_height;
        recording_.active_player_count = (int)players.size();
        recording_.slot_count = (int)players.size();
        recording_.game_speed = 6;
        recording_.standard_one_on_one = mode == control_game_mode::one_on_one;
        recording_.game_type = recording_.standard_one_on_one ? 4 : 2;
        recording_.tileset = st.game->tileset_index;
        recording_.map_name = st.game->scenario_name;
        recording_.setup_info = loader.setup_info;
        recording_.players = st.players;
        // The existing replay reader applies these as indices into map colors.
        // Keeping the map's colors requires the identity permutation.
        for (size_t i = 0; i < 8; ++i) recording_.players[i].color = (int)i;
        std::array<int, 8> map_colors;
        for (size_t i = 0; i < map_colors.size(); ++i) map_colors[i] = st.players[i].color;
        for (const auto& p : players) {
            recording_.players[p.slot].force = p.force;
            if (p.color >= 0) {
                st.players[p.slot].color = p.color;
                // Legacy replay headers select one of the map's eight colors.
                // Keep the old encoding when the color ID itself is a valid index.
                if (p.color < 8 && map_colors[p.color] == p.color) {
                    recording_.players[p.slot].color = p.color;
                } else if (map_colors[p.slot] != p.color) {
                    const auto index = std::find(map_colors.begin(), map_colors.end(), p.color);
                    if (index == map_colors.end()) legacy_colors_encodable_ = false;
                    else recording_.players[p.slot].color = static_cast<int>(index - map_colors.begin());
                }
            }
            recording_.player_names[p.slot] = p.name.c_str();
            recording_names_[p.slot] = p.name;
        }
    }

    control_session(const control_session&) = delete;
    control_session& operator=(const control_session&) = delete;

    const bwgame::state& state() const { return game_->st(); }
    const bwgame::game_player& game() const { return *game_; }
    const bwgame::action_state& actions() const { return *actions_; }

    control_player_result player_result(int slot) const {
        require_healthy();
        if (slot < 0 || slot >= (int)active_.size() || !active_[slot])
            throw std::invalid_argument("result requires a configured player slot");
        const auto& result = functions_->results[slot];
        return {result.victory_state, result.frame};
    }

    // The recorder's framed command section, including legal rejected inputs.
    // Replay it with the original map, seed, players and capacity profiles.
    // These bytes are not a .rep container and carry no setup metadata.
    std::vector<uint8_t> recorded_commands() const {
        require_healthy();
        std::vector<uint8_t> bytes;
        for (const auto& block : recording_.history)
            bytes.insert(bytes.end(), block.begin(), block.end());
        return bytes;
    }

    // Packet includes its action byte but excludes player/frame framing.
    // False is a legal rejected attempt, which is still recorded. Malformed
    // packets stop the session: the engine dispatcher is not transactional.
    bool submit(int owner, const std::vector<uint8_t>& packet) {
        require_healthy();
        if (owner < 0 || owner >= 8 || !active_[owner])
            throw std::invalid_argument("command owner is not an active player");
        if (packet.empty() || packet.size() > 254)
            throw std::invalid_argument("one command must contain 1..254 bytes");
        if (packet[0] == 18 || packet[0] == 210)
            throw std::invalid_argument("cheat commands are not player controls for ladder games");
        const auto before_dispatch = actions_->action_dispatch_count;
        const auto before_reject = actions_->action_no_effect_count;
        const uint32_t frame = (uint32_t)state().current_frame;
        for (unsigned shift = 0; shift < 32; shift += 8) submitted_.push_back(uint8_t(frame >> shift));
        submitted_.push_back(uint8_t(packet.size() + 1));
        submitted_.push_back(uint8_t(owner));
        submitted_.insert(submitted_.end(), packet.begin(), packet.end());
        try {
            // Use the replay dispatcher itself, including its rejected-selection
            // bookkeeping, rather than duplicating read_action's surrounding logic.
            actions_->next_action_frame = state().current_frame;
            functions_->execute_actions(submitted_.data(), submitted_.data() + submitted_.size());
            if (actions_->action_dispatch_count != before_dispatch + 1 ||
                actions_->actions_data_position != submitted_.size())
                throw std::invalid_argument("packet must contain exactly one complete command");
            bwgame::replay_saver_functions(recording_).add_action(state().current_frame, owner, packet.data(), packet.size());
            if (packet[0] >= 96) legacy_commands_ = false;
        } catch (...) {
            failed_ = true;
            throw;
        }
        return actions_->action_no_effect_count == before_reject;
    }

    void advance_to(int frame) {
        require_healthy();
        if (frame < state().current_frame) throw std::invalid_argument("control sessions advance forward only");
        try {
            while (state().current_frame < frame) functions_->next_frame();
        } catch (...) {
            failed_ = true;
            throw;
        }
    }

    // Explicit experimental container export. All payloads come from this
    // healthy session, including rejected inputs and final-frame commands.
    // The native template is copied intact. Unsupported LMTS limits and
    // unimplemented BFIX/GCFG behavior remain unsupported by strict ingestion.
    // Dense same-frame commands are retained exactly; native playback of such
    // inputs needs separate verification (some clients dispatch stale payloads).
    // Requires zlib when used. This is not general modern-client certification.
    void save_experimental_modern_replay(const std::string& path,
                                        const experimental_modern_replay_template& settings) {
        require_healthy();
        if (state().unit_capacity != bwgame::unit_capacity_profile::experimental_remastered_3400() ||
            state().projectile_capacity != bwgame::projectile_capacity_profile::experimental_remastered_400() ||
            state().visual_capacity != bwgame::visual_capacity_profile::experimental_remastered_5000_10000() ||
            state().order_capacity != bwgame::order_capacity_profile::experimental_remastered_4000())
            throw std::runtime_error("experimental modern export requires explicit 3400/400/5000/10000/4000 profiles");
        if (state().current_frame == std::numeric_limits<int>::max())
            throw std::runtime_error("replay frame count is out of range");
        // Preserve the existing experimental five-pool export when the lone
        // profile is omitted. Selecting the new profile also binds its LMTS word.
        const uint32_t selected_lone = state().lone_sprite_capacity.is_legacy() ? 0
            : static_cast<uint32_t>(state().lone_sprite_capacity.lone_sprite_slots);
        if (!state().lone_sprite_capacity.valid())
            throw std::runtime_error("invalid lone sprite capacity profile");
        // LMTS binds storage capacity only. The fixed replay view remains an
        // explicit playback input; this exporter invents no view metadata.
        if (!state().fog_view.valid()) throw std::runtime_error("invalid fog view profile");
        const uint32_t selected_fog = state().fog_view.enabled()
            ? static_cast<uint32_t>(bwgame::fog_view_profile::fixed_view_capacity) : 0;
        modern_replay_detail::validate_template(settings, map_, {3400, 400, 5000, 10000, 4000}, selected_lone, selected_fog);
        for (size_t slot = 0; slot < explicit_colors_.size(); ++slot) {
            const int color = explicit_colors_[slot];
            if (color >= 0 && !modern_replay_detail::matches_cclr_color(settings.cclr.data() + slot * 16, color))
                throw std::invalid_argument("recorded CCLR does not encode the explicitly configured player color");
        }
        size_t size = 0;
        for (const auto& block : recording_.history) {
            size += block.size();
            modern_replay_detail::check_size(size);
        }
        const auto bytes = modern_replay_detail::encode_experimental(
            bwgame::replay_saver_functions(recording_).serialize_header(state().current_frame + 1),
            map_, recorded_commands(), recording_names_, {3400, 400, 5000, 10000, 4000}, settings, selected_lone, selected_fog);
        write_new_replay(path, [&](auto& out) { out.put_bytes(bytes.data(), bytes.size()); });
    }

    // The inherited saver cannot encode modern capacity/compatibility sections.
    // Export is deliberately limited to the legacy profile and legacy commands.
    // This creates an old-format .rep; official-client playback is not certified.
    void save_legacy_replay(const std::string& path) {
        require_healthy();
        if (!state().unit_capacity.is_legacy() || !state().projectile_capacity.is_legacy() ||
            !state().visual_capacity.is_legacy() || !state().order_capacity.is_legacy() ||
            !state().lone_sprite_capacity.is_legacy() || !state().fog_view.is_disabled() || !legacy_commands_)
            throw std::runtime_error("legacy replay export cannot preserve modern profiles or commands");
        if (state().current_frame == std::numeric_limits<int>::max())
            throw std::runtime_error("replay frame count is out of range");
        if (!legacy_colors_encodable_)
            throw std::runtime_error("legacy replay cannot encode the explicitly configured player colors on this map");
        // Completed frames 0..N are stored as a count of N+1.
        write_new_replay(path, [&](auto& out) {
            bwgame::replay_saver_functions(recording_).save_replay(state().current_frame + 1, out);
        });
    }
};

} // namespace fable

#endif
