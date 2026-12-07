// New cross-spawn experiment. Compiled by the isolated visibility-writer build.
#include "scout_proximity.h"
struct CrossSpawn : Trial {
    struct LordOrder {
        int frame;
        xy actual, target;
        int order;
    };
    std::vector<LordOrder> lord_orders;
    size_t next_lord_order = 0;
    int lord_path_error = 0;
    StagedNinePool staged_pool;
    StagedTerranExpand staged_expand;
    std::array<xy, 4> naturals{}, approaches{};
    std::array<int, 2> initial_target{}, leg{};
    std::array<bool, 4> ruled_out{};
    std::set<uint32_t> outside_zerg_main;
    uint32_t starting_lord = 0;
    int lord_target = -1, inferred_slot = -1, confirmed_slot = -1, inference_kind = 0;
    int second_reason = -1;
    int first_writer_type = -1, first_writer_role = -1, first_writer_tag = -1;
    xy intercept{}, lord_goal{};
    std::map<std::string, int> events;

    // The published first experiment remains selectable when no revised policy is requested.
    const std::string study_route = std::getenv("BW_FS_SCOUT_ROUTE") ? std::getenv("BW_FS_SCOUT_ROUTE") : "";
    const bool top_right_first = study_route == "top-right-first-12" || study_route == "top-right-first-depot";
    const bool bottom_right = top_right_first || study_route == "bottom-right-12" || study_route == "bottom-right-depot";
    // Natural Hatchery centers from the 1, 11 and 7 o'clock pro 12 Hatch recordings.
    const std::array<xy, 3> pro_sites{{{2880, 464}, {512, 1264}, {1216, 3632}}};
    ScoutProximity proximity;
    std::map<std::string, int> observations;
    std::array<bool, 2> checked_cross_natural{};
    bool cut_visited = false;

    CrossSpawn(Session &g, int z, int t, const std::vector<Gate> &gates, std::ostream &log,
               std::istream &layout, std::string opener, std::string route, std::string block,
               std::vector<Gate> zerg_gates, const fs::path &orders)
        : Trial(g, z, t, gates, log, layout, opener, route, block, std::move(zerg_gates)) {
        if (starts.size() != 4 || opener != "rax-expand" || block != "none" || route != "direct" ||
            (bottom_right ? (t != 3 || terran_start != xy{3808, 3792} || z < 0 || z > 2)
                          : (zerg_start != xy{3808, 272} || terran_start != xy{288, 3760})))
            throw std::runtime_error(
                "Unexpected Fighting Spirit opening, spawn or route");
        if (!top_right_first) {
            std::ifstream timetable(orders);
            LordOrder order;
            while (timetable >> order.frame >> order.actual.x >> order.actual.y >> order.target.x >>
                   order.target.y >> order.order)
                lord_orders.push_back(order);
            if (!timetable.eof() || lord_orders.size() < 3 || lord_orders.at(2).frame != 126)
                throw std::runtime_error("Invalid Overlord reference");
            if (!bottom_right) lord_target = 3;
            lord_goal = lord_orders[2].target;
        }
        sight_audit::record_identity = true;
        for (const char *k :
             {"overlord_depart", "scout1_overlord_sight", "scout2_overlord_sight", "team_overlord_sight",
              "scout2_decision", "scout2_suppressed", "origin_inferred", "origin_confirmed",
              "scout1_outbound_sight", "scout2_outbound_sight", "other_outbound_sight", "team_outbound_sight",
              "first_outbound_observer", "scout1_checks_start", "scout2_checks_start", "scout1_pool_sight",
              "scout2_pool_sight"})
            events[k] = -1;
        xy map_center{int(g.state().game->map_width) / 2, int(g.state().game->map_height) / 2};
        for (int i = 0; i < 4; ++i) {
            naturals[i] = natural_for(starts[i]);
            approaches[i] =
                walk_point_from(naturals[i] + scale_to(map_center - naturals[i], 112), terran_start);
        }
        const int across = farthest_start(t);
        std::vector<int> adjacent;
        for (int i = 0; i < 4; ++i)
            if (i != t && i != across)
                adjacent.push_back(i);
        // If Zerg spawned next door and flew to our natural, its shortest air leg would originate here.
        std::sort(adjacent.begin(), adjacent.end(), [&](int a, int b) {
            return std::make_pair(dist2(starts[a].center, naturals[t]), a) <
                   std::make_pair(dist2(starts[b].center, naturals[t]), b);
        });
        initial_target = {adjacent[0], adjacent[1]};
        intercept = walk_point_from((naturals[t] * 2 + starts[adjacent[0]].center) / 3, terran_start);
        if (bottom_right) initial_target = {2, 0}; // 7 and 1, regardless of the Zerg spawn.
        if (top_right_first) {
            if (z != 1) throw std::runtime_error("Revised scouting comparison requires cross spawn");
            initial_target = {0, 2}; // First worker checks 1, then 11. Barracks builder checks 7.
            lord_target = 0;
            staged_pool.hatch_tile = (pro_sites[z] - fn().get_unit_type(Type::Zerg_Hatchery)->placement_size / 2) / 32;
        }
        ruled_out[t] = true;
        if (!study_route.empty()) {
            if (study_route != "double-scout" && study_route != "center-check" && study_route != "main-direct" && !bottom_right)
                throw std::runtime_error("Unknown Fighting Spirit scout route: " + study_route);
            for (auto who : {"first_scout_", "second_scout_"})
                for (auto what : {"natural_edge", "natural_footprint", "empty_natural", "natural_hatch",
                                  "ling", "egg", "main_high_ground", "pool", "checks_cross"})
                    events[std::string(who) + what] = -1;
            if (bottom_right) {
                events["first_scout_empty_natural_after_12"] = events["second_scout_empty_natural_after_12"] = -1;
            }
            events["overlord_parked"] = -1;
        }
    }

