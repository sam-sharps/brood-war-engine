#include "openbw_observer_stats.h"

// Interactive observer output for openbw_render_frame. The RGBA surface and
// selectable units always refer to the same completed simulation frame.
struct browser_view {
	std::array<std::string, 256> unit_names, order_names, tech_names, upgrade_names;
	std::string overview_path;
	std::vector<uint8_t> terrain;
	int minimap_owner = -1, minimap_frame = -1;
	size_t sample_step = 1;

	size_t bitmap_extent(size_t world_extent) const {
		return 1 + (world_extent - 1) / sample_step;
	}

	explicit browser_view(const std::string& labels) {
		std::ifstream in(labels);
		auto read_names = [&](auto& names) {
			for (auto& name : names) {
				if (!std::getline(in, name)) throw std::runtime_error("incomplete browser labels");
			}
		};
		read_names(unit_names);
		read_names(order_names);
		if (in.peek() != std::char_traits<char>::eof()) {
			read_names(tech_names);
			read_names(upgrade_names);
		} else {
			// Retain direct renderer support for the original two-table label file.
			for (size_t i = 0; i < tech_names.size(); ++i) {
				tech_names[i] = "Technology " + std::to_string(i);
				upgrade_names[i] = "Upgrade " + std::to_string(i);
			}
		}
	}

	// A replay is deterministic. Keep only changes to harvested totals on the
	// first visit to a frame; camera changes and checkpoint restores reuse that history.
	struct deposit_total {
		int frame, minerals, gas;
	};
	std::array<std::vector<deposit_total>, 12> deposits;
	int last_income_frame = -1;
	void record_income(const bwgame::state& st, const std::vector<PlayerSpec>& players) {
		if (st.current_frame <= last_income_frame) return;
		for (const auto& player : players) {
			auto& history = deposits.at(player.slot);
			int minerals = st.total_minerals_gathered[player.slot];
			int gas = st.total_gas_gathered[player.slot];
			if (history.empty() || minerals != history.back().minerals || gas != history.back().gas)
				history.push_back({st.current_frame, minerals, gas});
		}
		last_income_frame = st.current_frame;
	}

	void write_income(std::ostream& out, const bwgame::state& st, int slot) const {
		constexpr int frame_ms = 42, minute_ms = 60000;
		const int window = std::min(st.current_frame, (minute_ms + frame_ms - 1) / frame_ms);
		const int elapsed_ms = std::min(minute_ms, window * frame_ms);
		const int begin = st.current_frame - window;
		const auto& history = deposits.at(slot);
		auto first_deposit = std::upper_bound(history.begin(), history.end(), begin,
			[](int frame, const deposit_total& sample) { return frame < sample.frame; });
		const auto& baseline = *std::prev(first_deposit); // includes starting resources at frame zero
		auto per_minute = [elapsed_ms](int current, int before) {
			return elapsed_ms ? ((int64_t(current) - before) * minute_ms + elapsed_ms / 2) / elapsed_ms : 0;
		};
		out << ",\"incomeWindowFrames\":" << window
		    << ",\"mineralsPerMinute\":" << per_minute(st.total_minerals_gathered[slot], baseline.minerals)
		    << ",\"gasPerMinute\":" << per_minute(st.total_gas_gathered[slot], baseline.gas);
	}

