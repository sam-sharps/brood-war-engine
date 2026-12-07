#pragma once

// Shared legal orders, mining, building placement and entrance geometry for rush scenarios.
#include "bwgame.h"
#include "openbw_control_session.h"
#include <set>

#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>
#include <tuple>

namespace fable::opening {
using namespace bwgame;
using Type = UnitTypes;
using Unit = const unit_t *;
using Packet = std::vector<uint8_t>;
using Session = fable::control_session;
namespace fs = std::filesystem;

inline std::vector<uint8_t> bytes(const fs::path &path) {
    std::ifstream input(path, std::ios::binary);
    if (!input)
        throw std::runtime_error("cannot read " + path.string());
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

inline int dist2(xy a, xy b) {
    auto delta = a - b;
    return delta.x * delta.x + delta.y * delta.y;
}

struct Gate {
    xy a, b;
};

inline int64_t orient(xy a, xy b, xy p) { return int64_t(b.x - a.x) * (p.y - a.y) - int64_t(b.y - a.y) * (p.x - a.x); }

inline bool crosses(const Gate &g, xy before, xy after) {
    if (orient(g.a, g.b, before) > 0 || orient(g.a, g.b, after) <= 0)
        return false;
    auto left = orient(before, after, g.a), right = orient(before, after, g.b);
    return (left <= 0 && right >= 0) || (right <= 0 && left >= 0);
}

inline std::vector<Gate> read_gates(const fs::path &path) {
    std::ifstream stream(path);
    std::vector<Gate> gates;
    while (stream >> std::ws && !stream.eof()) {
        Gate g;
        if (!(stream >> g.a.x >> g.a.y >> g.b.x >> g.b.y) || g.a == g.b)
            throw std::runtime_error("invalid gate in " + path.string());
        gates.push_back(g);
    }
    if (gates.empty())
        throw std::runtime_error("no ramp gate in " + path.string());
    return gates;
}

inline void word(Packet &packet, int value) {
    packet.push_back(uint8_t(value));
    packet.push_back(uint8_t(value >> 8));
}

struct Structure {
    Type type;
    int owner;
    int order = -1, order_supply = -1, start = -1, complete = -1;
    uint32_t builder = 0;
    xy position{};
};

struct Opening {
    Session &game;
    int zerg, terran;
    const std::vector<Gate> &gates;
    std::ostream &trace;
    xy zerg_start, terran_start, move_target;
    Structure pool, depot, racks;
    std::map<uint32_t, uint32_t> mining;
    std::map<uint32_t, xy> previous;
    int eggs = 0, first_ling = -1, marine_order = -1, marine_complete = -1;
    uint32_t first_marine_id = 0, leading_ling_id = 0;
    xy before{}, arrival{};

    int frame() const { return game.state().current_frame; }
    auto fn() const { return game.game().funcs(); }
    uint32_t id(Unit u) const { return fn().get_unit_tag32(u); }
    int wire_id(Unit u) const { return fn().get_unit_id(u).raw_value; }
    bool done(Unit u) const { return fn().u_completed(u); }
    int supply(int owner) const { return game.state().supply_used[owner][owner == zerg ? 0 : 1].integer_part(); }
    int minerals(int owner) const { return game.state().current_minerals[owner]; }

    std::vector<Unit> units(int owner, Type type) const {
        std::vector<Unit> result;
        for (const auto &u : game.state().player_units[owner])
            if (u.unit_type->id == type && u.sprite && u.hp.raw_value > 0 && u.order_type->id != Orders::Die)
                result.push_back(&u);
        std::sort(result.begin(), result.end(), [&](Unit a, Unit b) { return id(a) < id(b); });
        return result;
    }

    Opening(Session &g, int z, int t, const std::vector<Gate> &gates, std::ostream &out)
        : game(g), zerg(z), terran(t), gates(gates), trace(out), pool{Type::Zerg_Spawning_Pool, z},
          depot{Type::Terran_Supply_Depot, t}, racks{Type::Terran_Barracks, t} {
        zerg_start = units(zerg, Type::Zerg_Hatchery).at(0)->sprite->position;
        terran_start = units(terran, Type::Terran_Command_Center).at(0)->sprite->position;
        // Aim two build tiles uphill from the center of the ramp foot. The first
        // segment locates the target. Side segments close wide or stepped ramp
        // mouths against the cliff and count for the same arrival measurement.
        const auto &front = gates.front();
        const xy midpoint = (front.a + front.b) / 2;
        const xy inward{front.a.y - front.b.y, front.b.x - front.a.x};
        const int span = std::max(std::abs(inward.x), std::abs(inward.y));
        move_target = midpoint + inward * 64 / span;
        if (!fn().is_walkable(move_target))
            throw std::runtime_error("ground just inside ramp is unwalkable");
        trace << "frame\tslot\taction\tpacket_hex\n";
    }

    void command(int owner, const char *name, const Packet &packet) {
        if (!game.submit(owner, packet))
            throw std::runtime_error(std::string(name) + " rejected at frame " + std::to_string(frame()));
        trace << frame() << '\t' << owner << '\t' << name << '\t';
        for (auto byte : packet)
            trace << std::setfill('0') << std::hex << std::setw(2) << int(byte);
        trace << std::dec << '\n';
    }

    void select(Unit u) {
        Packet p{9, 1};
        word(p, wire_id(u));
        command(u->owner, "select", p);
    }

    void move(Unit u, xy position, Unit target = nullptr) {
        select(u);
        Packet p{20};
        word(p, position.x);
        word(p, position.y);
        word(p, target ? wire_id(target) : 0);
        word(p, int(Type::None));
        p.push_back(0);
        command(u->owner, target ? "gather" : "move", p);
    }

    std::vector<const Structure*> additional_buildings;
    std::set<uint32_t> assigned_workers;

    bool reserved(Unit worker) const {
        const uint32_t tag = id(worker);
        for (auto *b : {&depot, &racks, &pool})
            if (b->builder == tag && b->complete < 0)
                return true;
        for (auto b : additional_buildings)
            if (b->builder == tag && b->complete < 0)
                return true;
        return assigned_workers.count(tag) != 0;
    }

    void mine(int owner, Type type, xy home, bool allow_no_patches = false) {
        for (auto worker : units(owner, type)) {
            if (!done(worker) || reserved(worker))
                continue;
            if (mining.count(id(worker)) && worker->order_type->id != Orders::PlayerGuard)
                continue;
            Unit best = nullptr;
            std::tuple<int, int, uint32_t> best_rank{};
            for (const auto &m : game.state().player_units[11]) {
                if (!m.sprite || !fn().unit_is_mineral_field(&m) || dist2(home, m.sprite->position) > 320 * 320 ||
                    !(m.sprite->visibility_flags & (1 << owner)))
                    continue;
                const auto tag = id(&m);
                int load = 0;
                for (const auto &entry : mining)
                    if (entry.second == tag)
                        ++load;
                auto rank = std::make_tuple(load, dist2(worker->sprite->position, m.sprite->position), tag);
                if (!best || rank < best_rank) {
                    best = &m;
                    best_rank = rank;
                }
            }
            if (!best && allow_no_patches) continue;
            if (!best)
                throw std::runtime_error("no home mineral field for slot " + std::to_string(owner) + " at frame " + std::to_string(frame()));
            mining[id(worker)] = id(best);
            move(worker, best->sprite->position, best);
        }
    }

    void observe(Structure &b) {
        if (b.order < 0 || b.complete >= 0)
            return;
        for (auto u : units(b.owner, b.type)) {
            if (u->sprite->position != b.position)
                continue;
            if (b.start < 0)
                b.start = frame();
            if (done(u))
                b.complete = frame();
            return;
        }
        if (b.start < 0 && frame() - b.order > 225)
            throw std::runtime_error("building did not start: type " + std::to_string(int(b.type)) + ", frame " +
                                     std::to_string(b.order));
    }

    struct BuildingSite {
        Unit builder;
        xy tile;
    };

    BuildingSite choose_build_site(const Structure &b, const xy *site = nullptr, bool empty_cargo = false,
                                   int main_offset = 0, Unit assigned_builder = nullptr) const {
        const auto *type = fn().get_unit_type(b.type);
        const bool is_zerg = b.owner == zerg;
        xy home = is_zerg ? zerg_start : terran_start;
        auto workers = assigned_builder ? std::vector<Unit>{assigned_builder} :
            units(b.owner, is_zerg ? Type::Zerg_Drone : Type::Terran_SCV);
        Unit builder = nullptr;
        xy tile{};
        // Choose a legal site near the main without building in the mineral line.
        // The ranking and tile/tag tie breaks do not depend on the opponent's spawn.
        std::tuple<int, int, int, int, uint32_t> best{};
        xy mineral_center{};
        int patches = 0;
        for (const auto &m : game.state().player_units[11])
            if (m.sprite && fn().unit_is_mineral_field(&m) && dist2(home, m.sprite->position) < 300 * 300) {
                mineral_center += m.sprite->position;
                ++patches;
            }
        if (!patches)
            throw std::runtime_error("starting depot has no mineral line");
        mineral_center = mineral_center / patches;
        const xy away = home - mineral_center;
        const int scale = std::max({std::abs(away.x), std::abs(away.y), 1});
        xy desired = home + (away * (main_offset ? main_offset : is_zerg ? 96 : 128)) / scale;
        if (site) {
            home = *site;
            desired = *site;
        }
        for (int y = home.y / 32 - 8; y <= home.y / 32 + 8; ++y) {
            for (int x = home.x / 32 - 8; x <= home.x / 32 + 8; ++x) {
                xy pos = xy{x, y} * 32 + type->placement_size / 2;
                if (x < 0 || y < 0 || pos.x >= int(game.state().game->map_width) ||
                    pos.y >= int(game.state().game->map_height))
                    continue;
                for (auto w : workers) {
                    if (!done(w) || (!assigned_builder && reserved(w)) || (empty_cargo && w->worker.resources_carried) ||
                        !fn().can_place_building(w, b.owner, type, pos, true, true))
                        continue;
                    const auto rank =
                        std::make_tuple(dist2(pos, desired), dist2(pos, w->sprite->position), y, x, id(w));
                    if (!builder || rank < best) {
                        best = rank;
                        tile = {x, y};
                        builder = w;
                    }
                }
            }
        }
        return {builder, tile};
    }

    void submit_build(Structure &b, Unit builder, xy tile) {
        const bool is_zerg = b.owner == zerg;
        const auto *type = fn().get_unit_type(b.type);
        select(builder);
        Packet p{12, uint8_t(is_zerg ? Orders::DroneStartBuild : Orders::PlaceBuilding)};
        word(p, tile.x);
        word(p, tile.y);
        word(p, int(b.type));
        b.order_supply = supply(b.owner);
        command(b.owner, is_zerg ? "pool" : (b.type == Type::Terran_Barracks ? "barracks" : b.type == Type::Terran_Command_Center ? "expand" : "depot"), p);
        b.order = frame();
        b.builder = id(builder);
        b.position = tile * 32 + type->placement_size / 2;
        mining.erase(id(builder));
    }

    void build(Structure &b, const xy *site = nullptr) {
        if (b.order >= 0 || minerals(b.owner) < fn().get_unit_type(b.type)->mineral_cost)
            return;
        auto [builder, tile] = choose_build_site(b, site);
        if (builder)
            submit_build(b, builder, tile);
    }

    bool train(Unit producer, Type type, bool morph = false) {
        auto ut = fn().get_unit_type(type);
        if (!done(producer) || !producer->build_queue.empty() || !fn().unit_can_build(producer, ut) ||
            !fn().player_has_supply_and_resources_for(producer->owner, ut, true))
            return false;
        select(producer);
        Packet p{uint8_t(morph ? 35 : 31)};
        word(p, int(type));
        command(producer->owner,
                morph ? (type == Type::Zerg_Drone ? "morph-drone" : type == Type::Zerg_Overlord ? "morph-overlord" : "morph-zerglings") : (type == Type::Terran_SCV ? "train-scv" : "train-marine"), p);
        return true;
    }

};
} // namespace fable::opening
