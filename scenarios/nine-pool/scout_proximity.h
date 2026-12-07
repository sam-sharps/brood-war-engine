#pragma once

// Score simultaneous worker/ling positions under each worker's own Terran fog writes.
// This observer neither chooses routes nor issues commands.
struct ScoutProximity {
    struct Sample {
        int squared = INT_MAX, frame = -1;
        uint32_t ling = 0;
        xy worker{}, target{}, delta{}, tile{};
    };
    struct Worker {
        Sample centers, fog, centers_before_exit, fog_before_exit;
        int first_sight = -1, first_frame = -1, last_frame = -1, disagreements = 0;
    };
    std::array<Worker, 2> workers{};
    xy ling_size{};

    template <typename Controller>
    void observe(Controller &c, const std::vector<Unit> &scvs, const std::vector<Unit> &lings) {
        if (c.foot >= 0 || lings.empty()) return;
        int stride = c.game.state().game->map_tile_width;
        for (size_t i = 0; i < workers.size(); ++i) {
            auto worker = c.by_tag(scvs, c.scouts[i].tag);
            if (!worker) continue;
            auto &result = workers[i];
            const auto pos = worker->sprite->position;
            const unsigned bit = 1u << i;
            std::vector<xy> lit;
            for (size_t tile = 0; tile < sight_audit::tiles.size(); ++tile)
                if (sight_audit::tiles[tile] & bit) lit.push_back({int(tile % stride), int(tile / stride)});
            for (auto ling : lings) {
                if (!c.done(ling)) continue;
                if (result.first_frame < 0) result.first_frame = c.frame();
                result.last_frame = c.frame();
                auto target = ling->sprite->position;
                auto center_delta = target - pos;
                auto center_d2 = dist2(target, pos);
                auto tag = c.id(ling);
                const Sample center{center_d2, c.frame(), tag, pos, target, center_delta, {}};
                if (center_d2 < result.centers.squared) result.centers = center;
                if (c.exit_frame < 0 && center_d2 < result.centers_before_exit.squared)
                    result.centers_before_exit = center;

                bool seen = (ling->sprite->visibility_flags & (1 << c.terran)) &&
                            (sight_audit::contributors[ling->sprite] & bit);
                if (seen && result.first_sight < 0) result.first_sight = c.frame();
                const xy size = ling->unit_type->placement_size;
                ling_size = size;
                // OpenBW update_thingy_visibility uses floor((position-size/2)/32)
                // as the first tile and ceil(size/32) tiles per axis. Invert this
                // interval to find the nearest integer sprite position whose
                // footprint would overlap a tile really written by this SCV.
                const xy span{(size.x + 31) / 32, (size.y + 31) / 32};
                bool overlap = false;
                for (auto tile : lit) {
                    const xy lo = (tile - span + xy{1, 1}) * 32 + size / 2;
                    const xy hi = (tile + xy{1, 1}) * 32 + size / 2 - xy{1, 1};
                    const xy delta{std::clamp(target.x, lo.x, hi.x) - target.x,
                                   std::clamp(target.y, lo.y, hi.y) - target.y};
                    int d2 = delta.x * delta.x + delta.y * delta.y;
                    if (!d2) overlap = true;
                    const Sample footprint{d2, c.frame(), tag, pos, target, delta, tile};
                    if (d2 < result.fog.squared) result.fog = footprint;
                    if (c.exit_frame < 0 && d2 < result.fog_before_exit.squared)
                        result.fog_before_exit = footprint;
                }
                if (overlap != seen) ++result.disagreements;
            }
        }
    }
    void report() const {
        std::cout << "metric proximity_ling_width " << ling_size.x << '\n'
                  << "metric proximity_ling_height " << ling_size.y << '\n';
        for (size_t i = 0; i < workers.size(); ++i) {
            const auto &w = workers[i];
            auto emit = [&](const char *name, const Sample &s) {
                std::cout << "proximity " << i + 1 << ' ' << name << ' ' << s.frame << ' '
                    << (s.frame < 0 ? -1 : s.squared) << ' ' << s.ling << ' '
                    << s.worker.x << ' ' << s.worker.y << ' ' << s.target.x << ' ' << s.target.y << ' '
                    << s.delta.x << ' ' << s.delta.y << ' ' << s.tile.x << ' ' << s.tile.y
                    << ' ' << w.first_sight << ' ' << w.first_frame << ' ' << w.last_frame << ' '
                    << w.disagreements << '\n';
            };
            emit("centers", w.centers);
            emit("fog", w.fog);
            emit("centers_until_exit", w.centers_before_exit);
            emit("fog_until_exit", w.fog_before_exit);
        }
    }
};
