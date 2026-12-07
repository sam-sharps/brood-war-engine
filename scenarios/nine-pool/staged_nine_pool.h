#pragma once
#include "openbw_rush_opening.h"

// Gasless nine-Pool opening. Reserve three larvae through Pool completion, then take the natural.
struct StagedNinePool {
    uint32_t drone = 0;
    bwgame::xy tile{};
    int stage = -1, stage_bank = -1, first_200 = -1, first_200_bank = -1;
    int order = -1, order_bank = -1, completed_drones = -1, drone_eggs = -1;
    int foundation = -1, foundation_bank = -1, after_bank = -1;

    fable::opening::Structure hatch{fable::opening::Type::Zerg_Hatchery, -1};
    uint32_t hatch_drone = 0;
    bwgame::xy hatch_tile{-1, -1};
    int replacement_drone_order = -1, hatch_stage = -1, hatch_order_bank = -1;

    enum class ExpansionTiming { after_three_eggs, before_eggs };

    void produce(fable::opening::Opening &m, int &new_drones, int &overlord, bwgame::xy natural,
                 ExpansionTiming timing = ExpansionTiming::after_three_eggs) {
        using namespace fable::opening;
        hatch.owner = m.zerg;
        m.observe(hatch);
        for (auto larva : m.units(m.zerg, Type::Zerg_Larva)) {
            if (new_drones < 5) {
                if (m.train(larva, Type::Zerg_Drone, true))
                    ++new_drones;
            } else if (m.pool.start >= 0 && overlord < 0) {
                if (m.train(larva, Type::Zerg_Overlord, true))
                    overlord = m.frame();
            } else if (m.pool.complete >= 0 && m.eggs < 3 &&
                       (timing == ExpansionTiming::after_three_eggs || hatch.start >= 0)) {
                if (m.train(larva, Type::Zerg_Zergling, true))
                    ++m.eggs;
            } else if (m.eggs == 3 && replacement_drone_order < 0 &&
                       (hatch.order < 0 || hatch.start >= 0 || m.minerals(m.zerg) >= 350)) {
                if (m.train(larva, Type::Zerg_Drone, true))
                    replacement_drone_order = m.frame();
            } else if (hatch.start >= 0 && m.eggs == 3) {
                m.train(larva, Type::Zerg_Drone, true);
            }
        }
        const bool ready_to_expand = timing == ExpansionTiming::after_three_eggs ? m.eggs == 3 : overlord >= 0;
        if (!ready_to_expand || hatch.order >= 0 || m.minerals(m.zerg) < 150)
            return;
        const auto *type = m.fn().get_unit_type(hatch.type);
        Unit builder = nullptr;
        for (auto worker : m.units(m.zerg, Type::Zerg_Drone)) {
            if (hatch_drone) {
                if (m.id(worker) == hatch_drone) {
                    builder = worker;
                    break;
                }
            } else if (m.done(worker) && !m.reserved(worker) && !worker->worker.resources_carried &&
                       (!builder || dist2(worker->sprite->position, natural) < dist2(builder->sprite->position, natural))) {
                builder = worker;
            }
        }
        if (!builder)
            return;
        if (!hatch_drone) {
            hatch_drone = m.id(builder);
            hatch_stage = m.frame();
            m.assigned_workers.insert(hatch_drone);
            m.mining.erase(hatch_drone);
            m.move(builder, natural);  // The expansion's footprint still needs scouting.
        }
        if (hatch_tile.x < 0) {
            auto site = m.choose_build_site(hatch, &natural, false, 0, builder);
            if (!site.builder)
                return;
            hatch_tile = site.tile;
            m.move(builder, hatch_tile * 32 + type->placement_size / 2 - xy{0, 7});
        }
        if (m.minerals(m.zerg) >= type->mineral_cost) {
            hatch_order_bank = m.minerals(m.zerg);
            m.submit_build(hatch, builder, hatch_tile);
        }

    }

    void tick(fable::opening::Opening &m) {
        using namespace fable::opening;
        const int bank = m.minerals(m.zerg);
        if (!drone && bank >= 152) {
            auto site = m.choose_build_site(m.pool, nullptr, true, 176);
            if (!site.builder)
                return;
            drone = m.id(site.builder);
            tile = site.tile;
            stage = m.frame();
            stage_bank = bank;
            m.assigned_workers.insert(drone);
            m.mining.erase(drone);
            const xy center = tile * 32 + m.fn().get_unit_type(m.pool.type)->placement_size / 2;
            m.move(site.builder, center - xy{0, 7});
        }
        if (bank < 200 || !drone || order >= 0)
            return;
        auto workers = m.units(m.zerg, Type::Zerg_Drone);
        auto builder = std::find_if(workers.begin(), workers.end(), [&](Unit u) { return m.id(u) == drone; });
        if (builder == workers.end())
            throw std::runtime_error("Staged Pool Drone disappeared before the build order");
        order = m.frame();
        order_bank = bank;
        completed_drones = std::count_if(workers.begin(), workers.end(), [&](Unit u) { return m.done(u); });
        drone_eggs = 0;
        for (auto egg : m.units(m.zerg, Type::Zerg_Egg))
            if (!egg->build_queue.empty() && egg->build_queue.front()->id == Type::Zerg_Drone)
                ++drone_eggs;
        m.submit_build(m.pool, *builder, tile);
    }

    // Call after advancing to the new frame, before the controller issues any other spending order.
    void observe(const fable::opening::Opening &m) {
        if (foundation >= 0)
            return;
        const int bank = m.minerals(m.zerg);
        if (bank >= 200 && first_200 < 0) {
            first_200 = m.frame();
            first_200_bank = bank;
        }
        if (m.pool.order >= 0 && !m.units(m.zerg, m.pool.type).empty()) {
            foundation = m.frame();
            after_bank = bank;
            // This reconstruction includes any mineral return later in the same frame.
            // verify_opening.cpp independently reports the exact debit from the replay ledger.
            foundation_bank = bank + m.fn().get_unit_type(m.pool.type)->mineral_cost;
        }
    }

    void report(std::ostream &out) const {
        out << "metric pool_stage " << stage << "\nmetric pool_stage_bank " << stage_bank
            << "\nmetric pool_200 " << first_200 << "\nmetric pool_200_bank " << first_200_bank
            << "\nmetric pool_order " << order << "\nmetric pool_order_bank " << order_bank
            << "\nmetric pool_start_bank " << foundation_bank << "\nmetric pool_after_bank " << after_bank
            << "\nmetric replacement_drone_order " << replacement_drone_order
            << "\nmetric zerg_hatch_stage " << hatch_stage << "\nmetric zerg_hatch_order " << hatch.order
            << "\nmetric zerg_hatch_start " << hatch.start << "\nmetric zerg_hatch_order_bank " << hatch_order_bank
            << "\nmetric zerg_hatch_x " << hatch.position.x << "\nmetric zerg_hatch_y " << hatch.position.y
            << "\nmetric pool_drones " << completed_drones << "\nmetric pool_drone_eggs " << drone_eggs << '\n';
    }
};
