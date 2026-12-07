// Decoded ladder replay as exported by screpsections --browser-input. Keep the
// map setup, command cursor and sampling phase aligned with the native browser.
struct browser_slot {
    uint32_t slot, id, race, team, color;
};

bool has_browser_input() {
    return replay_bytes.size() >= 4 && std::memcmp(replay_bytes.data(), "BWV1", 4) == 0;
}

void load_browser_input() {
    using namespace bwgame;
    uint8_t* p = replay_bytes.data() + 4;
    uint8_t* end = replay_bytes.data() + replay_bytes.size();
    auto word = [&]() {
        if (end - p < 4) throw std::runtime_error("Truncated browser input header");
        uint32_t value;
        std::memcpy(&value, p, 4);
        p += 4;
        return value;
    };
    uint32_t frames = word(), seed = word(), recorded_turns = word(), flags = word();
    uint32_t count = word(), map_size = word(), command_size = word();
    if (!frames || frames > INT32_MAX || count < 2 || count > 8 || flags > 63 || recorded_turns > 1)
        throw std::runtime_error("Invalid browser replay settings");
    std::vector<browser_slot> slots;
    std::array<bool, 8> occupied{};
    for (uint32_t i = 0; i < count; ++i) {
        browser_slot s{word(), word(), word(), word(), word()};
        if (s.slot >= 8 || occupied[s.slot] || s.id > 255 || s.race >= 3 || s.team > 8 || s.color >= 16)
            throw std::runtime_error("Invalid browser replay player");
        occupied[s.slot] = true;
        slots.push_back(s);
    }
    if (!map_size || uint64_t(map_size) + command_size != uint64_t(end - p))
        throw std::runtime_error("Invalid browser replay section sizes");

    auto& st = player->st();
    if (flags & 1) st.unit_capacity = unit_capacity_profile::experimental_remastered_3400();
    if (flags & 2) st.projectile_capacity = projectile_capacity_profile::experimental_remastered_400();
    if (flags & 4) st.visual_capacity = visual_capacity_profile::experimental_remastered_5000_10000();
    if (flags & 8) st.order_capacity = order_capacity_profile::experimental_remastered_4000();
    if (flags & 16) st.lone_sprite_capacity = lone_sprite_capacity_profile::experimental_remastered_1000();
    if (flags & 32) st.fog_view = fog_view_profile::experimental_fixed_view_255();
    game_load_functions loader(st);
    loader.setup_info.victory_condition = 1;
    loader.setup_info.starting_units = 1;
    loader.setup_info.resource_type = 1;
    loader.setup_info.starting_minerals = 50;
    for (auto s : slots) loader.setup_info.create_melee_units_for_player[s.slot] = true;
    loader.load_map_data(p, map_size, [&] {
        st.lcg_rand_state = seed;
        for (int i = 0; i != 8; ++i) st.players[i].controller = player_t::controller_closed;
        for (auto s : slots) {
            auto& v = st.players[s.slot];
            v.controller = player_t::controller_occupied;
            v.race = static_cast<race_t>(s.race);
            v.force = s.team;
        }
    });
    player->action_st.player_id.fill(-1);
    for (auto s : slots) {
        st.players[s.slot].color = s.color;
        player->action_st.player_id[s.slot] = s.id;
    }
    auto& replay = player->replay_st;
    replay.end_frame = int(frames);
    replay.status = replay_state::load_status::ready;
    replay.actions_data_buffer.assign(p + map_size, end);
    replay.input_profile = recorded_turns ? replay_input_profile::remastered_recorded_turns : replay_input_profile::literal;
    replay.input_changes = prepare_replay_input(replay.input_profile, p + map_size, command_size);
}

void apply_display_frame_commands() {
    auto& replay = player->replay_st;
    auto& actions = replay.actions_data_buffer;
    if (!actions.empty()) bwgame::action_functions(player->st(), player->action_st).execute_actions(
        actions.data(), actions.data() + actions.size(), &replay.input_changes);
}
