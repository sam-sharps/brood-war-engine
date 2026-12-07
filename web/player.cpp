// Standalone WebAssembly entry points for the same replay reader, state and
// classic renderer used by the desktop browser. All positions are world pixels.
#include <emscripten/emscripten.h>
#include <chrono>
#include <exception>
#include <type_traits>
#include "ui/ui.h"
#include "experimental_sd_grey.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <unordered_map>

namespace bwgame::ui {
void log_str(a_string) {}
void fatal_error_str(a_string message) { throw std::runtime_error(message.c_str()); }
}

namespace {
#include "openbw_sd_frame_renderer.h"
#include "hd_scene.h"

struct asset_span {
    const uint8_t* data;
    size_t size;
};
std::unordered_map<std::string, asset_span> assets;
std::unique_ptr<bwgame::replay_player> player;
std::unique_ptr<frame_renderer> renderer;
std::vector<uint8_t> replay_bytes;
std::array<int, 12> opening_minerals;
std::vector<uint8_t> indexed;
std::vector<uint32_t> rgba;
std::vector<uint8_t> fog_alpha;
std::vector<int32_t> hd_commands;
std::vector<uint32_t> minimap;
std::vector<uint8_t> hit_pixels;
std::vector<size_t> sampled_x;
std::string last_error;
std::string state_string;

void load_asset(bwgame::a_vector<uint8_t>& output, bwgame::a_string path) {
    std::string key(path.c_str());
    for (char& c : key) c = c == '\\' ? '/' : char(std::tolower(static_cast<unsigned char>(c)));
    auto entry = assets.find(key);
    if (entry == assets.end()) throw std::runtime_error("Game asset missing: " + key);
    output.assign(entry->second.data, entry->second.data + entry->second.size);
}

#include "browser_input.h"

// A deep OpenBW state snapshot costs over 100 MB on wasm32. These short
// trials seek forward directly and rebuild from the replay on a backward seek.
void restart_replay() {
    renderer.reset();
    player.reset();
    player = std::make_unique<bwgame::replay_player>();
    player->init(load_asset);
    if (has_browser_input()) load_browser_input();
    else player->load_replay_data(replay_bytes.data(), replay_bytes.size());
    opening_minerals = player->st().total_minerals_gathered;
    if (has_browser_input()) apply_display_frame_commands();
    renderer = std::make_unique<frame_renderer>(player->st(), player->action_st, player->replay_st);
    bwgame::load_image_data(renderer->img, load_asset);
    load_sd_tileset_data(renderer->tileset_img, player->st().game->tileset_index, load_asset);
    renderer->init_creep_random(1);
}

template<typename F> int guarded(F work) {
    try { work(); return 1; }
    catch (const std::exception& error) { last_error = error.what(); }
    catch (...) { last_error = "Unknown engine exception"; }
    return 0;
}
}