    int farthest_start(int home) const {
        int far = home;
        for (int i = 0; i < 4; ++i)
            if (dist2(starts[i].center, starts[home].center) > dist2(starts[far].center, starts[home].center))
                far = i;
        return far;
    }

    bool reserve_barracks_scout() const override { return second_reason == -1; }
    void rally_marine(Unit) override {} // Newly trained Marines follow the Barracks rally automatically.
    void produce_zerg() override {
        const xy expansion = top_right_first ? pro_sites[zerg] : naturals[zerg];
        staged_pool.produce(*this, drones, overlord, expansion);
    }
    void place_nine_pool() override {
        staged_pool.tick(*this);
        for (auto [key, f] :
             {std::pair{"pool_stage", staged_pool.stage}, std::pair{"pool_200", staged_pool.first_200},
              std::pair{"pool_order", staged_pool.order}}) {
            if (f != frame())
                continue;
            if (Unit w = by_tag(units(zerg, Type::Zerg_Drone), staged_pool.drone))
                bookmark_positions[key] = w->sprite->position;
        }
    }
    int place_terran_buildings(int supply_now, bool) override {
        if (top_right_first && frame() == racks.complete) {
            const Unit barracks = units(terran, Type::Terran_Barracks).at(0);
            if (fn().get_ground_height_at(rally) != fn().get_ground_height_at(terran_start))
                throw std::runtime_error("Marine rally is not on the home terrace");
            move(barracks, rally); // A Barracks ground right-click records a persistent rally point.
            if (barracks->building.rally.unit || barracks->building.rally.pos != rally)
                throw std::runtime_error("Barracks did not accept the ramp rally point");
            observations["barracks_rally_frame"] = frame();
            observations["barracks_rally_tag"] = id(barracks);
            observations["barracks_rally_x"] = rally.x;
            observations["barracks_rally_y"] = rally.y;
        }
        return staged_expand.tick(*this, second_depot, natural_cc, natural, supply_now, top_right_first);
    }
    void note(const std::string &key, xy pos) {
        if (events.at(key) >= 0)
            return;
        events[key] = frame();
        bookmark_positions[key] = pos;
    }

