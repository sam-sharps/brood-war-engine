// One forward pass over the replay, independent of the viewer's camera and seek checkpoints.
struct browser_timeline : bwgame::action_functions {
	using Type = bwgame::UnitTypes;
	using Unit = bwgame::unit_t;
	using UnitType = bwgame::unit_type_t;
	using Peak = std::array<int, 2>;  // frame, new maximum
	using Loss = std::array<int, 4>;  // frame, cumulative count and cumulative mineral/gas value in halves
	struct History {
		std::vector<Peak> peaks;
		std::vector<Loss> losses;
	};
	static constexpr size_t types = size_t(Type::None);
	struct Player {
		std::vector<Peak> supply;
		std::array<History, types> units;
	};
	std::map<int, Player> histories;
	// A passenger or fighter may receive multiple death orders during destruction.
	// Keep the first cause until its unit slot is actually recycled.
	std::map<const Unit*, bool> dying;
	std::set<const Unit*> orphaned_interceptors;
	const std::vector<PlayerSpec>& players;

	browser_timeline(bwgame::state& state, bwgame::action_state& actions, const std::vector<PlayerSpec>& specs)
		: action_functions(state, actions), players(specs) {
		for (const auto& p : players) histories.try_emplace(p.slot);
	}

	// Full production replacement value, including consumed prerequisite units.
	// DAT prices Zergling and Scourge by the egg. Half-resource integers preserve
	// the exact per-unit value of a single Scourge without rounding.
	std::array<int, 2> replacement(Type id) const {
		const UnitType* type = get_unit_type(observer_stats::count_type(id));
		int factor = ut_two_units_in_one_egg(type) ? 1 : 2;
		std::array<int, 2> cost{type->mineral_cost * factor, type->gas_cost * factor};
		Type parent = Type::None;
		switch (id) {
		case Type::Protoss_Archon: case Type::Protoss_Dark_Archon: {
			auto templar = replacement(id == Type::Protoss_Archon ? Type::Protoss_High_Templar : Type::Protoss_Dark_Templar);
			return {2 * templar[0], 2 * templar[1]};
		}
		case Type::Zerg_Guardian: case Type::Zerg_Devourer: parent = Type::Zerg_Mutalisk; break;
		case Type::Zerg_Lurker: parent = Type::Zerg_Hydralisk; break;
		case Type::Zerg_Hive: parent = Type::Zerg_Lair; break;
		case Type::Zerg_Lair: parent = Type::Zerg_Hatchery; break;
		case Type::Zerg_Greater_Spire: parent = Type::Zerg_Spire; break;
		case Type::Zerg_Sunken_Colony: case Type::Zerg_Spore_Colony: parent = Type::Zerg_Creep_Colony; break;
		case Type::Zerg_Infested_Command_Center: case Type::Zerg_Broodling:
		case Type::Terran_Vulture_Spider_Mine: case Type::Zerg_Larva:
			return {0, 0};
		default:
			if (ut_building(type) && unit_race(type) == bwgame::race_t::zerg) parent = Type::Zerg_Drone;
		}
		if (parent != Type::None) {
			auto part = replacement(parent);
			cost[0] += part[0];
			cost[1] += part[1];
		}
		return cost;
	}

	bool attacking_unit(const UnitType* type) const {
		if (ut_worker(type) || ut_building(type) || ut_turret(type)) return false;
		switch (type->id) {
		case Type::Terran_Vulture_Spider_Mine: case Type::Terran_Nuclear_Missile:
		case Type::Protoss_Interceptor: case Type::Protoss_Scarab: return false;
		case Type::Protoss_Reaver: case Type::Protoss_Carrier: return true;
		default: break;
		}
		const UnitType* turret = type->turret_unit_type;
		return type->ground_weapon || type->air_weapon || (turret && (turret->ground_weapon || turret->air_weapon));
	}

	static void record_peak(std::vector<Peak>& peaks, int frame, int count) {
		if (count > (peaks.empty() ? 0 : peaks.back()[1])) peaks.push_back({frame, count});
	}

	void sample() {
		for (const auto& p : players) {
			auto& history = histories.at(p.slot);
			record_peak(history.supply, st.current_frame, int(st.supply_used[p.slot][p.race].raw_value) / 2);
			std::array<int, types> counts{};
			// The owner list includes passengers and garrisons. The engine's aggregate
			// counts can retain a unit during its death order, after its HP has hit zero.
			for (const auto& u : st.player_units[p.slot]) {
				if (!u_completed(&u) || !observer_stats::counted_unit(u, *this)) continue;
				++counts[size_t(observer_stats::count_type(u.unit_type->id))];
			}
			for (size_t type = 0; type < types; ++type)
				record_peak(history.units[type].peaks, st.current_frame, counts[type]);
		}
	}