extern "C" {
EMSCRIPTEN_KEEPALIVE const char* engine_error() { return last_error.c_str(); }

// pack stays allocated by the caller until the module is disposed.
EMSCRIPTEN_KEEPALIVE int install_assets(const uint8_t* pack, size_t size) {
    return guarded([&] {
        assets.clear();
        size_t pos = 0;
        while (pos < size) {
            if (size - pos < 6) throw std::runtime_error("Truncated game asset header");
            uint16_t name_size;
            uint32_t data_size;
            std::memcpy(&name_size, pack + pos, 2);
            std::memcpy(&data_size, pack + pos + 2, 4);
            pos += 6;
            if (name_size > size - pos || data_size > size - pos - name_size)
                throw std::runtime_error("Truncated game asset data");
            std::string name(reinterpret_cast<const char*>(pack + pos), name_size);
            pos += name_size;
            assets.emplace(std::move(name), asset_span{pack + pos, data_size});
            pos += data_size;
        }
    });
}

EMSCRIPTEN_KEEPALIVE void unload_replay() {
    renderer.reset();
    replay_bytes.clear();
    player.reset();
}

EMSCRIPTEN_KEEPALIVE int open_replay(const uint8_t* data, size_t size) {
    return guarded([&] {
        replay_bytes.assign(data, data + size);
        restart_replay();
    });
}

EMSCRIPTEN_KEEPALIVE int engine_frame() { return player->st().current_frame; }
EMSCRIPTEN_KEEPALIVE int advance_toward(int target, int max_steps) {
    return guarded([&] {
        target = std::clamp(target, 0, std::max(0, player->replay_st.end_frame - 1));
        if (target < player->st().current_frame) {
            const auto saved_vision = renderer->vision;
            restart_replay();
            renderer->vision = saved_vision;
        }
        for (int n = 0; player->st().current_frame < target && n < max_steps; ++n) player->next_frame();
        if (has_browser_input()) apply_display_frame_commands();
    });
}

EMSCRIPTEN_KEEPALIVE void set_vision(int slot) {
    renderer->vision.owner = slot >= 0 && slot < 8 ? slot : -1;
    renderer->vision.fog_mode = slot >= 0 ? "classic-mask" : "none";
}

// Bounds are a half-open rectangle of world pixels. Reuse the GRP decoder so
// transparent pixels, animation frames and horizontal flips match draw_view.
EMSCRIPTEN_KEEPALIVE int visible_unit_hit(uint32_t tag, int left, int top, int right, int bottom) {
    using namespace bwgame;
    auto& r = *renderer;
    auto* unit = r.get_unit_by_tag32(tag);
    if (!unit || r.s_hidden(unit->sprite) || !r.sprite_visible_for_perspective(unit->sprite)) return 0;
    const int owner = r.vision.owner;
    if (owner >= 0 && unit->owner != owner && r.unit_is_undetected(unit, owner)) return 0;
    const bool friendly = owner < 0 || unit->owner == owner ||
        (unit->owner < 8 && player->st().alliances[owner][unit->owner] != 0);
    const bool remembered = unit->owner >= 8 && r.ut_resource(unit);
    for (const auto* image : ptr(unit->sprite->images)) {
        if (r.i_flag(image, image_t::flag_hidden) || image->modifier == 10) continue;
        if (image != unit->sprite->main_image && !r.i_flag(image, image_t::flag_clickable)) continue;
        const auto pos = r.get_image_map_position(image);
        const auto& frame = image->grp->frames.at(image->frame_index);
        const int x0 = std::max(0, left - pos.x), y0 = std::max(0, top - pos.y);
        const int x1 = std::min<int>(frame.size.x, right - pos.x);
        const int y1 = std::min<int>(frame.size.y, bottom - pos.y);
        if (x1 <= x0 || y1 <= y0) continue;
        const int width = frame.size.x;
        hit_pixels.resize(width * frame.size.y);
        bool hit = false;
        draw_frame(frame, r.i_flag(image, image_t::flag_horizontally_flipped), hit_pixels.data(),
            width, x0, y0, x1, y1, [&](uint8_t, uint8_t& pixel) -> uint8_t {
                if (!hit) {
                    const int offset = int(&pixel - hit_pixels.data());
                    const xy world{pos.x + offset % width, pos.y + offset / width};
                    hit = friendly || (remembered ? r.terrain_level_at(world) : r.sight_level_at(world)) > 0;
                }
                return 0;
            });
        if (hit) return 1;
    }
    return 0;
}

// Average samples of each unique terrain tile once when a replay opens.
EMSCRIPTEN_KEEPALIVE const uint32_t* minimap_terrain() {
    if (!guarded([&] {
        auto& tileset = renderer->tileset_img;
        const auto& tiles = player->st().tiles_mega_tile_index;
        std::unordered_map<size_t, uint32_t> colors;
        minimap.resize(tiles.size());
        for (size_t i = 0; i < tiles.size(); ++i) {
            auto entry = colors.try_emplace(tiles[i]);
            if (entry.second) {
                std::array<uint8_t, 32 * 32> indices{};
                draw_tile(tileset, tiles[i], indices.data(), 32, 0, 0, 32, 32);
                unsigned rgb[3]{};
                for (int y = 2; y < 32; y += 4)
                    for (int x = 2; x < 32; x += 4)
                        for (int c = 0; c != 3; ++c)
                            rgb[c] += tileset.wpe[indices[y * 32 + x] * 4 + c];
                entry.first->second = (rgb[0]/64) | ((rgb[1]/64) << 8) | ((rgb[2]/64) << 16) | 0xff000000;
            }
            minimap[i] = entry.first->second;
        }
    })) return nullptr;
    return minimap.data();
}

EMSCRIPTEN_KEEPALIVE const uint8_t* minimap_fog() {
    const auto& st = player->st();
    const int slot = renderer->vision.owner;
    fog_alpha.resize(st.tiles.size());
    for (size_t i = 0; i < st.tiles.size(); ++i) {
        const auto& tile = st.tiles[i];
        fog_alpha[i] = slot < 0 || renderer->tile_visible_for_owner(tile, slot) ? 0
            : renderer->tile_explored_for_owner(tile, slot) ? 128 : 255;
    }
    return fog_alpha.data();
}

EMSCRIPTEN_KEEPALIVE const char* engine_state() {
    if (!guarded([&] {
        auto& st = player->st();
        std::ostringstream out;
        out << "{\"frame\":" << st.current_frame << ",\"endFrame\":" << std::max(0, player->replay_st.end_frame - 1)
            << ",\"mapWidth\":" << st.game->map_width << ",\"mapHeight\":" << st.game->map_height << ",\"players\":[";
        bool first = true;
        for (int slot = 0; slot < 8; ++slot) {
            const auto& p = st.players[slot];
            const int race = int(p.race);
            if (!p.initially_active || race >= 3) continue;
            if (!first) out << ',';
            first = false;
            out << "{\"slot\":" << slot << ",\"race\":" << std::quoted(race == 0 ? "Zerg" : race == 1 ? "Terran" : "Protoss");
            if (size_t(p.color) < renderer->img.player_minimap_colors.size()) {
                const auto& palette = renderer->tileset_img.wpe;
                const auto color = renderer->img.player_minimap_colors[p.color] * 4;
                out << ",\"minimapColor\":\"rgb(" << int(palette[color]) << ',' << int(palette[color+1])
                    << ',' << int(palette[color+2]) << ")\"";
            }
            // Workers in refineries and transports are absent from the map's sprite list.
            const auto& completed = st.completed_unit_counts[slot];
            const int workers = completed[bwgame::UnitTypes::Terran_SCV] +
                completed[bwgame::UnitTypes::Protoss_Probe] + completed[bwgame::UnitTypes::Zerg_Drone];
            out << ",\"name\":" << std::quoted(player->replay_st.player_name[slot].c_str()) << ",\"minerals\":" << st.current_minerals[slot]
                << ",\"completedWorkers\":" << workers
                << ",\"mineralsMined\":" << st.total_minerals_gathered[slot] - opening_minerals[slot]
                << ",\"gas\":" << st.current_gas[slot] << ",\"supplyUsed\":" << (int(st.supply_used[slot][race].raw_value) + 1) / 2
                << ",\"supplyCap\":" << std::min(200,(int(st.supply_available[slot][race].raw_value) + 1) / 2) << '}';
        }
        out << "],\"units\":[";
        first = true;
        for (const auto& u : st.visible_units) {
            if (!u.sprite || !u.unit_type || (u.unit_type->flags & bwgame::unit_type_t::flag_turret)) continue;
            const auto slot = renderer->vision.owner;
            if (slot >= 0 && (!renderer->sprite_visible_for_perspective(u.sprite) ||
                (u.owner != slot && renderer->unit_is_undetected(&u, slot)))) continue;
            if (!first) out << ',';
            first = false;
            const auto box = renderer->unit_sprite_bounding_box(&u);
            out << '[' << renderer->get_unit_tag32(&u) << ',' << int(u.unit_type->id) << ',' << u.owner << ','
                << u.sprite->position.x << ',' << u.sprite->position.y << ',' << (u.hp.raw_value+255)/256
                << ',' << (u.unit_type->hitpoints.raw_value+255)/256 << ',' << box.from.x << ',' << box.from.y
                << ',' << box.to.x << ',' << box.to.y << ',' << bool(u.unit_type->flags & bwgame::unit_type_t::flag_building)
                << ',' << bool(u.unit_type->flags & bwgame::unit_type_t::flag_resource) << ',' << renderer->u_completed(&u) << ',' << u.kill_count
                << ',' << (renderer->ut_resource(&u) ? int(u.building.resource.resource_count) : -1)
                << ',' << (renderer->u_completed(&u) ? 0 : u.remaining_build_time)
                << ',' << (u.owner < 8 ? renderer->unit_armor(&u).integer_part() : 0)
                << ',' << int(u.order_type->id) << ',' << u.unit_type->placement_size.x << ','
                << u.unit_type->placement_size.y;
            if ((slot < 0 || slot == u.owner) && renderer->unit_provides_space(&u)) {
                out << ",[";
                bool first_passenger = true;
                for (const auto* passenger : renderer->loaded_units(&u)) {
                    if (!first_passenger) out << ',';
                    out << int(passenger->unit_type->id);
                    first_passenger = false;
                }
                out << ']';
            }
            out << ']';
        }
        out << "]}";
        state_string = out.str();
    })) return nullptr;
    return state_string.c_str();
}

EMSCRIPTEN_KEEPALIVE const int32_t* hd_scene(int left, int top, int width, int height, int with_tiles) {
    if (!guarded([&] { build_hd_scene(*renderer, left, top, width, height, with_tiles, hd_commands); })) return nullptr;
    return hd_commands.data();
}

EMSCRIPTEN_KEEPALIVE const uint32_t* draw_view(int left, int top, int width, int height, int pixels_w, int pixels_h) {
    if (!guarded([&] {
        auto& r = *renderer;
        if (width < 1 || height < 1 || pixels_w < 1 || pixels_h < 1 ||
            width > int(player->st().game->map_width) || height > int(player->st().game->map_height) ||
            left < 0 || top < 0 || left+width > int(player->st().game->map_width) || top+height > int(player->st().game->map_height) ||
            pixels_w > 4096 || pixels_h > 4096) throw std::runtime_error("Invalid render viewport");
        r.screen_pos = {left, top};
        r.view_width = r.screen_width = width;
        r.view_height = r.screen_height = height;
        indexed.assign(size_t(width)*height, 0);
        r.draw_tiles(indexed.data(), width);
        r.apply_classic_fog_mask(indexed.data(), width);
        r.draw_sprites(indexed.data(), width);
        uint32_t colors[256];
        const auto& wpe = r.tileset_img.wpe;
        for (int i = 0; i < 256; ++i)
            colors[i] = uint32_t(wpe[i*4]) | (uint32_t(wpe[i*4+1])<<8) | (uint32_t(wpe[i*4+2])<<16) | 0xff000000u;
        rgba.resize(size_t(pixels_w)*pixels_h);
        sampled_x.resize(pixels_w);
        for (int x = 0; x < pixels_w; ++x) sampled_x[x] = ((2*x+1)*width)/(2*pixels_w);
        for (int y = 0; y < pixels_h; ++y) {
            const auto* row = indexed.data() + (((2*y+1)*height)/(2*pixels_h))*width;
            for (int x = 0; x < pixels_w; ++x) rgba[size_t(y)*pixels_w+x] = colors[row[sampled_x[x]]];
        }
    })) return nullptr;
    return rgba.data();
}
}