    void launch_overlord() {
        auto lords = units(zerg, Type::Zerg_Overlord);
        if (!starting_lord)
            starting_lord = id(lords.at(0));
        if (!study_route.empty()) {
            // In the revised opening, watch the west mineral line of the opposite natural.
            // The first scout passes east of this perch on the way to the empty main.
            const std::array<xy, 3> air_posts{{{2464, 64}, {1632, 64}, {64, 2320}}};
            xy hide = bottom_right ? air_posts[zerg] : xy{4000, 2448};
            if (top_right_first) hide = {2648, 440};
            Unit lord = by_tag(lords, starting_lord);
            if (!lord) return;
            if (frame() == 126) {
                note("overlord_depart", lord->sprite->position);
                lord_goal = hide;
                move(lord, hide);
            }
            if (dist2(lord->sprite->position, hide) < 8 * 8)
                note("overlord_parked", lord->sprite->position);
            return;
        }
        if (next_lord_order >= lord_orders.size() || frame() != lord_orders[next_lord_order].frame)
            return;
        Unit lord = by_tag(lords, starting_lord);
        if (!lord)
            return; // A killed Overlord cannot receive later orders.
        const auto &o = lord_orders[next_lord_order++];
        xy delta = lord->sprite->position - o.actual;
        lord_path_error = std::max({lord_path_error, std::abs(delta.x), std::abs(delta.y)});
        Unit target = nullptr;
        if (o.order == 49) {
            // Action's first short command targeted a mineral patch. Resolve it by map coordinate,
            // since wire IDs belong to the recorded game's particular unit allocation.
            for (auto &u : game.state().player_units[11])
                if (u.sprite && u.sprite->position == o.target && fn().unit_is_mineral_field(&u))
                    target = &u;
            if (!target)
                throw std::runtime_error("Starting Overlord's recorded mineral target is absent");
        }
        if (o.frame == 126)
            note("overlord_depart", lord->sprite->position);
        move(lord, o.target, target);
    }

    int closest_start(xy pos) const {
        int nearest = 0;
        for (int i = 1; i < 4; ++i)
            if (dist2(starts[i].center, pos) < dist2(starts[nearest].center, pos))
                nearest = i;
        return nearest;
    }

    // Terran can rule out an empty main when its starting CC tile is actually in team vision.
    // An Overlord can identify its origin only if there is a single still-possible start within
    // its unupgraded flight range. Use a 192 px initial displacement allowance around every start.
    void update_information() {
        for (Unit hatch : units(zerg, Type::Zerg_Hatchery)) {
            if (!(hatch->sprite->visibility_flags & (1 << terran)))
                continue;
            int slot = closest_start(hatch->sprite->position);
            if (dist2(starts[slot].center, hatch->sprite->position) > 128 * 128) {
                // A Hatchery at a known natural is also actionable scouting information.
                auto nearby = std::find_if(naturals.begin(), naturals.end(), [&](xy pos) {
                    return dist2(pos, hatch->sprite->position) <= 320 * 320;
                });
                if (nearby == naturals.end())
                    continue;
                slot = int(nearby - naturals.begin());
            }
            confirmed_slot = slot;
            note("origin_confirmed", hatch->sprite->position);
            if (enemy_known < 0)
                enemy_known = frame();
        }
        for (Unit pool_unit : units(zerg, Type::Zerg_Spawning_Pool)) {
            if (!(pool_unit->sprite->visibility_flags & (1 << terran)))
                continue;
            if (pool_seen < 0) {
                pool_seen = frame();
                bookmark_positions["pool_sight"] = pool_unit->sprite->position;
            }
            unsigned writers = sight_audit::contributors[pool_unit->sprite];
            if (writers & 1)
                note("scout1_pool_sight", pool_unit->sprite->position);
            if (writers & 2)
                note("scout2_pool_sight", pool_unit->sprite->position);
        }
        for (int who = 0; who < 2; ++who) {
            xy center = starts[initial_target[who]].center;
            auto tile = center / 32;
            unsigned writers = sight_audit::at(tile.y * game.state().game->map_tile_width + tile.x);
            if (writers & (1 << who))
                note(who ? "scout2_checks_start" : "scout1_checks_start", center);
        }
        if (confirmed_slot < 0)
            for (int i = 0; i < 4; ++i)
                if (fn().tile_visibility(starts[i].center) & (1 << terran))
                    ruled_out[i] = true;
        for (Unit lord : units(zerg, Type::Zerg_Overlord)) {
            if (!(lord->sprite->visibility_flags & (1 << terran)))
                continue;
            const xy pos = lord->sprite->position;
            if (id(lord) == starting_lord) {
                unsigned mask = sight_audit::contributors[lord->sprite];
                if (!mask)
                    throw std::runtime_error("visible starting Overlord without a fog writer");
                note("team_overlord_sight", pos);
                if (mask & 1)
                    note("scout1_overlord_sight", pos);
                if (mask & 2)
                    note("scout2_overlord_sight", pos);
            }
            if (inferred_slot >= 0 || confirmed_slot >= 0)
                continue;
            // The inference uses observed enemies only; no access to the identity or intended
            // destination of the initial Overlord is needed for this branch.
            int reach = 192 + int((int64_t(lord->flingy_top_speed.raw_value) * frame() + 255) / 256);
            std::vector<int> feasible;
            for (int i = 0; i < 4; ++i)
                if (!ruled_out[i] && dist2(starts[i].center, pos) <= reach * reach)
                    feasible.push_back(i);
            if (feasible.size() == 1) {
                inferred_slot = feasible.front();
                inference_kind = 2;
                note("origin_inferred", pos);
            }
        }
        if (inferred_slot < 0 && confirmed_slot < 0 &&
            std::count(ruled_out.begin(), ruled_out.end(), false) == 1) {
            inferred_slot = int(std::find(ruled_out.begin(), ruled_out.end(), false) - ruled_out.begin());
            inference_kind = 3;
            note("origin_inferred", starts[inferred_slot].center);
        }
    }

