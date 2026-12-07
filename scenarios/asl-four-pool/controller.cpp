// A Fastest, One-on-One control session. Only player commands change the game.
#include "openbw_rush_opening.h"
#include "installed_game_data.h"

namespace {
using namespace fable::opening;
struct Match : Opening {
    using Opening::Opening;
    bool tick() {
        observe(pool);
        observe(depot);
        observe(racks);
        for (auto marine : units(terran, Type::Terran_Marine)) {
            if (!first_marine_id)
                first_marine_id = id(marine);
            if (id(marine) == first_marine_id && done(marine) && marine_complete < 0)
                marine_complete = frame();
        }
        auto lings = units(zerg, Type::Zerg_Zergling);
        for (auto ling : lings) {
            if (!done(ling))
                continue;
            const auto tag = id(ling);
            const xy pos = ling->sprite->position;
            auto prev = previous.find(tag);
            if (prev != previous.end() && std::any_of(gates.begin(), gates.end(), [&](const Gate &gate) {
                    return crosses(gate, prev->second, pos);
                })) {
                leading_ling_id = tag;
                before = prev->second;
                arrival = pos;
                return true;
            }
        }
        for (auto ling : lings) {
            if (!done(ling))
                continue;
            auto tag = id(ling);
            if (!previous.count(tag)) {
                if (first_ling < 0)
                    first_ling = frame();
                move(ling, move_target);
            }
            previous[tag] = ling->sprite->position;
        }
        // Four starting Drones save the first 200. Bank all three larvae for the
        // first six Zerglings. Terran opens 9 Depot, 11 Barracks and continuous SCVs.
        build(pool);
        if (supply(terran) >= 9)
            build(depot);
        if (supply(terran) >= 11)
            build(racks);
        if (racks.complete >= 0)
            for (auto b : units(terran, Type::Terran_Barracks))
                if (train(b, Type::Terran_Marine) && marine_order < 0)
                    marine_order = frame();
        int used = supply(terran);
        if ((used < 9 || depot.start >= 0) && (used < 11 || racks.start >= 0)) {
            for (auto cc : units(terran, Type::Terran_Command_Center))
                train(cc, Type::Terran_SCV);
        }
        if (eggs < 3 && pool.complete >= 0)
            for (auto larva : units(zerg, Type::Zerg_Larva))
                if (eggs < 3 && train(larva, Type::Zerg_Zergling, true))
                    ++eggs;
        if (frame() % 4 == 0) {
            mine(zerg, Type::Zerg_Drone, zerg_start);
            mine(terran, Type::Terran_SCV, terran_start);
        }
        return false;
    }

    void report(uint32_t seed) const {
        auto value = [](int n) { return n >= 0 ? std::to_string(n) : std::string("null"); };
        auto point = [](xy p) { return "[" + std::to_string(p.x) + "," + std::to_string(p.y) + "]"; };
        int barracks_remaining = -1, marine_remaining = -1, living = 0;
        for (auto u : units(terran, Type::Terran_Barracks))
            barracks_remaining = done(u) ? 0 : u->remaining_build_time;
        for (auto u : units(terran, Type::Terran_Marine))
            if (id(u) == first_marine_id)
                marine_remaining = done(u) ? 0 : u->remaining_build_time;
        if (marine_order >= 0 && !first_marine_id)
            marine_remaining = fn().get_unit_type(Type::Terran_Marine)->build_time;
        for (auto u : units(zerg, Type::Zerg_Zergling))
            if (done(u))
                ++living;
        std::cout << "{\"seed\":" << seed << ",\"arrivalFrame\":" << frame() << ",\"landing\":" << point(arrival)
                  << ",\"previous\":" << point(before) << ",\"moveTarget\":" << point(move_target)
                  << ",\"lingId\":" << leading_ling_id << ",\"lings\":" << living
                  << ",\"zergStart\":" << point(zerg_start) << ",\"terranStart\":" << point(terran_start)
                  << ",\"poolOrderFrame\":" << value(pool.order) << ",\"poolOrderSupply\":" << pool.order_supply
                  << ",\"poolStartFrame\":" << value(pool.start)
                  << ",\"poolCompletedFrame\":" << value(pool.complete)
                  << ",\"firstLingFrame\":" << value(first_ling) << ",\"depotOrderFrame\":" << value(depot.order)
                  << ",\"depotOrderSupply\":" << depot.order_supply
                  << ",\"barracksOrderFrame\":" << value(racks.order)
                  << ",\"barracksOrderSupply\":" << racks.order_supply
                  << ",\"barracksStartFrame\":" << value(racks.start)
                  << ",\"barracksCompletedFrame\":" << value(racks.complete)
                  << ",\"barracksRemainingFrames\":" << value(barracks_remaining)
                  << ",\"marineOrderFrame\":" << value(marine_order)
                  << ",\"marineCompletedFrame\":" << value(marine_complete)
                  << ",\"marineRemainingFrames\":" << value(marine_remaining) << "}\n";
    }
};

int run(int argc, char **argv) {
    if (argc != 8)
        throw std::invalid_argument("usage: four-pool MAP.chk OUT.rep ZERG_SLOT TERRAN_SLOT GATES.txt SEED INSTALL");
    auto seed = uint32_t(std::stoul(argv[6]));
    int z = std::stoi(argv[3]), t = std::stoi(argv[4]);
    const auto gates = read_gates(argv[5]);
    auto map = bytes(argv[1]);
    InstalledGameData storage(argv[7]);
    auto load = [&](a_vector<uint8_t>& dst, a_string name) { storage(dst, name); };
    std::vector<fable::control_player> players{{z, race_t::zerg, 0, "Four Pool"},
                                               {t, race_t::terran, 0, "11 Barracks"}};
    Session session(load, std::move(map), seed, players, fable::control_game_mode::one_on_one);
    std::ostringstream trace;
    Match match(session, z, t, gates, trace);
    for (int frame = 0; frame <= 9000; ++frame) {
        session.advance_to(frame);
        if (!match.tick())
            continue;
        if (match.pool.order_supply != 4 || match.racks.order_supply != 11 || match.previous.size() != 6)
            throw std::runtime_error("arrival preceded the specified opening");
        session.save_legacy_replay(argv[2]);
        std::ofstream commands(fs::path(argv[2]).replace_extension(".commands.tsv"));
        commands.exceptions(std::ios::badbit | std::ios::failbit);
        commands << trace.str();
        match.report(seed);
        return 0;
    }
    throw std::runtime_error(
        "no Zergling crossed the directed gate by frame 9000; check its orientation and the ground route"
        " (pool " +
        std::to_string(match.pool.start) + ", first ling " + std::to_string(match.first_ling) + ")");
}
} // namespace

int main(int argc, char **argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
