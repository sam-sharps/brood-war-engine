// Per-player observer readings at the current completed frame.
#pragma once

namespace observer_stats {
using namespace bwgame;

inline UnitTypes count_type(UnitTypes id) {
	return id == UnitTypes::Terran_Siege_Tank_Siege_Mode ? UnitTypes::Terran_Siege_Tank_Tank_Mode : id;
}

inline std::string count_name(UnitTypes id, const std::array<std::string, 256>& names) {
	return count_type(id) == UnitTypes::Terran_Siege_Tank_Tank_Mode ? "Siege Tank" : names.at(size_t(id));
}

enum class assignment { minerals, gas, other };

inline assignment worker_assignment(const unit_t& worker, const frame_renderer& renderer) {
	auto order = worker.order_type->id;
	if ((order == Orders::ResetHarvestCollision || order == Orders::GatheringInterrupted ||
	     order == Orders::GatherWaitInterrupted) && !worker.order_queue.empty())
		order = worker.order_queue.front().order_type->id;
	switch (order) {
	case Orders::MoveToMinerals:
	case Orders::WaitForMinerals:
	case Orders::MiningMinerals:
	case Orders::ReturnMinerals:
		return assignment::minerals;
	case Orders::Harvest1:
	case Orders::MoveToGas:
	case Orders::WaitForGas:
	case Orders::HarvestGas:
	case Orders::ReturnGas:
		return assignment::gas;
	case Orders::Harvest2:
		if (worker.order_target.unit && renderer.unit_is_mineral_field(worker.order_target.unit)) return assignment::minerals;
		if (worker.order_target.unit && renderer.unit_is_refinery(worker.order_target.unit)) return assignment::gas;
		return assignment::other;
	default:
		return assignment::other;
	}
}

inline bool counted_unit(const unit_t& u, const bwgame::state_functions& renderer) {
	if (!u.sprite || !u.unit_type || !u.order_type || u.hp.raw_value <= 0 || u.order_type->id == Orders::Die ||
	    renderer.ut_turret(&u) || renderer.u_hallucination(&u) || renderer.unit_is_map_revealer(&u)) return false;
	return u.unit_type->id != UnitTypes::Spell_Dark_Swarm && u.unit_type->id != UnitTypes::Spell_Disruption_Web;
}

struct factory_counts { int producing = 0, idle = 0, under_construction = 0; };
struct spell_counts { int casters = 0, ready = 0, casts = 0; };

inline void write(std::ostream& out, const frame_renderer& renderer, const state& st, int slot,
                  const std::array<std::string, 256>& unit_names, const std::array<std::string, 256>& tech_names,
                  const std::array<std::string, 256>& upgrade_names) {
	std::array<int, 3> workers{};
	std::array<int, (size_t)UnitTypes::None> completed{};
	std::array<factory_counts, (size_t)UnitTypes::None> factories{};
	std::array<spell_counts, (size_t)TechTypes::None> spells{};
	std::map<const unit_t*, int> larvae_by_parent;
	int army_count = 0, army_supply_half = 0;
	const auto& units = st.player_units[slot];
	for (const auto& u : units) {
		if (u.unit_type->id == UnitTypes::Zerg_Larva && renderer.u_completed(&u) &&
		    counted_unit(u, renderer) && !renderer.us_hidden(&u)) ++larvae_by_parent[u.connected_unit];
	}
	for (const auto& u : units) {
		if (!counted_unit(u, renderer)) continue;
		const auto id = u.unit_type->id;
		const bool is_complete = renderer.u_completed(&u);
		if (renderer.unit_is_factory(&u) || id == UnitTypes::Terran_Nuclear_Silo) {
			// Hatchery-family morphs retain the source unit type until they finish.
			const bool morph = !u.build_queue.empty() && (u.order_type->id == Orders::ZergBuildingMorph ||
			                                               renderer.unit_is_morphing_building(&u));
			const auto type = morph ? u.build_queue.front()->id : id;
			auto& f = factories.at((size_t)type);
			if (!is_complete || morph) ++f.under_construction;
			else if (renderer.unit_is_constructing(&u) || renderer.unit_is_researching(&u) ||
			         renderer.unit_is_upgrading(&u) || (renderer.unit_is_hatchery(&u) && larvae_by_parent[&u] < 3))
				++f.producing;
			else ++f.idle;
		}
		if (!is_complete) continue;
		++completed.at(size_t(count_type(id)));
		if (renderer.ut_worker(&u)) {
			++workers.at((size_t)worker_assignment(u, renderer));
		} else if (!renderer.ut_building(&u) && id != UnitTypes::Terran_Nuclear_Missile &&
		           (u.unit_type->supply_required.raw_value > 0 || id == UnitTypes::Zerg_Broodling)) {
			++army_count;
			army_supply_half += u.unit_type->supply_required.raw_value;
		}
		if (!renderer.ut_has_energy(&u) || renderer.u_loaded(&u)) continue;
		for (const auto& tech : st.game->tech_types.vec) {
			// Energy charges are computed per caster. Two casters with half a charge cannot cast once.
			// Medic healing consumes fractional energy per HP rather than discrete casts.
			if (tech.energy_cost <= 0 || tech.id == TechTypes::Healing || !renderer.unit_can_use_tech(&u, &tech, slot))
				continue;
			if ((tech.id == TechTypes::Cloaking_Field || tech.id == TechTypes::Personnel_Cloaking) &&
			    renderer.u_requires_detector(&u)) continue;
			auto& counts = spells.at((size_t)tech.id);
			++counts.casters;
			int charges = u.energy.integer_part() / tech.energy_cost;
			if (charges > 0) ++counts.ready;
			counts.casts += charges;
		}
	}
	out << ",\"currentStats\":{\"workers\":{\"minerals\":" << workers[(size_t)assignment::minerals]
	    << ",\"gas\":" << workers[(size_t)assignment::gas] << ",\"other\":" << workers[(size_t)assignment::other]
	    << "},\"army\":{\"count\":" << army_count << ",\"supplyHalf\":" << army_supply_half
	    << "},\"larvae\":" << completed[(size_t)UnitTypes::Zerg_Larva];
	bool first;
	auto entry = [&](size_t id, const std::string& name, const char* key) {
		if (!first) out << ',';
		first = false;
		out << "{\"" << key << "\":" << id << ",\"name\":\"" << json_escape(name) << '"';
	};
	out << ",\"unitCounts\":[";
	first = true;
	for (size_t id = 0; id < completed.size(); ++id) {
		if (!completed[id]) continue;
		entry(id, count_name(UnitTypes(id), unit_names), "type");
		out << ",\"count\":" << completed[id] << ",\"isBuilding\":"
		    << (renderer.ut_building(renderer.get_unit_type((UnitTypes)id)) ? "true" : "false") << '}';
	}
	out << "],\"productionBuildings\":[";
	first = true;
	for (size_t id = 0; id < factories.size(); ++id) {
		const auto& f = factories[id];
		if (!(f.producing || f.idle || f.under_construction)) continue;
		entry(id, unit_names.at(id), "type");
		out << ",\"producing\":" << f.producing << ",\"idle\":" << f.idle
		    << ",\"underConstruction\":" << f.under_construction << '}';
	}
	out << "],\"upgrades\":[";
	first = true;
	for (const auto& upgrade : st.game->upgrade_types.vec) {
		const int level = st.upgrade_levels[slot][upgrade.id];
		if (!level) continue;
		entry((size_t)upgrade.id, upgrade_names.at((size_t)upgrade.id), "id");
		out << ",\"level\":" << level << '}';
	}
	out << "],\"technologies\":[";
	first = true;
	for (const auto& tech : st.game->tech_types.vec) {
		// Free innate abilities are available to matching casters without player research.
		if (!st.tech_researched[slot][tech.id] || !tech.research_time) continue;
		entry((size_t)tech.id, tech_names.at((size_t)tech.id), "id");
		out << '}';
	}
	out << "],\"spells\":[";
	first = true;
	for (const auto& tech : st.game->tech_types.vec) {
		const auto& s = spells.at((size_t)tech.id);
		if (!s.casters) continue;
		entry((size_t)tech.id, tech_names.at((size_t)tech.id), "id");
		out << ",\"casters\":" << s.casters << ",\"ready\":" << s.ready << ",\"casts\":" << s.casts
		    << ",\"energyCost\":" << tech.energy_cost << '}';
	}
	out << "]}";
}
}