	void write_production(std::ostream& out, frame_renderer& renderer, const bwgame::state& st, int slot) const {
		using namespace bwgame;
		bool first = true;
		out << ",\"production\":[";
		for (const auto& u : st.player_units[slot]) {
			if (!u.sprite || u.order_type->id == Orders::Die || u.hp.raw_value <= 0) continue;
			auto emit = [&](const char* kind, const std::string& name, int remaining, int total,
			                const unit_type_t* product = nullptr, bool queued = false, int quantity = 1, const unit_t* builder = nullptr, int command_icon = -1) {
				if (!first) out << ',';
				first = false;
				out << "{\"kind\":\"" << kind << "\",\"name\":\"" << json_escape(name)
				    << "\",\"producerID\":" << renderer.get_unit_tag32(&u)
				    << ",\"producerName\":\"" << json_escape(unit_names.at(int(u.unit_type->id)))
				    << "\",\"queued\":" << (queued ? "true" : "false") << ",\"quantity\":" << quantity;
				if (product) {
					command_icon = int(product->id);
					out << ",\"isBuilding\":" << (renderer.ut_building(product) ? "true" : "false");
				}
				if (command_icon >= 0) out << ",\"icon\":" << command_icon;
				if (remaining >= 0) out << ",\"remainingFrames\":" << remaining;
				if (total > 0) out << ",\"totalFrames\":" << total;
				if (builder) out << ",\"builderID\":" << renderer.get_unit_tag32(builder);
				out << '}';
			};
			auto order = u.order_type->id;
			auto* head = u.build_queue.empty() ? nullptr : u.build_queue.front();
			bool morphing_structure = order == Orders::ZergBuildingMorph || renderer.unit_is_morphing_building(&u);
			if (head && (order == Orders::ZergUnitMorph || morphing_structure)) {
				// The source retains its ID through the egg or structure morph.
				int remaining = renderer.u_completed(&u) ? -1 : u.remaining_build_time;
				emit("morph", unit_names.at(int(head->id)), remaining, head->build_time, head, false,
				     renderer.ut_two_units_in_one_egg(head) ? 2 : 1);
				continue;
			}
			if (order == Orders::CompletingArchonSummon || order == Orders::ZergBirth) {
				// ZergBirth waits for the hatching animation signal. Changing the
				// unit type resets its nominal build timer, which this order never consumes.
				int remaining = order == Orders::ZergBirth ? 0 : u.remaining_build_time;
				emit("morph", unit_names.at(int(u.unit_type->id)), remaining, u.unit_type->build_time,
				     u.unit_type, false, renderer.ut_two_units_in_one_egg(&u) ? 2 : 1);
				continue;
			}
			if (renderer.ut_building(&u)) {
				if (!renderer.u_completed(&u)) {
					// Foundation and builder both lead to the same job in the inspector.
					const auto* builder = u.connected_unit;
					if (builder && builder->current_build_unit != &u && builder->order_target.unit != &u)
						builder = nullptr;
					emit("build", unit_names.at(int(u.unit_type->id)), u.remaining_build_time, u.unit_type->build_time,
					     u.unit_type, false, 1, builder);
					continue;
				}
				if (auto* tech = u.building.researching_type)
					emit("research", tech_names.at(int(tech->id)), u.building.upgrade_research_time, tech->research_time, nullptr, false, 1, nullptr, tech->icon);
				if (auto* upgrade = u.building.upgrading_type) {
					auto name = upgrade_names.at(int(upgrade->id));
					if (upgrade->max_level > 1) name += " " + std::to_string(u.building.upgrading_level);
					emit("upgrade", name, u.building.upgrade_research_time, renderer.upgrade_time_cost(slot, upgrade), nullptr, false, 1, nullptr, upgrade->icon);
				}
			}
			if (u.secondary_order_type->id != Orders::Train && u.secondary_order_type->id != Orders::TrainFighter) continue;
			for (size_t i = 0; i < u.build_queue.size(); ++i) {
				auto* type = u.build_queue[i];
				auto* child = i == 0 ? u.current_build_unit : nullptr;
				emit("train", observer_stats::count_name(type->id, unit_names), child ? child->remaining_build_time : -1,
				     type->build_time, type, child == nullptr);
			}
		}
		out << ']';
	}

	static void write_pixels(const std::string& path, const uint8_t* data, size_t bytes) {
		std::ofstream file(path, std::ios::binary);
		file.write(reinterpret_cast<const char*>(data), bytes);
		file.close();
		if (!file) throw std::runtime_error("failed to write browser surface: " + path);
	}

