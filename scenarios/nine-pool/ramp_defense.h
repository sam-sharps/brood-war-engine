// Counterfactual responses on the measured Fighting Spirit diagonal ramps. All actions use ordinary player commands.
struct RampDefense : CrossSpawn {
    using CrossSpawn::CrossSpawn;
    std::string cue = std::getenv("BW_FS_DEFENSE_CUE") ? std::getenv("BW_FS_DEFENSE_CUE") : "none";
    static int option(const char *key, int fallback) {
        return std::getenv(key) ? std::stoi(std::getenv(key)) : fallback;
    }
    const int count = option("BW_FS_PULL", 3);
    const int delay = option("BW_FS_REACTION", 0);
    const int depth = option("BW_FS_DEPTH", 36);
    const int spacing = option("BW_FS_SPACING", 18);
    const bool runby = option("BW_FS_RUNBY", 0) != 0;
    int started = -1, formed = -1, first_arrival = -1, ready_max = 0;
    int ready_at_cross = -1, end_lings = -1;
    int first_main = -1;
    std::set<uint32_t> crossed_foot, crossed_top, entered_main;
    std::map<uint32_t, xy> worker_posts;
    std::set<uint32_t> marine_orders;
    int closest_worker_distance = -1, marine_distance = -1;
    xy nearest_worker{}, nearest_marine{};
    const bool recall_builder = option("BW_FS_RECALL_CC_SCV", 0) != 0;
    bool used_cc_scv = false;
    const bool pre_rally = option("BW_FS_MARINE_RALLY", 0) != 0;
    void rally_marine(Unit u) override {
        if (pre_rally && marine_orders.insert(id(u)).second)
            attack_move(u, marine_post());
    }
    // Gate endpoints are ordered with the home high ground on the left.
    // The Fighting Spirit mouths being tested are diagonal. Depth and lane
    // offsets count map pixels along each coordinate, as in the original T7 trial.
    xy lane_axis() const {
        const auto delta = gates.front().b - gates.front().a;
        if (std::abs(delta.x) != std::abs(delta.y) || !delta.x)
            throw std::runtime_error("Expected diagonal Fighting Spirit ramp");
        return delta / std::abs(delta.x);
    }
    xy inward_axis() const {
        const auto lane = lane_axis();
        return {-lane.y, lane.x};
    }
    xy post(int inside, int lane) const {
        return middle(gates.front()) + inward_axis() * inside + lane_axis() * lane;
    }
    int distance_up_ramp(xy pos) const {
        const auto offset = pos - middle(gates.front());
        const auto inward = inward_axis();
        return (offset.x * inward.x + offset.y * inward.y) / 2;
    }
    xy worker_post(int i) const {
        if (terran == 3) {
            // Only two SCVs fit abreast in the 5 o'clock pass. Both columns and both rows
            // have clearance for the SCV collision footprint on the map walk grid.
            const int lane = (i % 2) ? 12 : -12;
            return post(depth + (i / 2) * 20, lane);
        }
        return post(depth, ((2 * i - (count - 1)) * spacing) / 2);
    }
    xy marine_post() const { return post(depth + 75, -8); }
    void control_scouts(const std::vector<Unit> &workers, const std::vector<Unit> &lings) override {
        CrossSpawn::control_scouts(workers, lings);
        last_frame = 5600; // 61 s beyond the undefended crossing.
        int cue_frame = -1;
        if (cue != "none") {
            if (isdigit(cue.front()))
                cue_frame = std::stoi(cue);
            else if (events.count(cue))
                cue_frame = events.at(cue);
            else
                throw std::runtime_error("Unknown worker-pull cue " + cue);
        }
        if (cue_frame >= 0 && frame() >= cue_frame + delay && started < 0) {
            started = frame();
            for (Unit m : units(terran, Type::Terran_Marine)) {
                if (!done(m))
                    continue;
                int distance = dist2(m->sprite->position, middle(gates.front()));
                if (marine_distance < 0 || distance < marine_distance) {
                    marine_distance = distance;
                    nearest_marine = m->sprite->position;
                }
            }
            for (int i = 0; i < count; ++i) {
                const xy target = worker_post(i);
                Unit w = nullptr;
                if (recall_builder && i == 0 && natural_cc.start < 0) {
                    w = by_tag(workers, staged_expand.sites[3].tag);
                    if (w) {
                        // Divert the scout at the expansion and let the build policy choose a replacement.
                        used_cc_scv = true;
                        staged_expand.sites[3] = {};
                        natural_cc.order = -1;
                        natural_cc.builder = 0;
                    }
                }
                if (!w)
                    w = pick_worker(target);
                if (!w)
                    continue;
                const int distance = dist2(w->sprite->position, target);
                if (closest_worker_distance < 0 || distance < closest_worker_distance) {
                    closest_worker_distance = distance;
                    nearest_worker = w->sprite->position;
                }
                worker_posts[id(w)] = target;
                assign(w);
                move(w, target);
            }
            if (!worker_posts.empty())
                bookmark_positions["defense_pull_frame"] = nearest_worker;
        }
        int ready = 0;
        for (auto [tag, pos] : worker_posts) {
            Unit w = by_tag(workers, tag);
            if (!w)
                continue;
            const int distance = dist2(w->sprite->position, pos);
            if (distance <= 10 * 10) {
                if (first_arrival < 0) {
                    first_arrival = frame();
                    bookmark_positions["defense_first_in_position"] = w->sprite->position;
                }
                ++ready;
                if (w->order_type->id != Orders::HoldPosition && frame() % 4 == 0) {
                    select(w);
                    command(terran, "hold", {43, 0});
                }
            } else if (frame() % 16 == 0 && w->order_type->id != Orders::Move)
                move(w, pos);
        }
        if (ready == count && count > 0 && formed < 0) {
            formed = frame();
            bookmark_positions["defense_all_in_position"] = post(depth, 0);
        }
        ready_max = std::max(ready_max, ready);
        if (started >= 0) {
            for (Unit m : units(terran, Type::Terran_Marine)) {
                if (done(m) && marine_orders.insert(id(m)).second)
                    attack_move(m, marine_post());
            }
        }
        const auto g = gates.front();
        for (Unit l : lings) {
            if (!done(l))
                continue;
            const auto tag = id(l);
            if (previous.count(tag)) {
                const xy before = previous.at(tag), pos = l->sprite->position;
                if (crosses(g, before, pos)) {
                    crossed_foot.insert(tag);
                    if (ready_at_cross < 0)
                        ready_at_cross = ready;
                }
                // Downstream of ramp foot the upper terrace opens laterally. Count entering it regardless of
                // lane.
                const int s = distance_up_ramp(pos);
                const int old_s = distance_up_ramp(before);
                if (crossed_foot.count(tag) && s >= 85 && old_s < 85)
                    crossed_top.insert(tag);
                if (dist2(pos, terran_start) <= 224 * 224) {
                    entered_main.insert(tag);
                    if (first_main < 0) {
                        first_main = frame();
                        bookmark_positions["defense_first_at_main"] = pos;
                    }
                }
                // Stress the body block with a repeated run-by order, instead of aggro at the foot.
                if (runby && crossed_foot.count(tag) && !entered_main.count(tag) && frame() % 12 == 0)
                    move(l, deep_target);
                if (runby && entered_main.count(tag) && l->order_type->id == Orders::Move &&
                    frame() % 12 == 0)
                    attack_move(l, deep_target);
            }
        }
        end_lings = std::count_if(lings.begin(), lings.end(), [&](Unit l) { return done(l); });
    }
    void report_scout_policy() const override {
        CrossSpawn::report_scout_policy();
        const std::pair<const char *, int> metrics[] = {
            {"pull_frame", started},
            {"workers_assigned", int(worker_posts.size())},
            {"first_in_position", first_arrival},
            {"all_in_position", formed},
            {"max_in_position", ready_max},
            {"ready_at_first_foot", ready_at_cross},
            {"lings_at_foot", int(crossed_foot.size())},
            {"lings_past_ramp", int(crossed_top.size())},
            {"lings_at_main", int(entered_main.size())},
            {"first_at_main", first_main},
            {"lings_alive", end_lings},
            {"scvs_lost", int(workers_dead.size())},
            {"marines_lost", int(marines_dead.size())},
            {"end_frame", last_frame},
            {"nearest_worker_x", nearest_worker.x},
            {"nearest_worker_y", nearest_worker.y},
            {"nearest_marine_x", nearest_marine.x},
            {"nearest_marine_y", nearest_marine.y},
            {"recalled_builder", int(used_cc_scv)},
            {"worker_distance", closest_worker_distance < 0 ? -1 : int(std::sqrt(closest_worker_distance))},
            {"marine_distance", marine_distance < 0 ? -1 : int(std::sqrt(marine_distance))}};
        for (auto [key, value] : metrics)
            std::cout << "metric defense_" << key << ' ' << value << '\n';
    }
};
