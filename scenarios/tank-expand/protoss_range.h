#pragma once

#include <array>
#include <string>

// Protoss opening from YG-79828, played from the northwest on Fighting Spirit.
// Tile coordinates are the original probe's build orders; construction/resource checks
// remain live. Each simulated player issues normal replay packets on the original map.
struct ProtossRange {
    struct Warp {
        const char *name;
        Type type;
        xy tile;
        int reference_order;
        int probe = -1;
        int placed = -1;
        int started = -1;
        Warp(const char *name, Type type, xy tile, int when)
            : name(name), type(type), tile(tile), reference_order(when) {}
    };
    std::array<Warp, 22> warps{{
        {"pylon_1", Type::Protoss_Pylon, {8, 15}, 1144},
        {"gateway", Type::Protoss_Gateway, {4, 14}, 1806},
        {"assimilator", Type::Protoss_Assimilator, {7, 1}, 2258},
        {"cybernetics_core", Type::Protoss_Cybernetics_Core, {0, 15}, 2790},
        {"pylon_2", Type::Protoss_Pylon, {8, 17}, 3224},
        {"pylon_3", Type::Protoss_Pylon, {8, 19}, 4232},
        {"protoss_nexus", Type::Protoss_Nexus, {14, 38}, 5660},
        {"robotics", Type::Protoss_Robotics_Facility, {0, 17}, 6076},
        {"pylon_4", Type::Protoss_Pylon, {11, 7}, 6518},
        {"gateway_2", Type::Protoss_Gateway, {4, 17}, 7194},
        {"gateway_3", Type::Protoss_Gateway, {4, 20}, 7338},
        {"observatory", Type::Protoss_Observatory, {0, 19}, 7574},
        {"pylon_5", Type::Protoss_Pylon, {22, 40}, 8456},
        {"pylon_6", Type::Protoss_Pylon, {22, 38}, 8792},
        {"natural_assimilator", Type::Protoss_Assimilator, {13, 44}, 9076},
        {"citadel", Type::Protoss_Citadel_of_Adun, {13, 7}, 9554},
        {"pylon_7", Type::Protoss_Pylon, {21, 34}, 9654},
        {"pylon_8", Type::Protoss_Pylon, {11, 5}, 9854},
        {"gateway_4", Type::Protoss_Gateway, {10, 14}, 10104},
        {"gateway_5", Type::Protoss_Gateway, {10, 17}, 10224},
        {"gateway_6", Type::Protoss_Gateway, {10, 20}, 10336},
        {"archives", Type::Protoss_Templar_Archives, {13, 5}, 10708}
    }};
    int probes_ordered = 0, dragoons_ordered = 0, observers_ordered = 0, zealots_ordered = 0;
    bool range_started = false, legs_started = false, transferred = false;
    std::set<unsigned> home_army;

    // Paid production orders from the original recording. Retry a missed purchase
    // with the simulated player's real supply, resources and available producers.
    static constexpr std::array<int, 46> probe_orders{{
        14,386,554,842,1282,1414,1920,2056,2378,2848,3018,3314,3558,3994,4304,
        4602,4768,4972,6290,6414,6604,6862,7486,7630,7802,7806,8042,8046,8522,
        8548,8720,8722,9056,9060,9398,9452,9736,9738,9924,9926,10388,10404,
        10792,10796,11046,11048
    }};
    static constexpr std::array<int, 14> dragoon_orders{{
        3774,4500,4910,6240,6812,7948,8238,8334,9310,9314,9356,11212,11220,11224
    }};
    static constexpr std::array<int, 4> observer_orders{{8104,8598,10366,10562}};
    static constexpr std::array<int, 2> zealot_orders{{11280,11354}};