    void dispatch(int who, Unit worker) {
        auto &scout = scouts[who];
        scout.tag = id(worker);
        scout.sent = frame();
        if (bottom_right)
            observations[who ? "second_scout_departure_supply" : "first_scout_departure_supply"] = supply(terran);
        sight_audit::scout[who] = scout.tag;
        bookmark_positions[who ? "racks_scout_sent" : "scout12_sent"] = worker->sprite->position;
        assign(worker);
    }

    void guide(int who, Unit w) {
        auto &scout = scouts[who];
        int known = confirmed_slot >= 0 ? confirmed_slot : inferred_slot;
        xy desired;
        if (!study_route.empty()) {
            desired = double_scout_destination(who, w);
        } else if (known >= 0) {
            if (confirmed_slot >= 0 && (pool_seen >= 0 || frame() - events.at("origin_confirmed") >= 120)) {
                // After inspecting the main, return through the Terran natural and resume mining.
                desired = approaches[terran];
                if (dist2(w->sprite->position, desired) < 112 * 112) {
                    assigned_workers.erase(scout.tag);
                    return;
                }
                if (!assigned_workers.count(scout.tag))
                    return;
            } else {
                desired = starts[known].center;
            }
        } else {
            if (who == 0 && leg[who] == 0 && dist2(w->sprite->position, intercept) < 140 * 140)
                ++leg[who];
            if (who == 1 && leg[who] == 0)
                ++leg[who]; // The second worker checks the complementary start.
            const int target = initial_target[who];
            if (leg[who] == 1 && dist2(w->sprite->position, approaches[target]) < 140 * 140)
                ++leg[who];
            if (ruled_out[target])
                desired = starts[farthest_start(terran)].center;
            else if (!leg[who])
                desired = intercept;
            else if (leg[who] == 1)
                desired = approaches[target];
            else
                desired = starts[target].center;
        }
        if (desired != scout.destination) {
            move(w, desired);
            scout.destination = desired;
        }
    }

    virtual xy double_scout_destination(int who, Unit worker);
    void observe_scout_cues();

