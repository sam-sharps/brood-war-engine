#include "tank_expand.h"
#include "installed_game_data.h"

using namespace tank_expand;
int main(int argc, char **argv) {
    try {
        if (argc != 9 && !(argc == 10 && std::string(argv[9]) == "west-factory"))
            throw std::runtime_error(
                "expected map.chk INSTALL out.rep cc-first|bunker-first bunker-frame fire|run frames worker-cap [west-factory]");
        InstalledGameData storage(argv[2]);
        auto load = [&](a_vector<uint8_t>& dst, a_string name) { storage(dst, name); };
        std::vector<fable::control_player> players{{3, race_t::terran, 0, "Tank Expand"},
                                                   {1, race_t::protoss, 0, "Range Expand"}};
        Session session(load, bytes(argv[1]), 1795442400, players, fable::control_game_mode::one_on_one);
        Duel d(session, std::string(argv[4]) == "cc-first", std::stoi(argv[5]), std::string(argv[6]) == "fire",
               std::stoi(argv[8]), argc == 10);
        for (int i = 0; i <= std::stoi(argv[7]); ++i) {
            session.advance_to(i);
            d.tick();
        }
        if (std::string(argv[3]) != "-")
            session.save_legacy_replay(argv[3]);
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