    template<class D>
    bool can_pay(D &d, int minerals, int gas) const {
        // Brood War charges a warp-in when its foundation appears, after the
        // Probe's build packet. Keep those funds available during the walk.
        for (const auto &b : warps) {
            if (b.placed < 0 || b.started >= 0)
                continue;
            const auto *type = d.fn().get_unit_type(b.type);
            minerals += type->mineral_cost;
            gas += type->gas_cost;
        }
        return d.minerals(d.protoss) >= minerals && d.gas_bank(d.protoss) >= gas;
    }

    template<class D>
    bool queue(D &d, Unit producer, Type product) {
        const auto *type = d.fn().get_unit_type(product);
        if (!d.done(producer) || producer->build_queue.size() >= 2 || !can_pay(d, type->mineral_cost, type->gas_cost) ||
            !d.fn().unit_can_build(producer, type) ||
            !d.fn().player_has_supply_and_resources_for(d.protoss, type, true))
            return false;
        const auto count = producer->build_queue.size();
        d.select(d.protoss, producer);
        std::vector<uint8_t> command{31, uint8_t(int(product) & 255), uint8_t(int(product) >> 8)};
        return d.game.submit(d.protoss, command) && producer->build_queue.size() == count + 1;
    }

    template<class D>
    void construct(D &d, Warp &b) {
        if (b.started >= 0)
            return;
        const auto *type = d.fn().get_unit_type(b.type);
        const xy center = b.tile * 32 + type->placement_size / 2;
        if (b.placed >= 0) {
            for (auto u : d.of(d.protoss, b.type)) {
                if (u->sprite->position != center)
                    continue;
                b.started = d.frame();
                d.reserved.erase(b.probe);
                d.event(std::string(b.name) + "_start", center);
                return;
            }
            // A body-blocked Probe can abandon a valid placement. Reassign it
            // after the order ends, keeping the same build tile and prerequisites.
            if (d.frame() - b.placed > 32) {
                for (auto w : d.of(d.protoss, Type::Protoss_Probe)) {
                    if (d.id(w) == unsigned(b.probe) && (w->order_type->id == Orders::PlaceProtossBuilding ||
                        w->order_type->id == Orders::CreateProtossBuilding))
                        return;
                }
                d.reserved.erase(b.probe);
                b.probe = b.placed = -1;
            }
            return;
        }
        const int lead = b.type == Type::Protoss_Nexus ? 240 : 94;
        if (d.frame() < b.reference_order - lead)
            return;
        Unit worker = nullptr;
        if (b.probe >= 0)
            for (auto w : d.of(d.protoss, Type::Protoss_Probe))
                if (d.id(w) == unsigned(b.probe)) worker = w;
        if (!worker) {
            d.reserved.erase(b.probe);
            worker = d.near_worker(d.protoss, center);
            if (!worker)
                return;
            b.probe = d.id(worker);
            d.reserved.insert(b.probe);
            d.field.erase(b.probe);
            d.right(d.protoss, worker, center);
        }
        if (!worker || d.frame() < b.reference_order || !d.fn().unit_can_build(worker, type) ||
            !can_pay(d, type->mineral_cost, type->gas_cost))
            return;
        if (b.type == Type::Protoss_Nexus &&
            (dragoons_ordered < 3 || probes_ordered < 18))
            return;
        if (d.fn().can_place_building(worker, d.protoss, type, center, true, true) &&
            d.build(d.protoss, worker, b.type, b.tile)) {
            b.placed = d.frame();
            d.event(std::string(b.name) + "_order", center);
        }
    }

    template<class D, size_t N>
    bool purchase(D &d, Type producer_type, Type product, const std::array<int, N> &orders, int &paid) {
        if (paid >= int(N) || d.frame() < orders[paid])
            return false;
        auto producers = d.of(d.protoss, producer_type);
        std::stable_sort(producers.begin(), producers.end(), [](Unit a, Unit b) {
            return a->build_queue.size() < b->build_queue.size();
        });
        for (auto producer : producers) {
            if (queue(d, producer, product)) {
                ++paid;
                if (product == Type::Protoss_Dragoon)
                    d.event("dragoon_order_" + std::to_string(paid), producer->sprite->position);
                return true;
            }
        }
        return false;
    }

