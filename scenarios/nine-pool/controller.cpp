// Fixed two-player policies for the ASL 22 9-pool scouting comparisons.
#include "openbw_rush_opening.h"
#include "installed_game_data.h"
#include "nine_pool_recording.h"
#include "staged_nine_pool.h"
#include "staged_terran_expand.h"
#include <array>
#include <climits>

namespace {
using namespace fable::opening;
constexpr int end_frame = 7500;

struct Start {
    xy center;
    Gate entrance;
};
xy middle(Gate g) {
    return (g.a + g.b) / 2;
}
xy scale_to(xy v, int pixels) {
    return v * pixels / std::max({std::abs(v.x), std::abs(v.y), 1});
}
xy normal(Gate g, int amount) {
    return scale_to({g.a.y - g.b.y, g.b.x - g.a.x}, amount);
}

// Mirror the ground portion of OpenBW reveal_sight_at, without modifying visibility.
// The minimum mask seeds propagation; taller tiles still become visible but obscure
// the tiles behind them. Terrain is the only remaining filter for a single viewer.
bool sight_at(const Opening &m, Unit scv, xy target) {
    const auto &st = m.game.state();
    xy src = scv->sprite->position / 32, dst = target / 32;
    int range = m.fn().unit_sight_range(scv) / 32;
    xy offset = dst - src;
    if (std::max(std::abs(offset.x), std::abs(offset.y)) > range + 1)
        return false;
    int h = m.fn().get_ground_height_at(scv->sprite->position);
    int mask = tile_t::flag_very_high | (h < 2 ? tile_t::flag_high : 0) | (h < 1 ? tile_t::flag_middle : 0);
    auto &s = st.game->sight_values.at(range);
    std::array<bool, 625> pass{};
    for (int i = 0; i < s.min_mask_size + s.ext_masked_count; ++i) {
        const auto &node = s.maskdat[i];
        if (i >= s.min_mask_size && !pass[node.prev] && (node.prev2 == size_t(-1) || !pass[node.prev2]))
            continue;
        xy p = src + xy{node.x, node.y};
        if (p.x < 0 || p.y < 0 || p.x >= int(st.game->map_tile_width) || p.y >= int(st.game->map_tile_height))
            continue;
        if (dst == p)
            return true;
        pass[i] = !(st.tiles[p.y * st.game->map_tile_width + p.x].flags & mask);
    }
    return false;
}

struct Scout {
    uint32_t tag = 0;
    int sent = -1, sight = -1, next = 0;
    xy destination{-1, -1};
    std::vector<int> sweep;
};
struct Trial : Opening {
    std::string opener, route, block;
    int last_frame = end_frame;
    std::map<std::string, xy> bookmark_positions;
    std::vector<Start> starts;
    Structure second_depot, natural_cc;
    int drones = 0, overlord = -1, first_seen = -1, enemy_known = -1, pool_seen = -1;
    int exit_frame = -1, foot = -1, main_breach = -1, first_marine = -1, marine_at_foot = -1, living_at_end = 0;
    int block_order = -1, block_in_place = -1, ground_length, block_max_ready = 0;
    xy natural, detour, deep_target, rally;
    std::vector<Gate> zerg_gates;
    int workers_lost_25s = -1, marines_lost_25s = -1;
    std::array<Scout, 2> scouts;
    uint32_t staged = 0;
    std::map<uint32_t, int> ling_stage;
    std::map<uint32_t, xy> blockers;
    std::set<uint32_t> workers_seen, workers_dead, marines_seen, marines_dead;

