// Called on Fighting Spirit with a 12-supply SCV, followed by the Barracks builder.
// The two workers each inspect an adjacent spawn. A worker that finds its assigned
// spawn empty checks cross while its partner covers the other adjacent spawn.
inline xy CrossSpawn::double_scout_destination(int who, Unit w) {
    const auto pos = w->sprite->position;
    const int target = initial_target[who];
    const int cross = farthest_start(terran);
    if (bottom_right) {
        const std::string checked = who ? "scout2_checks_start" : "scout1_checks_start";
        if (events.at(checked) < 0) return starts[target].center;
        // Each SCV actually checks its assigned spawn even if its partner already
        // found Zerg. Afterwards it can use team vision or scout the remaining start.
        const int next = confirmed_slot < 0 ? cross : confirmed_slot;
        if (next == cross) note(who ? "second_scout_checks_cross" : "first_scout_checks_cross", pos);
        return starts[next].center;
    }
    if (study_route == "center-check" && who == 1 && !cut_visited) {
        // Scout the public diagonal between Terran and the cross spawn, inside
        // Terran's half. Use the map entrances, independent of ling positions.
        const xy cut = walk_point_from((middle(starts[cross].entrance) + middle(gates.front()) * 2) / 3,
                                       terran_start);
        if (dist2(pos, cut) > 48 * 48) return cut;
        cut_visited = true;
    }
    if (confirmed_slot < 0 && events.at(who ? "scout2_checks_start" : "scout1_checks_start") < 0) {
        if (!who && !leg[who] && dist2(pos, intercept) < 140 * 140) ++leg[who];
        if (who && !leg[who]) ++leg[who];
        if (leg[who] == 1 && dist2(pos, approaches[target]) < 140 * 140) ++leg[who];
        return !leg[who] ? intercept : leg[who] == 1 ? approaches[target] : starts[target].center;
    }
    const int next = confirmed_slot < 0 ? cross : confirmed_slot;
    const std::string prefix = who ? "second_scout_" : "first_scout_";
    note(prefix + "checks_cross", pos);
    if (study_route != "main-direct" && !checked_cross_natural[who]) {
        if (events.at(prefix + "natural_hatch") < 0 &&
            dist2(pos, approaches[next]) >= 64 * 64)
            return approaches[next];
        checked_cross_natural[who] = true;
    }
    // Remain in the enemy base to inspect the opening.
    return starts[next].center;
}

inline void CrossSpawn::observe_scout_cues() {
    // The scoring anchor does not enter the scouts' route choices.
    // Standard 12 Hatch positions observed in the same map's pro replays
    // (1, 11, 7). Score the expected site even before the scripted Drone builds.
    const xy site = bottom_right ? pro_sites[zerg] : xy{3008, 464};
    const auto *type = fn().get_unit_type(Type::Zerg_Hatchery);
    xy tiles = type->placement_size / 32, origin = (site - type->placement_size / 2) / 32;
    const int stride = game.state().game->map_tile_width;
    auto lings = units(zerg, Type::Zerg_Zergling), eggs = units(zerg, Type::Zerg_Egg);
    auto hatches = units(zerg, Type::Zerg_Hatchery), pools = units(zerg, Type::Zerg_Spawning_Pool);
    for (int who = 0; who < 2; ++who) {
        auto worker = by_tag(units(terran, Type::Terran_SCV), scouts[who].tag);
        if (!worker) continue;
        const std::string prefix = who ? "second_scout_" : "first_scout_";
        const unsigned bit = 1u << who;
        auto sees = [&](Unit u) {
            return (u->sprite->visibility_flags & (1 << terran)) && (sight_audit::contributors[u->sprite] & bit);
        };
        auto record = [&](const std::string &cue, xy pos) {
            if (events.at(prefix + cue) >= 0) return false;
            note(prefix + cue, pos);
            observations[prefix + cue + "_worker_x"] = worker->sprite->position.x;
            observations[prefix + cue + "_worker_y"] = worker->sprite->position.y;
            return true;
        };
        for (auto hatch : hatches) {
            if (!sees(hatch)) continue;
            if (bottom_right) {
                if (staged_pool.hatch.start < 0 || hatch->sprite->position != staged_pool.hatch.position) continue;
            } else if (dist2(hatch->sprite->position, site) > 160 * 160) continue;
            if (record("natural_hatch", hatch->sprite->position)) {
                observations[prefix + "natural_hatch_hp"] = (hatch->hp.raw_value + 255) / 256;
                observations[prefix + "natural_hatch_max_hp"] = type->hitpoints.raw_value / 256;
                observations[prefix + "natural_hatch_remaining"] = hatch->remaining_build_time;
            }
        }
        int n = 0;
        for (int y = 0; y < tiles.y; ++y)
            for (int x = 0; x < tiles.x; ++x)
                if (sight_audit::at((origin.y + y) * stride + origin.x + x) & bit) ++n;
        if (n) record("natural_edge", site);
        if (n == tiles.x * tiles.y) {
            record("natural_footprint", site);
            if (events.at(prefix + "natural_hatch") < 0) {
                record("empty_natural", site);
                if (bottom_right && frame() >= 2460)
                    record("empty_natural_after_12", site);
            }
        }
        for (auto ling : lings)
            if (done(ling) && sees(ling)) record("ling", ling->sprite->position);
        for (auto egg : eggs)
            if (sees(egg)) record("egg", egg->sprite->position);
        for (auto pool : pools)
            if (sees(pool)) record("pool", pool->sprite->position);
        if (dist2(worker->sprite->position, zerg_start) <= 800 * 800 &&
            fn().get_ground_height_at(worker->sprite->position) == fn().get_ground_height_at(zerg_start))
            record("main_high_ground", worker->sprite->position);
    }
}