    template<class D>
    bool upgrade(D &d, Type building, bwgame::UpgradeTypes upgrade_id) {
        const auto* upgrade = d.fn().get_upgrade_type(upgrade_id);
        for (auto u : d.of(d.protoss, building)) {
            if (!d.done(u) || !d.fn().unit_can_upgrade(u, upgrade) || !can_pay(d, upgrade->mineral_cost_base, upgrade->gas_cost_base))
                continue;
            d.select(d.protoss, u);
            if (d.game.submit(d.protoss, {50, uint8_t(upgrade_id)}) && u->building.upgrading_type == upgrade)
                return true;
        }
        return false;
    }

    template<class D>
    void tick(D &d) {
        for (auto &b : warps)
            construct(d, b);
        auto gas = d.of(d.protoss, Type::Protoss_Assimilator);
        int completed_gas = std::count_if(gas.begin(), gas.end(), [&](Unit u) { return d.done(u); });
        d.set_gas(d.protoss, completed_gas * 3);
        purchase(d, Type::Protoss_Gateway, Type::Protoss_Dragoon, dragoon_orders, dragoons_ordered);
        purchase(d, Type::Protoss_Robotics_Facility, Type::Protoss_Observer, observer_orders, observers_ordered);
        purchase(d, Type::Protoss_Gateway, Type::Protoss_Zealot, zealot_orders, zealots_ordered);
        if (!range_started && dragoons_ordered && d.frame() >= 3944 &&
            upgrade(d, Type::Protoss_Cybernetics_Core, bwgame::UpgradeTypes::Singularity_Charge)) {
            range_started = true;
            d.event("range_order");
        }
        if (range_started && d.game.state().upgrade_levels[d.protoss][bwgame::UpgradeTypes::Singularity_Charge])
            d.event("range_finished");
        if (!legs_started && d.frame() >= 10544 && upgrade(d, Type::Protoss_Citadel_of_Adun, bwgame::UpgradeTypes::Leg_Enhancements))
            legs_started = true;
        purchase(d, Type::Protoss_Nexus, Type::Protoss_Probe, probe_orders, probes_ordered);
        if (d.events.count("protoss_nexus_start")) {
            // Keep the reinforcements at their own natural and the Gateway exits clear.
            for (auto goon : d.of(d.protoss, Type::Protoss_Dragoon))
                if (d.done(goon) && goon != d.lead && home_army.insert(d.id(goon)).second)
                    d.right(d.protoss, goon, {600, 1050});
        }
        for (auto nexus : d.of(d.protoss, Type::Protoss_Nexus)) {
            const auto pos = nexus->sprite->position;
            if (!d.done(nexus) || pos == d.home[d.protoss])
                continue;
            d.event("protoss_nexus_finished", pos);
            auto workers = d.of(d.protoss, Type::Protoss_Probe);
            if (!transferred) {
                // Eight Probes were at the original natural within ten seconds of completion.
                std::stable_sort(workers.begin(), workers.end(), [&](Unit a, Unit b) {
                    return dist2(a->sprite->position, pos) < dist2(b->sprite->position, pos);
                });
                int moved = 0;
                for (auto w : workers) {
                    if (!d.done(w) || !d.field.count(d.id(w)) || d.reserved.count(d.id(w)) ||
                        d.gas.count(d.id(w)) || w->carrying_flags)
                        continue;
                    d.assign_mineral(d.protoss, w, pos);
                    if (++moved == 8)
                        break;
                }
                transferred = true;
            }
            for (auto w : workers) {
                if (!d.done(w) || d.reserved.count(d.id(w)) || d.gas.count(d.id(w)) ||
                    (d.field.count(d.id(w)) && w->order_type->id != Orders::PlayerGuard))
                    continue;
                if (dist2(w->sprite->position, pos) < dist2(w->sprite->position, d.home[d.protoss]))
                    d.assign_mineral(d.protoss, w, pos);
            }
        }
    }
};