	void on_unit_recycle(Unit* u) override {
		dying.erase(u);
		orphaned_interceptors.erase(u);
		action_functions::on_unit_recycle(u);
	}

	void on_kill_unit(Unit* u, const char* cause, const char* file, int line, Unit* source) override {
		action_functions::on_kill_unit(u, cause, file, line, source);
		auto owner = histories.find(u->owner);
		if (owner == histories.end() || ut_turret(u) || u_hallucination(u)) return;
		auto first_death = dying.try_emplace(u, false);
		if (!first_death.second) return;
		std::string_view reason(cause);
		auto id = observer_stats::count_type(u->unit_type->id);
		bool suicide_attack = (id == Type::Zerg_Scourge || id == Type::Zerg_Infested_Terran) &&
			(reason == "bullet_self_destruct" || reason == "order_suicide_target" || reason == "order_suicide_location");
		bool orphan_interceptor = orphaned_interceptors.count(u) &&
			(reason == "remove_timer" || reason == "interceptor_missing_parent");
		bool parent_destroyed = reason == "destroyed_transport_cargo" || reason == "destroyed_nydus_link" ||
			reason == "destroyed_silo_missile" || reason == "destroyed_fighter_parent";
		auto parent = dying.find(source);
		bool collateral = parent_destroyed && parent != dying.end() && parent->second;
		if (reason != "damage" && reason != "transport_cargo_parent_damage_death" && reason != "spawn_broodlings" &&
		    reason != "landing_collision" && !collateral && !suicide_attack && !orphan_interceptor) return;
		first_death.first->second = true;
		if (unit_is_carrier(u)) {
			for (const auto& fighter : u->carrier.outside_units) orphaned_interceptors.insert(&fighter);
		}

		auto cost = replacement(id);
		if (!u->build_queue.empty() && (unit_is_egg(u) || unit_is_morphing_building(u))) {
			const UnitType* target = u->build_queue.front();
			cost = replacement(target->id);
			if (unit_is_egg(u) && ut_two_units_in_one_egg(target)) {
				cost[0] *= 2;
				cost[1] *= 2;
			}
		}
		// The two ends of a Nydus Canal share one build price.
		if (reason == "destroyed_nydus_link") cost = {0, 0};
		auto& losses = owner->second.units[size_t(id)].losses;
		Loss total = losses.empty() ? Loss{} : losses.back();
		++total[1];
		total[2] += cost[0];
		total[3] += cost[1];
		if (!losses.empty() && total[0] == st.current_frame) losses.back() = total;
		else {
			total[0] = st.current_frame;
			losses.push_back(total);
		}
	}

	template<size_t N> static void write_series(std::ostream& out, const std::vector<std::array<int, N>>& series) {
		out << '[';
		for (size_t i = 0; i < series.size(); ++i) {
			if (i) out << ',';
			out << '[';
			for (size_t j = 0; j < N; ++j) { if (j) out << ','; out << series[i][j]; }
			out << ']';
		}
		out << ']';
	}

	std::string json(const std::array<std::string, 256>& names) const {
		std::ostringstream out;
		out << "{\"ok\":true,\"event\":\"timeline\",\"lastFrame\":" << st.current_frame << ",\"players\":[";
		for (size_t i = 0; i < players.size(); ++i) {
			const int slot = players[i].slot;
			const auto& p = histories.at(slot);
			if (i) out << ',';
			out << "{\"slot\":" << slot << ",\"supply\":";
			write_series(out, p.supply);
			out << ",\"units\":[";
			bool first = true;
			for (size_t k = 0; k < types; ++k) {
				const auto& h = p.units[k];
				if (h.peaks.empty() && h.losses.empty()) continue;
				const Type id = Type(k);
				const auto name = observer_stats::count_name(id, names);
				if (!first) out << ',';
				first = false;
				const auto cost = replacement(id);
				out << "{\"type\":" << k << ",\"name\":\"" << json_escape(name) << "\",\"canAttack\":" << (attacking_unit(get_unit_type(id)) ? "true" : "false")
				    << ",\"mineralCost\":" << cost[0] * 0.5 << ",\"gasCost\":" << cost[1] * 0.5 << ",\"peaks\":";
				write_series(out, h.peaks);
				out << ",\"losses\":";
				write_series(out, h.losses);
				out << '}';
			}
			out << "]}";
		}
		out << "]}";
		return out.str();
	}
};
