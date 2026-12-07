// Counterfactual routes for the Barracks builder. No route reads Zerg units or orders.
struct ScreenedScout : RampDefense {
    using RampDefense::RampDefense;
    const int wait_at_barracks = option("BW_FS_SCREEN_DELAY", 0);
    const int dwell = option("BW_FS_SCREEN_DWELL", 0);
    const int fraction = option("BW_FS_SCREEN_PERCENT", 0);
    int departed = -1, reached = -1;
    xy screen{}, launch{};
    xy double_scout_destination(int who, Unit w) override {
        if (!who) return CrossSpawn::double_scout_destination(who, w);
        const auto pos = w->sprite->position;
        if (frame() == scouts[1].sent) {
            launch = pos;
            const xy foot = middle(gates.front()), far = middle(starts[farthest_start(terran)].entrance);
            screen = walk_point_from(foot + (far - foot) * fraction / 100, terran_start);
        }
        if (frame() < scouts[1].sent + wait_at_barracks) return launch;
        if (departed < 0) departed = frame();
        if (fraction > 0) {
            if (reached < 0 && dist2(pos,screen) <= 32*32) reached = frame();
            if (reached < 0 || frame() < reached + dwell) return screen;
        }
        return CrossSpawn::double_scout_destination(who, w);
    }
    void report_scout_policy() const override {
        RampDefense::report_scout_policy();
        std::cout << "screen " << departed << ' ' << reached << ' ' << screen.x << ' ' << screen.y << '\n';
    }
};