	void write_overview(frame_renderer& renderer, const bwgame::state& st, const std::string& surface) {
		const auto& map = *st.game;
		const size_t width = map.map_tile_width * 2, height = map.map_tile_height * 2;
		std::vector<uint8_t> pixels(width * height * 4);
		using quadrant_colors = std::array<std::array<uint8_t, 4>, 4>;
		std::map<size_t, quadrant_colors> sampled;
		for (size_t y = 0; y != map.map_tile_height; ++y) {
			for (size_t x = 0; x != map.map_tile_width; ++x) {
				size_t terrain = st.tiles_mega_tile_index[y * map.map_tile_width + x];
				auto pair = sampled.try_emplace(terrain);
				auto& colors = pair.first->second;
				if (pair.second) {
					std::array<uint8_t, 32 * 32> indices{};
					draw_tile(renderer.tileset_img, terrain, indices.data(), 32, 0, 0, 32, 32);
					for (int q = 0; q != 4; ++q) {
						unsigned rgb[3]{};
						for (int j = 0; j < 16; j += 2) {
							for (int i = 0; i < 16; i += 2) {
								auto index = indices[(j + q / 2 * 16) * 32 + i + q % 2 * 16];
								for (int ch = 0; ch < 3; ++ch) rgb[ch] += renderer.tileset_img.wpe[index * 4 + ch];
							}
						}
						colors[q] = {uint8_t(rgb[0] / 64), uint8_t(rgb[1] / 64), uint8_t(rgb[2] / 64), 255};
					}
				}
				for (int q = 0; q != 4; ++q) {
					size_t at = ((2 * y + q / 2) * width + 2 * x + q % 2) * 4;
					std::copy(colors[q].begin(), colors[q].end(), pixels.begin() + at);
				}
			}
		}
		overview_path = surface + ".overview";
		write_pixels(overview_path, pixels.data(), pixels.size());
		terrain = std::move(pixels);
	}

	std::string overview_for(frame_renderer& renderer, const bwgame::state& st) {
		const int owner = renderer.vision.owner;
		if (owner < 0) return overview_path;
		const std::string path = overview_path + ".fog";
		if (owner == minimap_owner && st.current_frame == minimap_frame) return path;
		auto masked = terrain;
		const size_t width = st.game->map_tile_width;
		for (size_t y = 0; y < st.game->map_tile_height; ++y) {
			for (size_t x = 0; x < width; ++x) {
				const auto& tile = st.tiles[y * width + x];
				if (renderer.tile_visible_for_owner(tile, owner)) continue;
				const bool explored = renderer.tile_explored_for_owner(tile, owner);
				for (size_t q = 0; q < 4; ++q) {
					size_t p = ((2 * y + q / 2) * (2 * width) + 2 * x + q % 2) * 4;
					for (size_t c = 0; c < 3; ++c) masked[p+c] = explored ? terrain[p+c] / 2 : 0;
				}
			}
		}
		write_pixels(path, masked.data(), masked.size());
		minimap_frame = st.current_frame;
		minimap_owner = owner;
		return path;
	}

