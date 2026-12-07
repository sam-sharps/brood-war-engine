#pragma once
// Two ordinary player command streams. All observations read the engine after stepping.
#include "openbw_rush_opening.h"
#include <climits>
#include <set>

namespace tank_expand {
using namespace fable::opening;
#include "protoss_range.h"

struct Building {
    const char *name;
    Type type;
    xy center;
    int opening_frame;
    Unit worker = nullptr, unit = nullptr;
    bool ordered = false;
};

struct Duel {
    static constexpr int terran = 3, protoss = 1;
    Session &game;
    xy home[8]{};
    // The natural CC sits on the resource centroid. The Bunker covers its approach from middle.
    Building depot{"depot", Type::Terran_Supply_Depot, {3696, 3776}, 0};
    Building racks{"rax", Type::Terran_Barracks, {3680, 3856}, 2064};
    Building refinery{"refinery", Type::Terran_Refinery, {3808, 3616}, 2410};
    Building depot2{"depot2", Type::Terran_Supply_Depot, {3696, 3712}, 3302};
    Building factory{"factory", Type::Terran_Factory, {3872, 3408}, 0};
    Building cc{"cc", Type::Terran_Command_Center, {3584, 2864}, 0};
    Building bunker{"bunker", Type::Terran_Bunker, {3376, 2880}, 0};
    Building depot3{"depot3", Type::Terran_Supply_Depot, {3728, 3648}, 0};
    Building second_factory{"second_factory", Type::Terran_Factory, {3712, 3408}, 0};
    ProtossRange opponent;
    bool cc_first, fire;
    int bunker_after, worker_cap, marine_orders = 0;
    Unit scout = nullptr, lead = nullptr;
    std::set<unsigned> gas, reserved, staging, completed_goons;
    std::set<unsigned> bunker_marines;
    std::map<unsigned, unsigned> field;
    std::map<std::string, int> events;
    xy last{}, launch{};
    int scout_leg = 0, last_shop_order = -1000;
    std::array<Building, 6> depots{{{"supply_4", Type::Terran_Supply_Depot, {3616, 3776}, 0},
                                    {"supply_5", Type::Terran_Supply_Depot, {3552, 3776}, 0},
                                    {"supply_6", Type::Terran_Supply_Depot, {3584, 3840}, 0},
                                    {"supply_7", Type::Terran_Supply_Depot, {3552, 3552}, 0},
                                    {"supply_8", Type::Terran_Supply_Depot, {3520, 3488}, 0},
                                    {"supply_9", Type::Terran_Supply_Depot, {3456, 3552}, 0}}};
    std::set<unsigned> natural_miners;
    unsigned additional_tanks = 0, vultures_ordered = 0;
    int transfer_count = 6;
    bool transferred = false, recall_scout = true, sustained_tanks = true;
    auto fn() const { return game.game().funcs(); }
    int frame() const { return game.state().current_frame; }
    int supply(int who) const { return game.state().supply_used[who][who == terran ? 1 : 2].integer_part(); }
    unsigned id(Unit u) const { return fn().get_unit_tag32(u); }
    int wire(Unit u) const { return fn().get_unit_id(u).raw_value; }
    bool done(Unit u) const { return fn().u_completed(u); }
    int minerals(int who) const { return game.state().current_minerals[who]; }
    int gas_bank(int who) const { return game.state().current_gas[who]; }
    void event(const std::string &key, xy pos = {}) {
        if (events.emplace(key, frame()).second)
            std::cout << key << ' ' << frame() << ' ' << pos.x << ' ' << pos.y << ' ' << minerals(terran) << ' '
                      << gas_bank(terran) << ' ' << supply(terran) << '\n';
    }
    std::vector<Unit> of(int who, Type type) const {
        std::vector<Unit> out;
        for (const auto &u : game.state().player_units[who])
            if (u.unit_type->id == type && u.sprite && u.hp.raw_value > 0 && u.order_type->id != Orders::Die)
                out.push_back(&u);
        std::sort(out.begin(), out.end(), [&](Unit a, Unit b) { return id(a) < id(b); });
        return out;
    }
    void select(int who, Unit u) {
        Packet p{9, 1};
        word(p, wire(u));
        if (!game.submit(who, p))
            throw std::runtime_error("selection rejected");
    }
    void right(int who, Unit u, xy dest, Unit target = nullptr) {
        select(who, u);
        Packet p{20};
        word(p, dest.x);
        word(p, dest.y);
        word(p, target ? wire(target) : 0);
        word(p, int(Type::None));
        p.push_back(0);
        if (!game.submit(who, p))
            throw std::runtime_error("move rejected");
    }
    int free_minerals() const {
        int available = minerals(terran);
        for (auto b : {&depot, &racks, &refinery, &depot2, &factory, &cc, &bunker, &depot3, &second_factory})
            if (b->ordered && !b->unit)
                available -= fn().get_unit_type(b->type)->mineral_cost;
        for (const auto &b : depots)
            if (b.ordered && !b.unit)
                available -= fn().get_unit_type(b.type)->mineral_cost;
        if (last_shop_order == frame())
            available -= 50;
        return available;
    }
    int free_gas() const {
        int available = gas_bank(terran);
        for (const auto *b : {&factory, &second_factory})
            if (b->ordered && !b->unit)
                available -= fn().get_unit_type(b->type)->gas_cost;
        if (last_shop_order == frame())
            available -= 50;
        return available;
    }
    virtual bool train(int who, Unit u, Type type) {
        if (!u || !done(u) || !u->build_queue.empty())
            return false;
        auto t = fn().get_unit_type(type);
        if ((who == terran && (free_minerals() < t->mineral_cost || free_gas() < t->gas_cost)) ||
            !fn().player_has_supply_and_resources_for(who, t, true) || !fn().unit_can_build(u, t))
            return false;
        select(who, u);
        Packet p{31};
        word(p, int(type));
        return game.submit(who, p);
    }
    bool build(int who, Unit w, Type type, xy tile) {
        select(who, w);
        Packet p{12, uint8_t(who == terran ? Orders::PlaceBuilding : Orders::PlaceProtossBuilding)};
        word(p, tile.x);
        word(p, tile.y);
        word(p, int(type));
        return game.submit(who, p);
    }
    xy find_site(int who, Type type, Unit w, xy wanted, bool exact = false) const {
        auto f = fn();
        auto ut = f.get_unit_type(type);
        xy half = ut->placement_size / 2;
        xy base = (wanted - half + xy{16, 16}) / 32, best{-1, -1};
        int rank = INT_MAX, r = exact ? 0 : 5;
        for (int y = base.y - r; y <= base.y + r; ++y)
            for (int x = base.x - r; x <= base.x + r; ++x) {
                xy p = xy{x, y} * 32 + half;
                if (dist2(p, wanted) >= rank || !f.can_place_building(w, who, ut, p, true, false))
                    continue;
                if (type == Type::Terran_Factory) {
                    const auto shop = f.get_unit_type(Type::Terran_Machine_Shop);
                    xy addon = p - half + shop->addon_position + shop->placement_size / 2;
                    if (!f.can_place_building(w, who, shop, addon, true, false))
                        continue;
                }
                rank = dist2(p, wanted);
                best = p;
            }
        return best;
    }
    Type worker(int who) const { return who == terran ? Type::Terran_SCV : Type::Protoss_Probe; }
    Unit near_worker(int who, xy p) const {
        Unit best = nullptr;
        std::tuple<bool, int, unsigned> rank{true, INT_MAX, 0};
        for (Unit w : of(who, worker(who))) {
            if (!done(w) || gas.count(id(w)) || reserved.count(id(w)) ||
                (w->sprite->flags & sprite_t::flag_hidden))
                continue;
            // Let a mineral carrier deliver its load when another SCV can take the job.
            auto s = std::make_tuple(who == terran && w->carrying_flags != 0,
                                     dist2(w->sprite->position, p), id(w));
            if (s < rank) {
                best = w;
                rank = s;
            }
        }
        return best;
    }
    void set_gas(int who, int wanted) {
        auto facilities = of(who, who == terran ? Type::Terran_Refinery : Type::Protoss_Assimilator);
        if (facilities.empty() || !done(facilities[0]))
            return;
        auto g = facilities[0];
        int n = 0;
        for (auto w : of(who, worker(who)))
            if (gas.count(id(w)))
                ++n;
        for (auto w : of(who, worker(who)))
            if (n > wanted && gas.count(id(w)) && !(w->sprite->flags & sprite_t::flag_hidden)) {
                gas.erase(id(w));
                field.erase(id(w));
                --n;
            }
        while (n < wanted) {
            auto w = near_worker(who, g->sprite->position);
            if (!w)
                break;
            gas.insert(id(w));
            field.erase(id(w));
            right(who, w, g->sprite->position, g);
            ++n;
        }
    }
    void assign_mineral(int who, Unit w, xy base) {
        Unit best = nullptr;
        std::tuple<int, int, unsigned> rank{INT_MAX, INT_MAX, 0};
        for (const auto &m : game.state().player_units[11]) {
            if (!m.sprite || !fn().unit_is_mineral_field(&m) || !m.building.resource.resource_count ||
                dist2(m.sprite->position, base) > 325 * 325)
                continue;
            int load = 0;
            for (auto a : field)
                if (a.second == id(&m))
                    ++load;
            auto s = std::make_tuple(load, dist2(w->sprite->position, m.sprite->position), id(&m));
            if (s < rank) {
                rank = s;
                best = &m;
            }
        }
        if (best) {
            field[id(w)] = id(best);
            right(who, w, best->sprite->position, best);
        }
    }
    void mine(int who) {
        if (who != terran || !cc.unit || !done(cc.unit)) {
            for (auto w : of(who, worker(who))) {
                if (!done(w) || gas.count(id(w)) || reserved.count(id(w)))
                    continue;
                if (!field.count(id(w)) || w->order_type->id == Orders::PlayerGuard)
                    assign_mineral(who, w, home[who]);
            }
            return;
        }
        auto workers = of(terran, Type::Terran_SCV);
        if (!transferred) {
            // Transfer the requested number of available mineral workers. Prefer empty hands and
            // the shortest walk. Carrying workers finish their deposit first.
            std::vector<Unit> candidates;
            for (auto w : workers)
                if (done(w) && field.count(id(w)) && !reserved.count(id(w)) && !gas.count(id(w)) &&
                    !(w->sprite->flags & sprite_t::flag_hidden) && !w->carrying_flags)
                    candidates.push_back(w);
            if (int(candidates.size()) >= transfer_count) {
                std::sort(candidates.begin(), candidates.end(), [&](Unit a, Unit b) {
                    return std::make_pair(dist2(a->sprite->position, cc.center), id(a)) <
                           std::make_pair(dist2(b->sprite->position, cc.center), id(b));
                });
                for (int i = 0; i < transfer_count; i++) {
                    auto w = candidates[i];
                    natural_miners.insert(id(w));
                    field.erase(id(w));
                    assign_mineral(terran, w, cc.center);
                }
                transferred = true;
                event("workers_transfer", cc.center);
            }
        }
        for (auto w : workers) {
            if (!done(w) || gas.count(id(w)) || reserved.count(id(w)))
                continue;
            if (field.count(id(w)) && w->order_type->id != Orders::PlayerGuard)
                continue;
            if (dist2(w->sprite->position, cc.center) < dist2(w->sprite->position, home[terran]))
                natural_miners.insert(id(w));
            assign_mineral(terran, w, natural_miners.count(id(w)) ? cc.center : home[terran]);
        }
    }
    void stage(Building &b, xy p) {
        if (b.worker)
            return;
        b.worker = near_worker(terran, p);
        if (!b.worker)
            return;
        reserved.insert(id(b.worker));
        field.erase(id(b.worker));
        right(terran, b.worker, p);
        event(std::string(b.name) + "_worker_sent", p);
    }
    void order(Building &b, bool exact = false) {
        if (b.ordered)
            return;
        auto ut = fn().get_unit_type(b.type);
        if (free_minerals() < ut->mineral_cost || free_gas() < ut->gas_cost)
            return;
        auto w = b.worker ? b.worker : near_worker(terran, b.center);
        if (!w || !fn().unit_can_build(w, ut))
            return;
        auto p = find_site(terran, b.type, w, b.center, exact);
        if (p.x < 0)
            return;
        if (build(terran, w, b.type, (p - ut->placement_size / 2) / 32)) {
            b.worker = w;
            b.ordered = true;
            b.center = p;
            reserved.insert(id(w));
            field.erase(id(w));
            event(std::string(b.name) + "_order", p);
        }
    }
    void observe(Building &b) {
        if (!b.ordered)
            return;
        if (!b.unit)
            for (auto u : of(terran, b.type))
                if (u->sprite->position == b.center) {
                    b.unit = u;
                    event(std::string(b.name) + "_foundation", b.center);
                    break;
                }
        if (b.unit && done(b.unit) && !events.count(std::string(b.name) + "_finished")) {
            event(std::string(b.name) + "_finished", b.center);
            reserved.erase(id(b.worker));
            field.erase(id(b.worker));
        }
    }
    void build_army() {
        if (!sustained_tanks || !events.count("tank_order"))
            return;
        if (train(terran, factory.unit, Type::Terran_Siege_Tank_Tank_Mode))
            event("extra_tank_" + std::to_string(++additional_tanks), factory.center);
        // The second Factory builds Vultures while the first retains its Machine Shop for Tanks.
        if (cc.unit && bunker.unit)
            order(second_factory);
        if (second_factory.unit && train(terran, second_factory.unit, Type::Terran_Vulture))
            event("vulture_" + std::to_string(++vultures_ordered) + "_order", second_factory.center);
        if (second_factory.unit && additional_tanks && !events.count("spider_mines_order")) {
            const auto *mines = fn().get_tech_type(bwgame::TechTypes::Spider_Mines);
            auto shop = factory.unit->building.addon;
            if (shop && free_minerals() >= mines->mineral_cost && free_gas() >= mines->gas_cost &&
                fn().unit_can_research(shop, mines)) {
                select(terran, shop);
                if (game.submit(terran, {48, static_cast<uint8_t>(mines->id)}))
                    event("spider_mines_order", shop->sprite->position);
            }
        }
    }
    void tech() {
        if (!factory.unit || !done(factory.unit))
            return;
        const auto shop = fn().get_unit_type(Type::Terran_Machine_Shop);
        const auto p = factory.center - factory.unit->unit_type->placement_size / 2 + shop->addon_position;
        if (!events.count("shop_foundation") && frame() - last_shop_order >= 8 && free_minerals() >= 50 &&
            gas_bank(terran) >= 50) {
            select(terran, factory.unit);
            Packet q{12, uint8_t(Orders::PlaceAddon)};
            word(q, p.x / 32);
            word(q, p.y / 32);
            word(q, int(shop->id));
            if (game.submit(terran, q)) {
                last_shop_order = frame();
                event("shop_order", p + shop->placement_size / 2);
            }
        }
        for (auto s : of(terran, shop->id)) {
            event("shop_foundation", s->sprite->position);
            if (done(s)) {
                event("shop_finished", s->sprite->position);
                if (!events.count("tank_order") && train(terran, factory.unit, Type::Terran_Siege_Tank_Tank_Mode))
                    event("tank_order", factory.center);
            }
        }
        for (auto t : of(terran, Type::Terran_Siege_Tank_Tank_Mode))
            if (done(t))
                event("tank_finished", t->sprite->position);
    }
    void scouting() {
        const xy ne{3808, 272}, nw{288, 240};
        if (!scout && supply(terran) >= 12) {
            scout = near_worker(terran, ne);
            if (!scout)
                return;
            reserved.insert(id(scout));
            field.erase(id(scout));
            sight_audit::scout[0] = id(scout);
            right(terran, scout, ne);
            event("scout12_sent", scout->sprite->position);
            scout_leg = 1;
        }
        if (!scout || !scout->sprite || scout->hp.raw_value <= 0)
            return;
        const auto sees = [](xy p) { return sight_audit::at((p.y / 32) * 128 + p.x / 32) & 1; };
        if (scout_leg == 1 && sees(ne)) {
            event("scout_ne_empty", scout->sprite->position);
            right(terran, scout, nw);
            scout_leg = 2;
        }
        // Reaching the occupied main establishes the race and tech. Return down its exit
        // and watch the approach from the side, leaving the ramp center clear.
        if (scout_leg == 2 && sees(nw)) {
            event("scout_nw_found", scout->sprite->position);
            right(terran, scout, {553, 1080});
            scout_leg = 3;
        }
    }
    virtual void place_natural(bool due) {
        if (!cc_first && bunker.worker && due)
            order(bunker, true);
        if (cc_first || bunker.unit)
            order(cc, true);
        if (cc_first && cc.unit && bunker.worker && due)
            order(bunker, true);
    }
    virtual bool hold_workers() {
        return supply(terran) - marine_orders >= worker_cap && (!cc.unit || !bunker.unit);
    }
    int gas_workers(int total_gas) const {
        // Keep a third SCV on minerals until the first four gas deliveries. Once the Factory
        // is funded one worker supplies the Shop and Tank. Refill gas immediately on Tank purchase.
        if (total_gas < 32) return 2;
        if (total_gas < 100 || events.count("tank_order")) return 3;
        return 1;
    }
    void supply_depots() {
        if (!depot3.unit || !done(depot3.unit) || !events.count("tank_order"))
            return;
        int capacity = game.state().supply_available[terran][1].integer_part();
        // Count an imminent natural only when it will actually finish before the next worker cycle.
        if (cc.unit && !done(cc.unit) && cc.unit->remaining_build_time <= 150)
            capacity += 10;
        for (auto &b : depots) {
            observe(b);
            if (b.unit && done(b.unit))
                continue;
            if (capacity - supply(terran) <= 7)
                order(b);
            break;
        }
    }
    void terran_tick() {
        for (auto b : {&depot, &racks, &refinery, &depot2, &factory, &cc, &bunker, &depot3, &second_factory})
            observe(*b);
        tech();
        scouting();
        if (recall_scout && events.count("goon_in_bunker_range") && !events.count("scout_recalled")) {
            if (!scout || !done(scout) || scout->owner != terran || scout->hp.raw_value <= 0)
                throw std::runtime_error("opening scout unavailable for recall");
            event("scout_recalled", scout->sprite->position);
            reserved.erase(id(scout));
            assign_mineral(terran, scout, home[terran]);
        }

        if (!depot.ordered && supply(terran) >= 8) {
            // Send the builder as SCV eight approaches completion. Buying SCV nine
            // opens the Depot trigger on the next frame, before the 10-supply cap.
            auto town = of(terran, Type::Terran_Command_Center).front();
            auto in_training = town->current_build_unit;
            if (supply(terran) >= 9 || (in_training && in_training->remaining_build_time <= 80))
                stage(depot, depot.center);
            if (supply(terran) >= 9)
                order(depot);
        }
        for (auto b : {&racks, &refinery, &depot2}) {
            int lead = b == &depot2 ? 80 : 65;
            if (frame() >= b->opening_frame - lead && frame() < b->opening_frame)
                stage(*b, b->center);
            if (frame() >= b->opening_frame)
                order(*b);
        }
        if (!factory.ordered && gas_bank(terran) >= 100 && free_minerals() >= 180) {
            stage(factory, factory.center);
            order(factory);
        }
        int total_gas = game.state().total_gas_gathered[terran];
        set_gas(terran, gas_workers(total_gas));
        const int marine_target = second_factory.unit && events.count("goon_in_bunker_range") ? 4 : 2;
        if (racks.unit && marine_orders < marine_target && (marine_orders == 0 || factory.unit) &&
            train(terran, racks.unit, Type::Terran_Marine))
            event("marine_" + std::to_string(++marine_orders) + "_order", racks.center);
        if (factory.unit) {
            // On Bunker first, reuse its builder when possible. If the 400 minerals
            // arrive before it finishes, order() can still dispatch a separate SCV.
            if ((cc_first || (bunker.unit && done(bunker.unit))) && free_minerals() >= 300)
                stage(cc, cc.center);
            const bool sight = events.count("scout_sees_outbound_dragoon");
            const bool due = bunker_after < 0 ? sight : frame() >= bunker_after;
            bool stage_worker = bunker_after == -2 ? sight : events.count("marine_2_finished") != 0;
            if (bunker_after == 0)
                stage_worker = cc_first ? cc.worker != nullptr : frame() >= 4200;
            if (stage_worker)
                stage(bunker, bunker.center);
            place_natural(due);
            // Leave room for two SCVs during Depot construction and the two-supply Tank.
            if (supply(terran) >= 23)
                order(depot3);
        }
        for (auto m : of(terran, Type::Terran_Marine))
            if (done(m)) {
                if (staging.insert(id(m)).second) {
                    int i = staging.size();
                    event("marine_" + std::to_string(i) + "_finished", m->sprite->position);
                    if (i <= 2) {
                        bunker_marines.insert(id(m));
                        right(terran, m, bunker.center + xy{30 + i * 7, 36});
                    } else
                        right(terran, m, {3536, 3024});
                }
                if (bunker_marines.count(id(m)) && bunker.unit && done(bunker.unit) &&
                    !events.count("board_" + std::to_string(id(m)))) {
                    right(terran, m, bunker.center, bunker.unit);
                    event("board_" + std::to_string(id(m)), m->sprite->position);
                }
            }
        if (bunker.unit && done(bunker.unit)) {
            auto f = fn();
            int n = 0;
            for (auto u : f.loaded_units(bunker.unit))
                if (u->unit_type->id == Type::Terran_Marine)
                    ++n;
            if (n >= 1)
                event("one_loaded", bunker.center);
            if (n >= 2)
                event("two_loaded", bunker.center);
        }
        // Construction orders already commit their cost in free_minerals(). An
        // upcoming building by itself is no reason to leave a payable SCV idle.
        if (!(factory.unit && !events.count("tank_order") && hold_workers()))
            for (auto u : of(terran, Type::Terran_Command_Center))
                train(terran, u, Type::Terran_SCV);
        mine(terran);
        build_army();
        supply_depots();
    }
    void direct_attack() {
        for (auto d : of(protoss, Type::Protoss_Dragoon))
            if (done(d) && completed_goons.insert(id(d)).second)
                event("dragoon_" + std::to_string(completed_goons.size()) + "_finished", d->sprite->position);
        if (!lead)
            for (auto d : of(protoss, Type::Protoss_Dragoon))
                if (done(d)) {
                    lead = d;
                    last = launch = d->sprite->position;
                    event("dragoon_departure", launch);
                    right(protoss, d, home[terran]);
                    break;
                }
        if (!lead || !lead->sprite || lead->unit_type->id != Type::Protoss_Dragoon || lead->owner != protoss ||
            lead->hp.raw_value <= 0 || lead->order_type->id == Orders::Die)
            return;
        const auto p = lead->sprite->position;
        auto f = fn();
        bool scouted =
            (lead->sprite->visibility_flags & (1 << terran)) && (sight_audit::contributors[lead->sprite] & 1);
        if (scouted) {
            event("scout_sees_completed_dragoon", p);
            if (dist2(p, launch) >= 32 * 32 && dist2(p, home[terran]) < dist2(launch, home[terran])) {
                event("scout_sees_outbound_dragoon", p);
                if (events.at("scout_sees_outbound_dragoon") == frame())
                    event("scout_position_on_contact", scout->sprite->position);
            }
        }
        auto test = [&](const char *key, const Building &b) {
            auto a = f.unit_sprite_bounding_box(lead),
                 ground = f.unit_type_bounding_box(f.get_unit_type(b.type), b.center);
            if (f.xy_length(f.rect_difference(a, ground)) <=
                f.weapon_max_range(lead, lead->unit_type->ground_weapon))
                event(key, p);
        };
        test("goon_in_bunker_range", bunker);
        test("goon_in_cc_range", cc);
        Unit target = nullptr;
        std::string target_kind;
        auto in_range = [&](Unit u) {
            return u && u->sprite && u->hp.raw_value > 0 &&
                   f.units_distance(lead, u) <= f.weapon_max_range(lead, lead->unit_type->ground_weapon);
        };
        for (auto m : of(terran, Type::Terran_Marine))
            if (done(m) && !f.u_loaded(m) && in_range(m)) {
                event("goon_in_exposed_marine_range", p);
                target = m;
                target_kind = "marine";
            }
        if (in_range(cc.unit)) {
            target = cc.unit;
            target_kind = "cc";
        }
        if (in_range(bunker.unit)) {
            target = bunker.unit;
            target_kind = "bunker";
        }
        if (target && fire && !events.count("goon_attack_order")) {
            right(protoss, lead, target->sprite->position, target);
            event("goon_attack_order", p);
            event("goon_attacks_" + target_kind, p);
        }
        if (crosses({{3620, 3124}, {3684, 3060}}, last, p))
            event("goon_at_ramp", p);
        if (lead->ground_weapon_cooldown > 0)
            event("goon_shot", p);
        last = p;
    }
    Duel(Session &g, bool first, int threshold, bool engage, int cap, bool west_factory)
        : game(g), cc_first(first), fire(engage), bunker_after(threshold), worker_cap(cap) {
        for (auto p : {terran, protoss})
            home[p] =
                of(p, p == terran ? Type::Terran_Command_Center : Type::Protoss_Nexus).at(0)->sprite->position;
        if (home[terran] != xy{3808, 3792} || home[protoss] != xy{288, 240})
            throw std::runtime_error("wrong matchup starts");
        if (west_factory) factory.center.x -= 32;
        sight_audit::terran = terran;
    }
    void tick() {
        opponent.tick(*this);
        mine(protoss);
        direct_attack();
        terran_tick();
    }
};
} // namespace tank_expand
