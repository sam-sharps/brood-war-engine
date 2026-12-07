// Duration-weighted SCV queue and economy observations for one replay.
#pragma once

inline std::string scv_production(bwgame::state& state, bwgame::action_state& action_state,
        const std::vector<PlayerSpec>& specs, int last_frame, std::vector<uint8_t>& commands,
        const bwgame::replay_input_changes& replay_input) {
    using namespace bwgame;
    if (state.current_frame != 0) throw std::runtime_error("SCV production requires the initial replay state");
    struct center {
        int first_frame = 0, x = 0, y = 0, active_ms = 0, idle_ms = 0;
    };
    struct economy {
        int at_cap_ms = 0;
        int64_t mineral_ms = 0;
        std::map<std::pair<size_t, unsigned>, center> centers;
    };
    std::map<int, economy> totals;
    auto copy = std::unique_ptr<bwgame::state>(new bwgame::state(copy_state(state)));
    auto inputs = std::unique_ptr<bwgame::action_state>(new bwgame::action_state(copy_state(action_state, state, *copy)));
    action_functions sim(*copy, *inputs);
    const int end_ms = int(std::min<int64_t>(600000, int64_t(last_frame + 1) * 42));
    for (int start_ms = 0; start_ms < end_ms; start_ms += 42) {
        const int width = std::min(42, end_ms - start_ms);
        sim.execute_actions(commands.data(), commands.data() + commands.size(), &replay_input);
        for (const auto& p : specs) {
            if (p.race != int(race_t::terran)) continue;
            auto& e = totals[p.slot];
            e.mineral_ms += int64_t(copy->current_minerals[p.slot]) * width;
            const int used = copy->supply_used[p.slot][p.race].raw_value;
            const int available = copy->supply_available[p.slot][p.race].raw_value;
            if (used + 2 > std::min(400, available)) e.at_cap_ms += width;
            for (const auto& u : copy->player_units[p.slot]) {
                if (u.unit_type->id != UnitTypes::Terran_Command_Center ||
                    !sim.u_completed(&u) || sim.unit_dying(&u)) continue;
                auto& cc = e.centers[{u.index, u.unit_id_generation}];
                if (!cc.active_ms) {
                    cc.first_frame = copy->current_frame;
                    cc.x = u.sprite->position.x;
                    cc.y = u.sprite->position.y;
                }
                cc.active_ms += width;
                const bool queued = std::any_of(u.build_queue.begin(), u.build_queue.end(),
                    [](const unit_type_t* type) { return type->id == UnitTypes::Terran_SCV; });
                if (!queued) cc.idle_ms += width;
            }
        }
        if (start_ms + width < end_ms) sim.next_frame();
    }
    std::ostringstream out;
    out << "{\"windowMs\":" << end_ms << ",\"players\":[";
    bool first = true;
    for (const auto& [slot, e] : totals) {
        if (!first) out << ',';
        first = false;
        out << "{\"slot\":" << slot << ",\"atCapMs\":" << e.at_cap_ms
            << ",\"mineralMs\":" << e.mineral_ms << ",\"centers\":[";
        bool first_center = true;
        for (const auto& [id, cc] : e.centers) {
            if (!first_center) out << ',';
            first_center = false;
            out << "{\"index\":" << id.first << ",\"generation\":" << id.second
                << ",\"firstFrame\":" << cc.first_frame << ",\"x\":" << cc.x << ",\"y\":" << cc.y
                << ",\"activeMs\":" << cc.active_ms << ",\"idleMs\":" << cc.idle_ms << '}';
        }
        out << "]}";
    }
    return out.str() + "]}";
}