    Trial(Session &g, int z, int t, const std::vector<Gate> &gates, std::ostream &log, std::istream &layout,
          std::string opener, std::string route, std::string block, std::vector<Gate> source_gates)
        : Opening(g, z, t, gates, log), opener(opener), route(route), block(block),
          second_depot{Type::Terran_Supply_Depot, t}, natural_cc{Type::Terran_Command_Center, t},
          zerg_gates(std::move(source_gates)) {
        additional_buildings = {&second_depot, &natural_cc};
        Start start;
        while (layout >> start.center.x >> start.center.y >> start.entrance.a.x >> start.entrance.a.y >>
               start.entrance.b.x >> start.entrance.b.y)
            starts.push_back(start);
        if (starts.at(z).center != zerg_start || starts.at(t).center != terran_start)
            throw std::runtime_error("layout start does not match session");
        const Gate zerg_gate = zerg_gates.front();
        deep_target = walk_point(terran_start + scale_to(middle(gates.front()) - terran_start, 84));
        rally = walk_point(middle(gates.front()) + normal(gates.front(), 112));
        ground_length = fn().long_path_distance(middle(zerg_gate), middle(gates.front()));
        const xy base_delta = middle(gates.front()) - middle(zerg_gate);
        int side = route == "left" ? 1 : -1;
        detour =
            walk_point((middle(zerg_gate) + middle(gates.front())) / 2 +
                       scale_to({-base_delta.y, base_delta.x},
                                side * int(std::min(g.state().game->map_width, g.state().game->map_height)) / 5));
        natural = natural_for(starts.at(t));
        for (int i = 0; i < int(starts.size()); ++i)
            if (i != t)
                scouts[0].sweep.push_back(i);
        std::sort(scouts[0].sweep.begin(), scouts[0].sweep.end(), [&](int a, int b) {
            int da = fn().long_path_distance(terran_start, starts[a].center),
                db = fn().long_path_distance(terran_start, starts[b].center);
            return std::tie(da, a) < std::tie(db, b);
        });
        scouts[1].sweep = scouts[0].sweep;
        std::reverse(scouts[1].sweep.begin(), scouts[1].sweep.end());
    }
    virtual ~Trial() = default;
    virtual bool reserve_barracks_scout() const { return scouts[1].sent < 0; }
    virtual void rally_marine(Unit marine) { attack_move(marine, rally); }
    virtual void report_scout_policy() const {}
    xy natural_for(const Start &start) const {
        // The natural is the nearest non-main geyser by ground route from the home ramp.
        Unit best = nullptr;
        int best_len = INT_MAX;
        for (auto u : units(11, Type::Resource_Vespene_Geyser)) {
            xy pos = u->sprite->position;
            if (dist2(pos, start.center) < 460 * 460)
                continue;
            int len = fn().long_path_distance(middle(start.entrance), pos);
            if (len < best_len) {
                best_len = len;
                best = u;
            }
        }
        if (!best)
            throw std::runtime_error("natural gas not found");
        std::vector<std::pair<int, xy>> fields;
        for (auto &m : game.state().player_units[11])
            if (m.sprite && fn().unit_is_mineral_field(&m))
                fields.emplace_back(dist2(m.sprite->position, best->sprite->position), m.sprite->position);
        std::sort(fields.begin(), fields.end(), [](auto a, auto b) {
            return std::tie(a.first, a.second.x, a.second.y) < std::tie(b.first, b.second.x, b.second.y);
        });
        xy centroid = best->sprite->position * 2;
        for (int i = 0; i < 6; ++i)
            centroid += fields.at(i).second;
        return centroid / 8;
    }
    xy walk_point(xy want) const { return walk_point_from(want, zerg_start); }
    xy walk_point_from(xy want, xy origin) const {
        int best = INT_MAX;
        xy result{};
        auto search = [&](int x0, int y0, int x1, int y1) {
            for (int y = y0; y < y1; y += 16) {
                for (int x = x0; x < x1; x += 16) {
                    xy p{x, y};
                    int d = dist2(want, p);
                    if (d < best && fn().is_walkable(p) && fn().is_walkable(p + xy{8, 0}) &&
                        fn().is_walkable(p + xy{-8, 0}) && fn().is_walkable(p + xy{0, 8}) &&
                        fn().is_walkable(p + xy{0, -8}) && fn().is_reachable(origin, p)) {
                        best = d;
                        result = p;
                    }
                }
            }
        };
        int width = game.state().game->map_width, height = game.state().game->map_height;
        search(std::max(12, want.x - 416), std::max(12, want.y - 416), std::min(width - 12, want.x + 417),
               std::min(height - 12, want.y + 417));
        // A flank can fall outside the map or on a large plateau. Use the nearest reachable ground.
        if (best == INT_MAX)
            search(16, 16, width - 12, height - 12);
        if (best == INT_MAX)
            throw std::runtime_error("no reachable waypoint");
        return result;
    }
    Unit by_tag(const std::vector<Unit> &us, uint32_t tag) const {
        for (auto u : us)
            if (id(u) == tag)
                return u;
        return nullptr;
    }
    Unit pick_worker(xy near) const {
        Unit best = nullptr;
        for (auto w : units(terran, Type::Terran_SCV)) {
            if (!done(w) || reserved(w) || (reserve_barracks_scout() && id(w) == racks.builder))
                continue;
            if (!best || dist2(w->sprite->position, near) < dist2(best->sprite->position, near))
                best = w;
        }
        return best;
    }
    void assign(Unit w) {
        assigned_workers.insert(id(w));
        mining.erase(id(w));
    }
    void attack_move(Unit u, xy goal) {
        select(u);
        Packet cmd{21};
        word(cmd, goal.x);
        word(cmd, goal.y);
        word(cmd, 0);
        word(cmd, int(Type::None));
        cmd.push_back(uint8_t(Orders::AttackMove));
        cmd.push_back(0);
        command(u->owner, "attack-move", cmd);
    }
    virtual void control_scouts(const std::vector<Unit> &workers, const std::vector<Unit> &lings) {
        if (enemy_known < 0)
            for (auto h : units(zerg, Type::Zerg_Hatchery))
                if (h->sprite->visibility_flags & (1 << terran))
                    enemy_known = frame();
        if (pool_seen < 0)
            for (auto p : units(zerg, Type::Zerg_Spawning_Pool))
                if (p->sprite->visibility_flags & (1 << terran))
                    pool_seen = frame();
        for (size_t i = 0; i < scouts.size(); ++i) {
            auto &s = scouts[i];
            if (s.sent < 0 && ((i == 0 && supply(terran) >= 12) || (i == 1 && racks.complete >= 0))) {
                Unit w = i ? by_tag(workers, racks.builder) : pick_worker(terran_start);
                if (w && (i == 1 || !assigned_workers.count(id(w)))) {
                    s.tag = id(w);
                    s.sent = frame();
                    sight_audit::scout[i] = s.tag;
                    bookmark_positions[i ? "racks_scout_sent" : "scout12_sent"] = w->sprite->position;
                    assign(w);
                }
            }
            Unit w = by_tag(workers, s.tag);
            if (!w)
                continue;
            for (auto ling : lings)
                if (done(ling) && s.sight < 0 && (ling->sprite->visibility_flags & (1 << terran)) &&
                    sight_at(*this, w, ling->sprite->position))
                    s.sight = frame();
            xy dest;
            if (enemy_known >= 0)
                dest = middle(zerg_gates.front()) + normal(zerg_gates.front(), i ? -48 : 96);
            else {
                while (s.next < int(s.sweep.size()) &&
                       (fn().tile_visibility(starts[s.sweep[s.next]].center) & (1 << terran)))
                    ++s.next;
                if (s.next >= int(s.sweep.size()))
                    continue;
                dest = starts[s.sweep[s.next]].center;
            }
            if (dest != s.destination) {
                move(w, dest);
                s.destination = dest;
            }
        }
    }
    void block_ramp(const std::vector<Unit> &workers) {
        if (block == "none" || (block == "seen" && first_seen < 0 && pool_seen < 0) ||
            (block == "early" && pool.start < 0))
            return;
        auto foot_gate = gates.front();
        // Three workers abreast just inside the ramp, with completed Marines rallied behind them.
        xy line = scale_to(foot_gate.b - foot_gate.a, 22);
        xy mid = middle(foot_gate) + normal(foot_gate, 64);
        if (block_order < 0) {
            block_order = frame();
            bookmark_positions["block_order"] = mid;
            for (int lane : {0, -1, 1}) {
                auto goal = walk_point(mid + line * lane);
                auto w = pick_worker(goal);
                if (!w)
                    continue;
                assign(w);
                blockers[id(w)] = goal;
                move(w, goal);
            }
        }
        int ready = 0;
        for (auto [tag, pos] : blockers)
            if (auto w = by_tag(workers, tag)) {
                if (dist2(w->sprite->position, pos) <= 20 * 20) {
                    ++ready;
                    if (w->order_type->id != Orders::HoldPosition && frame() % 8 == 0) {
                        select(w);
                        command(terran, "hold", {43, 0});
                    }
                } else if (frame() % 32 == 0 && w->order_type->id != Orders::Move)
                    move(w, pos);
            }
        block_max_ready = std::max(ready, block_max_ready);
        if (ready == 3 && block_in_place < 0)
            block_in_place = frame();
    }
    void expand() {
        if (natural_cc.order >= 0)
            return;
        if (!staged && minerals(terran) >= 240) {
            auto w = pick_worker(natural);
            if (w) {
                staged = id(w);
                assign(w);
                move(w, natural);
            }
        }
        if (minerals(terran) < 400)
            return;
        if (staged)
            assigned_workers.erase(staged);
        build(natural_cc, &natural);
        if (staged && natural_cc.order < 0)
            assigned_workers.insert(staged);
    }
    virtual void place_nine_pool() { build(pool); }
    virtual int place_terran_buildings(int supply_now, bool cc_first) {
        if (supply_now >= 9)
            build(depot);
        if ((cc_first && natural_cc.start >= 0) || (!cc_first && supply_now >= 11))
            build(racks);
        if (supply_now >= 15 && (!cc_first || racks.start >= 0))
            build(second_depot);
        if (cc_first ? supply_now >= 12 : second_depot.start >= 0)
            expand();
        return 0;
    }
    virtual void produce_zerg() {
        for (auto l : units(zerg, Type::Zerg_Larva)) {
            if (drones < 5) {
                if (train(l, Type::Zerg_Drone, true))
                    ++drones;
            } else if (pool.start >= 0 && overlord < 0) {
                if (train(l, Type::Zerg_Overlord, true))
                    overlord = frame();
            } else if (pool.complete >= 0 && eggs < 3) {
                if (train(l, Type::Zerg_Zergling, true))
                    ++eggs;
            }
        }
    }
    void economy() {
        for (auto b : {&pool, &depot, &racks, &second_depot, &natural_cc}) {
            // A lost expansion builder or an enemy occupying its site can prevent foundation.
            if (b->start < 0 && b->order >= 0 && frame() - b->order > 225) {
                b->order = -1;
                b->builder = 0;
            }
            observe(*b);
        }
        if (racks.complete >= 0 && reserve_barracks_scout())
            assigned_workers.insert(racks.builder);
        produce_zerg();
        if (drones == 5 && supply(zerg) == 9 && pool.order < 0)
            place_nine_pool();
        int supply_now = supply(terran);
        bool cc_first = opener == "cc-first";
        const int reserve = place_terran_buildings(supply_now, cc_first);
        if (racks.complete >= 0)
            for (auto b : units(terran, Type::Terran_Barracks))
                if (minerals(terran) >= reserve + 50 && train(b, Type::Terran_Marine) && marine_order < 0)
                    marine_order = frame();
        bool train_workers =
            (supply_now < 9 || depot.start >= 0) &&
            (cc_first ? (supply_now < 12 || natural_cc.start >= 0) : (supply_now < 11 || racks.start >= 0));
        if (train_workers)
            for (auto cc : units(terran, Type::Terran_Command_Center))
                if (minerals(terran) >= reserve + 50)
                    train(cc, Type::Terran_SCV);
        if (frame() % 4 == 0) {
            mine(zerg, Type::Zerg_Drone, zerg_start);
            mine(terran, Type::Terran_SCV, terran_start, true);
        }
    }
    void tick() {
        const auto workers = units(terran, Type::Terran_SCV), lings = units(zerg, Type::Zerg_Zergling);
        std::set<uint32_t> live_workers, live_marines;
        for (auto w : workers)
            if (done(w)) {
                workers_seen.insert(id(w));
                live_workers.insert(id(w));
            }
        for (auto m : units(terran, Type::Terran_Marine))
            if (done(m)) {
                if (first_marine < 0) {
                    first_marine = frame();
                    bookmark_positions["first_marine"] = m->sprite->position;
                }
                if (marines_seen.insert(id(m)).second)
                    rally_marine(m);
                live_marines.insert(id(m));
            }
        for (auto tag : workers_seen)
            if (!live_workers.count(tag))
                workers_dead.insert(tag);
        for (auto tag : marines_seen)
            if (!live_marines.count(tag))
                marines_dead.insert(tag);
        for (auto ling : lings)
            if (done(ling) && (ling->sprite->visibility_flags & (1 << terran)) && first_seen < 0) {
                first_seen = frame();
                bookmark_positions["team_ling_sight"] = ling->sprite->position;
            }
        control_scouts(workers, lings);
        for (auto ling : lings) if (done(ling)) {
            unsigned bits = sight_audit::contributors[ling->sprite];
            bool visible = ling->sprite->visibility_flags & (1 << terran);
            if (visible != bool(bits) && sight_audit::first_mismatch < 0) sight_audit::first_mismatch = frame();
            if (visible) for (int j = 0; j < 3; ++j)
                if ((bits & (1 << j)) && sight_audit::first[j] < 0) {
                    sight_audit::first[j] = frame();
                    const char* keys[] = {"scout12_writer_sight", "racks_scout_writer_sight", "other_terran_writer_sight"};
                    bookmark_positions[keys[j]] = ling->sprite->position;
                }
        }
        block_ramp(workers);
        living_at_end = 0;
        for (auto ling : lings)
            if (done(ling)) {
                ++living_at_end;
                uint32_t tag = id(ling);
                xy pos = ling->sprite->position;
                if (!previous.count(tag)) {
                    if (first_ling < 0) {
                        first_ling = frame();
                        bookmark_positions["first_ling"] = pos;
                    }
                    move(ling, route == "direct" ? move_target : detour);
                    ling_stage[tag] = route == "direct" ? 1 : 0;
                } else {
                    if (exit_frame < 0 && std::any_of(zerg_gates.begin(), zerg_gates.end(), [&](auto g) {
                            return crosses({g.b, g.a}, previous.at(tag), pos);
                        })) {
                        exit_frame = frame();
                        bookmark_positions["zerg_exit"] = pos;
                    }
                    if (ling_stage[tag] == 0 && dist2(pos, detour) < 72 * 72) {
                        move(ling, move_target);
                        ling_stage[tag] = 1;
                    }
                    if (ling_stage[tag] <= 1 && std::any_of(gates.begin(), gates.end(), [&](auto g) {
                            return crosses(g, previous.at(tag), pos);
                        })) {
                        if (foot < 0) {
                            foot = frame();
                            bookmark_positions["terran_ramp"] = pos;
                            marine_at_foot = int(live_marines.size());
                        }
                        attack_move(ling, deep_target);
                        ling_stage[tag] = 2;
                    }
                    if (main_breach < 0 && dist2(pos, terran_start) <= 224 * 224) {
                        main_breach = frame();
                        bookmark_positions["main_breach"] = pos;
                    }
                }
                previous[tag] = pos;
            }
        if (foot >= 0 && frame() == foot + 596) {
            workers_lost_25s = int(workers_dead.size());
            marines_lost_25s = int(marines_dead.size());
        }
        economy();
    }
    void report() const {
        std::cout << pool.order_supply << ',' << pool.start << ',' << overlord << ',' << first_ling << ','
                  << scouts[0].sent << ',' << scouts[1].sent << ',' << scouts[0].sight << ',' << scouts[1].sight
                  << ',' << first_seen << ',' << pool_seen << ',' << exit_frame << ',' << foot << ',' << main_breach
                  << ',' << first_marine << ',' << marine_at_foot << ',' << depot.start << ',' << racks.start << ','
                  << racks.complete << ',' << second_depot.start << ',' << natural_cc.start << ','
                  << natural_cc.complete << ',' << natural_cc.position.x << ',' << natural_cc.position.y << ','
                  << block_order << ',' << block_in_place << ',' << block_max_ready << ',' << ground_length << ','
                  << workers_dead.size() << ',' << marines_dead.size() << ',' << living_at_end << ','
                  << previous.size() << ',' << detour.x << ',' << detour.y << ','
                  << units(terran, Type::Terran_Command_Center).size() << ',' << workers_lost_25s << ','
                  << marines_lost_25s << ',' << last_frame << '\n';
    }
};
#ifdef FABLE_SCOUT_AUDIT
#include "scout_policy.h"
#include "ramp_defense.h"
#include "screen_scout.h"
#endif
} // namespace
int main(int argc, char **argv) {
    try {
        if (argc < 10 || argc > 12)
            throw std::runtime_error(
                "map.chk gates.txt starts.txt zerg terran opener route block source-gates.txt [save.rep [fighting-spirit-overlord-orders.txt]]");
        int z = std::stoi(argv[4]), t = std::stoi(argv[5]);
        sight_audit::terran = t;
        auto gates = read_gates(argv[2]);
        std::ifstream layout(argv[3]);
        std::ostringstream trace;
        const char *install = std::getenv("STARCRAFT_INSTALL");
        InstalledGameData storage(install ? install : "/Applications/StarCraft");
        auto load = [&](a_vector<uint8_t>& dst, a_string name) { storage(dst, name); };
        Session session(load, bytes(argv[1]), 1792238400,
                        {{z, race_t::zerg, 0, "9 Pool"}, {t, race_t::terran, 0, "Expand"}},
                        fable::control_game_mode::one_on_one);
        std::unique_ptr<Trial> controller;
        if (argc == 12) {
#ifdef FABLE_SCOUT_AUDIT
            if (std::getenv("BW_FS_SCREEN_DELAY"))
                controller = std::make_unique<ScreenedScout>(session, z, t, gates, trace, layout, argv[6], argv[7],
                                                           argv[8], read_gates(argv[9]), argv[11]);
            else if (std::getenv("BW_FS_DEFENSE_CUE"))
                controller = std::make_unique<RampDefense>(session, z, t, gates, trace, layout, argv[6], argv[7],
                                                          argv[8], read_gates(argv[9]), argv[11]);
            else
                controller = std::make_unique<CrossSpawn>(session, z, t, gates, trace, layout, argv[6], argv[7],
                                                          argv[8], read_gates(argv[9]), argv[11]);
#else
            throw std::runtime_error("Cross-spawn scouting requires the fog-writer build");
#endif
        } else {
            controller = std::make_unique<Trial>(session, z, t, gates, trace, layout, argv[6], argv[7],
                                                 argv[8], read_gates(argv[9]));
        }
        auto &m = *controller;
        const bool exporting = argc >= 11;
        std::vector<uint64_t> signatures;
        if (exporting) signatures.reserve(end_frame + 1);
        for (int i = 0; i <= m.last_frame; ++i) {
            session.advance_to(i);
            if (exporting) signatures.push_back(nine_pool_recording::frame_signature(session.state(), z, t));
            m.tick();
        }
        if (m.pool.order_supply != 9 || m.previous.size() != 6 || m.depot.start < 0 || m.scouts[0].sent < 0)
            throw std::runtime_error("opening or scouts missing " + std::to_string(m.pool.order_supply) + "/" +
                                     std::to_string(m.previous.size()) + "/" + std::to_string(m.racks.start) + "/" +
                                     std::to_string(m.scouts[1].sent));
        m.report();
        for (auto v : sight_audit::first) std::cout << v << ',';
        std::cout << sight_audit::first_mismatch << '\n';
        m.report_scout_policy();
        if (exporting) {
            session.save_legacy_replay(argv[10]);
            nine_pool_recording::verify(argv[10], load, z, t, signatures);
            m.bookmark_positions["pool_start"] = m.pool.position;
            m.bookmark_positions["cc_start"] = m.natural_cc.position;
            for (const auto& item : m.bookmark_positions)
                std::cout << "focus " << item.first << ' ' << item.second.x << ' ' << item.second.y << '\n';
        }
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