	void reply(const std::string& surface, frame_renderer& renderer, const bwgame::state& st,
	           const std::vector<PlayerSpec>& players, const bwgame::action_state& actions) {
		const auto& map = *st.game;
		std::ostringstream out;
		out << "{\"ok\":true,\"event\":\"view\",\"frame\":" << st.current_frame
		    << ",\"x\":" << renderer.screen_pos.x << ",\"y\":" << renderer.screen_pos.y
		    << ",\"width\":" << renderer.screen_width << ",\"height\":" << renderer.screen_height
		    << ",\"pixelWidth\":" << bitmap_extent(renderer.screen_width) << ",\"pixelHeight\":" << bitmap_extent(renderer.screen_height)
		    << ",\"visionOwner\":" << renderer.vision.owner
		    << ",\"rgba\":\"" << json_escape(surface) << "\",\"overviewRGBA\":\"" << json_escape(overview_for(renderer, st))
		    << "\",\"overviewWidth\":" << map.map_tile_width * 2 << ",\"overviewHeight\":" << map.map_tile_height * 2
		    << ",\"units\":[";
		bool first = true;
		for (const auto& u : st.visible_units) {
			if (!u.sprite || !u.unit_type || (u.unit_type->flags & bwgame::unit_type_t::flag_turret)) continue;
			const int owner = renderer.vision.owner;
			if (owner >= 0 && (!renderer.sprite_visible_for_perspective(u.sprite) ||
			    (u.owner != owner && renderer.unit_is_undetected(&u, owner)))) continue;
			const auto bounds = renderer.unit_sprite_bounding_box(&u);
			const int id = int(u.unit_type->id);
			const int order = u.order_type ? int(u.order_type->id) : 0;
			// A unit may have nonzero shield data even when its DAT shield flag is off.
			const int shields = u.unit_type->has_shield ? (u.shield_points.raw_value + 255) / 256 : 0;
			const int max_shields = u.unit_type->has_shield ? u.unit_type->shield_points : 0;
			if (!first) out << ",";
			first = false;
			out << "{\"id\":" << renderer.get_unit_tag32(&u) << ",\"type\":" << id
			    << ",\"name\":\"" << json_escape(unit_names.at(id)) << "\",\"owner\":" << u.owner
			    << ",\"isBuilding\":" << ((u.unit_type->flags & bwgame::unit_type_t::flag_building) ? "true" : "false")
			    << ",\"isResource\":" << ((u.unit_type->flags & bwgame::unit_type_t::flag_resource) ? "true" : "false")
			    << ",\"x\":" << u.sprite->position.x << ",\"y\":" << u.sprite->position.y
			    << ",\"left\":" << bounds.from.x << ",\"top\":" << bounds.from.y
			    << ",\"right\":" << bounds.to.x << ",\"bottom\":" << bounds.to.y
			    << ",\"hp\":" << (u.hp.raw_value + 255) / 256 << ",\"maxHP\":" << (u.unit_type->hitpoints.raw_value + 255) / 256
			    << ",\"shields\":" << shields << ",\"maxShields\":" << max_shields
			    << ",\"completed\":" << (renderer.u_completed(&u) ? "true" : "false")
			    << ",\"remainingBuildFrames\":" << (renderer.u_completed(&u) ? 0 : u.remaining_build_time)
			    << ",\"order\":" << order << ",\"orderName\":\"" << json_escape(order_names.at(order)) << "\"";
			out << ",\"kills\":" << u.kill_count;
			if (renderer.ut_resource(&u)) out << ",\"resourcesRemaining\":" << u.building.resource.resource_count;
			if (u.owner < 8) {
				out << ",\"armor\":" << renderer.unit_armor(&u).integer_part();
				if (const auto* weapon = renderer.unit_or_subunit_ground_weapon(&u))
					out << ",\"groundDamage\":" << renderer.weapon_damage_amount(weapon, u.owner).integer_part();
				if (const auto* weapon = renderer.unit_or_subunit_air_weapon(&u))
					out << ",\"airDamage\":" << renderer.weapon_damage_amount(weapon, u.owner).integer_part();
			}
			if (renderer.ut_has_energy(&u) && !renderer.u_hallucination(&u)) {
				out << ",\"energy\":" << u.energy.integer_part()
				    << ",\"maxEnergy\":" << renderer.unit_max_energy(&u).integer_part();
			}
			if (renderer.unit_provides_space(&u)) {
				out << ",\"occupants\":[";
				bool first_occupant = true;
				for (const auto* occupant : renderer.loaded_units(&u)) {
					if (!first_occupant) out << ',';
					out << '"' << json_escape(unit_names.at(int(occupant->unit_type->id))) << '"';
					first_occupant = false;
				}
				out << ']';
			}
			out << '}';
		}
		out << "],\"recordedSelections\":{";
		for (size_t i = 0; i < players.size(); ++i) {
			if (i) out << ',';
			const int slot = players[i].slot;
			out << '"' << slot << "\":[";
			bool first_tag = true;
			for (const auto* unit : actions.selection[slot]) {
				if (!unit) continue;
				if (!first_tag) out << ',';
				out << renderer.get_unit_tag32(unit);
				first_tag = false;
			}
			out << ']';
		}
		out << "},\"players\":[";
		for (size_t i = 0; i < players.size(); ++i) {
			const auto& p = players[i];
			if (i) out << ",";
			out << "{\"slot\":" << p.slot << ",\"minerals\":" << st.current_minerals[p.slot]
			    << ",\"gas\":" << st.current_gas[p.slot] << ",\"supplyUsed\":" << (int(st.supply_used[p.slot][p.race].raw_value) + 1) / 2
			    << ",\"supplyCap\":" << std::min(200, (int(st.supply_available[p.slot][p.race].raw_value) + 1) / 2);
			write_income(out, st, p.slot);
			write_production(out, renderer, st, p.slot);
			observer_stats::write(out, renderer, st, p.slot, unit_names, tech_names, upgrade_names);
			out << '}';
		}
		out << "]}";
		std::cout << out.str() << std::endl;
	}
};
