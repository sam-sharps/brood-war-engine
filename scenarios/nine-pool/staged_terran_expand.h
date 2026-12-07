#pragma once
#include "openbw_rush_opening.h"
#include <array>

// Keep each builder on its intended footprint and keep the minerals available until the foundation exists.
struct StagedTerranExpand {
    struct Builder {
        uint32_t tag = 0;
        bwgame::xy tile{};
        int order_bank = -1;
    };
    std::array<Builder, 4> sites{};

    static void prepare(fable::opening::Opening &m, fable::opening::Structure &b, Builder &state,
                        int stage_bank, bool order_allowed, const bwgame::xy *desired = nullptr, bool approach_first = false) {
        using namespace fable::opening;
        if (b.order >= 0 || m.minerals(b.owner) < stage_bank)
            return;
        auto workers = m.units(b.owner, Type::Terran_SCV);
        auto it = std::find_if(workers.begin(), workers.end(), [&](Unit w) { return m.id(w) == state.tag; });
        Unit worker = it == workers.end() ? nullptr : *it;
        const auto *type = m.fn().get_unit_type(b.type);
        if (!worker) {
            auto site = m.choose_build_site(b, desired, true);
            if (!site.builder)
                return;
            worker = site.builder;
            state.tag = m.id(worker);
            state.tile = site.tile;
            m.assigned_workers.insert(state.tag);
            m.mining.erase(state.tag);
            m.move(worker, state.tile * 32 + type->placement_size / 2);
        }
        if (!order_allowed || m.minerals(b.owner) < type->mineral_cost)
            return;
        const auto center = state.tile * 32 + type->placement_size / 2;
        if (approach_first && dist2(worker->sprite->position, center) > 16 * 16)
            return;
        if (!m.fn().can_place_building(worker, b.owner, type, center, true, true)) {
            // A passing SCV can briefly occupy the chosen footprint. Keep the Depot
            // builder on its one trip rather than sending it back to the minerals.
            if (approach_first)
                return;
            // Other staging policies reselect a legal footprint on their next tick.
            m.assigned_workers.erase(state.tag);
            state.tag = 0;
            return;
        }
        state.order_bank = m.minerals(b.owner);
        m.submit_build(b, worker, state.tile);
        m.assigned_workers.erase(state.tag);
    }

    int tick(fable::opening::Opening &m, fable::opening::Structure &second,
             fable::opening::Structure &cc, const bwgame::xy &natural, int used, bool depot_at_barracks_completion = false) {
        if (used >= 9)
            prepare(m, m.depot, sites[0], 56, true);
        if (m.depot.start >= 0 && used >= 10)
            prepare(m, m.racks, sites[1], 96, used >= 11);
        if (depot_at_barracks_completion) {
            // Flash normally reuses the completed Barracks builder for Depot two.
            // This scout opening needs that SCV on the map, so release a miner at the same point.
            if (m.racks.complete >= 0)
                prepare(m, second, sites[2], m.fn().get_unit_type(second.type)->mineral_cost, true, nullptr, true);
        } else if (m.racks.start >= 0 && used >= 12) {
            prepare(m, second, sites[2], 64, used >= 13);
        }
        if (second.start >= 0)
            prepare(m, cc, sites[3], 264, true, &natural);
        int reserved = 0;
        for (auto *b : {&m.depot, &m.racks, &second, &cc})
            if (b->order >= 0 && b->start < 0)
                reserved += m.fn().get_unit_type(b->type)->mineral_cost;
        return reserved;
    }

    void report(std::ostream &out) const {
        static constexpr const char *keys[] = {"depot1_order_bank", "barracks_order_bank", "depot2_order_bank", "cc_order_bank"};
        for (size_t i = 0; i < sites.size(); ++i)
            out << "metric " << keys[i] << ' ' << sites[i].order_bank << '\n';
    }
};