    void measure_outbound(const std::vector<Unit> &lings) {
        if (foot >= 0)
            return;
        // tick() records the team ramp event immediately after this policy's turn. Exclude
        // detections on this very frame if any ling has already crossed the destination gate.
        auto crossed = [&](Unit u, const std::vector<Gate> &gs, bool reverse) {
            auto p = previous.find(id(u));
            if (p == previous.end())
                return false;
            return std::any_of(gs.begin(), gs.end(), [&](Gate g) {
                return crosses(reverse ? Gate{g.b, g.a} : g, p->second, u->sprite->position);
            });
        };
        for (auto l : lings)
            if (done(l) && crossed(l, gates, false))
                return;
        for (auto l : lings)
            if (done(l)) {
                if (crossed(l, zerg_gates, true))
                    outside_zerg_main.insert(id(l));
                if (crossed(l, zerg_gates, false))
                    outside_zerg_main.erase(id(l));
                if (!outside_zerg_main.count(id(l)) || !(l->sprite->visibility_flags & (1 << terran)))
                    continue;
                unsigned mask = sight_audit::contributors[l->sprite];
                if (!mask)
                    throw std::runtime_error("visible outbound Zergling without a fog writer");
                xy pos = l->sprite->position;
                if (events.at("team_outbound_sight") < 0) {
                    auto tag = sight_audit::sprite_writer[l->sprite];
                    if (tag && tag != ~0u && tag != ~1u) {
                        if (auto u = fn().get_unit_by_tag32(tag)) {
                            first_writer_tag = tag;
                            first_writer_type = int(u->unit_type->id);
                            first_writer_role = tag == scouts[0].tag                ? 1
                                                : tag == scouts[1].tag              ? 2
                                                : tag == staged_expand.sites[3].tag ? 3
                                                                                    : 4;
                            note("first_outbound_observer", u->sprite->position);
                        }
                    }
                }
                note("team_outbound_sight", pos);
                if (mask & 1)
                    note("scout1_outbound_sight", pos);
                if (mask & 2)
                    note("scout2_outbound_sight", pos);
                if (mask & 4)
                    note("other_outbound_sight", pos);
            }
    }

    void control_scouts(const std::vector<Unit> &workers, const std::vector<Unit> &lings) override {
        staged_pool.observe(*this);
        for (const auto &entry : {std::pair{"depot1_start", &depot}, std::pair{"depot2_start", &second_depot},
                                  std::pair{"barracks_start", &racks}, std::pair{"barracks_complete", &racks}})
            if (entry.second->start >= 0)
                bookmark_positions[entry.first] = entry.second->position;
        launch_overlord();
        update_information();
        if (!study_route.empty())
            observe_scout_cues();
        const bool depot_scout = study_route == "bottom-right-depot" || study_route == "top-right-first-depot";
        // observe() updates completion during economy(), after this function. Read
        // the live finished Depot here to send its actual builder on that frame.
        const bool depot_ready = depot_scout && depot.start >= 0 &&
            std::any_of(game.state().player_units[terran].begin(), game.state().player_units[terran].end(),
                        [&](const auto &u) { return u.unit_type->id == Type::Terran_Supply_Depot && done(&u); });
        if (scouts[0].sent < 0 && (depot_scout ? depot_ready : supply(terran) >= 12)) {
            Unit w = depot_scout ? by_tag(workers, depot.builder) : pick_worker(terran_start);
            if (w)
                dispatch(0, w);
        }
        if (second_reason < 0 && racks.complete >= 0) {
            Unit builder = by_tag(workers, racks.builder);
            if (!builder)
                throw std::runtime_error("Barracks builder disappeared before second scout decision");
            // A sighting by the first travel SCV cancels the builder's trip, even
            // when both adjacent and cross origins remain possible at this point.
            if (!study_route.empty())
                second_reason = 0;
            else if (events.at("scout1_overlord_sight") >= 0)
                second_reason = 2;
            else if (confirmed_slot >= 0)
                second_reason = 1;
            else if (inferred_slot >= 0)
                second_reason = inference_kind;
            else
                second_reason = 0;
            note("scout2_decision", builder->sprite->position);
            if (second_reason) {
                note("scout2_suppressed", builder->sprite->position);
                assigned_workers.erase(racks.builder);
            } else
                dispatch(1, builder);
        }
        for (int who = 0; who < 2; ++who)
            if (Unit w = by_tag(workers, scouts[who].tag)) {
                guide(who, w);
                for (auto ling : lings)
                    if (done(ling) && scouts[who].sight < 0 &&
                        (ling->sprite->visibility_flags & (1 << terran)) &&
                        sight_at(*this, w, ling->sprite->position))
                        scouts[who].sight = frame();
            }
        measure_outbound(lings);
        if (bottom_right) proximity.observe(*this, workers, lings);
        if (foot >= 0 && natural_cc.start >= 0)
            last_frame = std::min(end_frame, std::max(foot, natural_cc.start) + 240);
    }

