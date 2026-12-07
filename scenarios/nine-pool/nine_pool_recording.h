// Verify the exported recording with a fresh replay player before publishing the game.
#pragma once
#include "replay.h"
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace nine_pool_recording {
inline uint64_t frame_signature(const bwgame::state& st, int z, int t) {
    uint64_t sum = 14695981039346656037ull;
    auto add = [&](uint32_t value) { sum = (sum ^ value) * 1099511628211ull; };
    add(st.current_frame);
    for (int owner : {z, t}) {
        add(owner);
        add(st.current_minerals[owner]);
        add(st.current_gas[owner]);
        for (auto value : st.supply_used[owner]) add(value.raw_value);
        for (auto value : st.supply_available[owner]) add(value.raw_value);
        for (const auto& u : st.player_units[owner]) {
            add(u.index);
            add(static_cast<uint32_t>(u.unit_type->id));
            add(u.hp.raw_value);
            add(u.remaining_build_time);
            add(static_cast<uint32_t>(u.order_type->id));
            if (u.sprite) {
                add(u.sprite->position.x);
                add(u.sprite->position.y);
                add(u.sprite->visibility_flags);
            }
        }
    }
    return sum;
}

template<typename AssetLoader>
void verify(const char* path, AssetLoader load, int z, int t, const std::vector<uint64_t>& expected) {
    auto replay = std::make_unique<bwgame::replay_player>();
    replay->init(load);
    replay->load_replay_file(path);
    if (replay->replay_st.end_frame != int(expected.size()))
        throw std::runtime_error("saved replay has the wrong duration");
    for (size_t frame = 0; frame < expected.size(); ++frame) {
        if (frame) replay->next_frame();
        if (frame_signature(replay->st(), z, t) != expected[frame])
            throw std::runtime_error("saved replay state differs on frame " + std::to_string(frame));
    }
}
}
