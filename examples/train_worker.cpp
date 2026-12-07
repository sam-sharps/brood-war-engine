// Start a game, train one Terran SCV, and save the frame it completes.
#include "installed_game_data.h"
#include "openbw_control_session.h"

#include <fstream>
#include <iostream>
#include <iterator>

int main(int argc, char** argv) {
    if (argc != 4) {
        std::cerr << "Usage: train-worker STARCRAFT_INSTALL MAP.chk NEW_OUTPUT.rep\n";
        return 2;
    }
    try {
        std::ifstream input(argv[2], std::ios::binary);
        if (!input) throw std::runtime_error("Could not open the map");
        using ByteIterator = std::istreambuf_iterator<char>;
        std::vector<uint8_t> map{ByteIterator{input}, ByteIterator{}};
        if (input.bad()) throw std::runtime_error("Could not read the map");
        InstalledGameData assets(argv[1]);
        const std::vector<fable::control_player> players{
            {0, bwgame::race_t::terran, 0, "Terran"},
            {1, bwgame::race_t::zerg, 0, "Zerg"},
        };
        auto load_asset = [&](bwgame::a_vector<uint8_t>& out, bwgame::a_string name) { assets(out, name); };
        fable::control_session game(load_asset, std::move(map), 12345u, players);
        const auto& state = game.state();
        auto scvs = [&] {
            int count = 0;
            for (const auto& unit : state.player_units[0])
                if (unit.unit_type->id == bwgame::UnitTypes::Terran_SCV && game.game().funcs().u_completed(&unit))
                    ++count;
            return count;
        };
        const int initial_workers = scvs();
        const auto& units = state.player_units[0];
        auto center = std::find_if(units.begin(), units.end(), [](const auto& unit) {
            return unit.unit_type->id == bwgame::UnitTypes::Terran_Command_Center;
        });
        if (center == units.end()) throw std::runtime_error("Terran has no Command Center in slot 0");
        const auto id = game.game().funcs().get_unit_id(&*center).raw_value;
        const uint8_t scv = static_cast<uint8_t>(bwgame::UnitTypes::Terran_SCV);
        if (!game.submit(0, {0x09, 1, uint8_t(id), uint8_t(id >> 8)}) || !game.submit(0, {0x1f, scv, 0}))
            throw std::runtime_error("Select or Train was rejected");

        while (scvs() == initial_workers && state.current_frame < 400)
            game.advance_to(state.current_frame + 1);
        if (scvs() != initial_workers + 1) throw std::runtime_error("SCV did not complete within 400 frames");
        game.save_legacy_replay(argv[3]);
        std::cout << "frame=" << state.current_frame << " starting_scvs=" << initial_workers
                  << " completed_scvs=" << scvs() << " banked_minerals=" << state.current_minerals[0] << '\n';
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