    void report_scout_policy() const override {
        if (bottom_right) proximity.report();
        for (auto &e : events)
            std::cout << "metric " << e.first << ' ' << e.second << '\n';
        auto metric = [](const char *key, int value) { std::cout << "metric " << key << ' ' << value << '\n'; };
        if (bottom_right) {
            metric("first_depot_complete", depot.complete);
            metric("first_depot_builder", depot.builder);
            metric("barracks_builder", racks.builder);
        }
        metric("overlord_target_slot", lord_target);
        metric("overlord_orders", top_right_first ? int(events.at("overlord_depart") >= 0) : int(next_lord_order));
        metric("overlord_max_path_error", lord_path_error);
        metric("overlord_target_x", lord_goal.x);
        metric("overlord_target_y", lord_goal.y);
        if (top_right_first) {
            const xy site = pro_sites[lord_target];
            const xy size = fn().get_unit_type(Type::Zerg_Hatchery)->placement_size;
            auto visible = [&](xy point) { return bool(fn().tile_visibility(point) & (1 << zerg)); };
            int footprint = 0, minerals = 0, geysers = 0;
            for (int dy = 16; dy < size.y; dy += 32)
                for (int dx = 16; dx < size.x; dx += 32)
                    footprint += visible(site - size / 2 + xy{dx, dy});
            for (const auto &u : game.state().player_units[11]) {
                if (!u.sprite || dist2(u.sprite->position, site) > 320 * 320 || !visible(u.sprite->position)) continue;
                if (fn().unit_is_mineral_field(&u)) ++minerals;
                if (u.unit_type->id == Type::Resource_Vespene_Geyser) ++geysers;
            }
            metric("overlord_natural_visible_footprint", footprint);
            metric("overlord_natural_visible_minerals", minerals);
            metric("overlord_natural_visible_geysers", geysers);
        }
        if (!study_route.empty()) {
            if (lord_target >= 0) {
                const xy target_natural = top_right_first ? pro_sites[lord_target] : naturals[lord_target];
                metric("overlord_side_natural_x", target_natural.x);
                metric("overlord_side_natural_y", target_natural.y);
            }
            metric("zerg_natural_centroid_x", naturals[zerg].x);
            metric("zerg_natural_centroid_y", naturals[zerg].y);
        }
        metric("scout1_target_slot", initial_target[0]);
        metric("scout2_target_slot", initial_target[1]);
        if (!bottom_right) {
            metric("scout1_intercept_x", intercept.x);
            metric("scout1_intercept_y", intercept.y);
        }
        metric("origin_inferred_slot", inferred_slot);
        metric("origin_confirmed_slot", confirmed_slot);
        metric("scout2_reason", second_reason);
        metric("scout1_tag", int(scouts[0].tag));
        metric("scout2_tag", int(scouts[1].tag));
        metric("outbound_writer_tag", first_writer_tag);
        metric("outbound_writer_type", first_writer_type);
        metric("outbound_writer_role", first_writer_role);
        metric("terran_natural_x", naturals[terran].x);
        metric("terran_natural_y", naturals[terran].y);
        for (auto &item : observations) metric(item.first.c_str(), item.second);
        staged_pool.report(std::cout);
        staged_expand.report(std::cout);
    }
};

#include "double_scout.h"
