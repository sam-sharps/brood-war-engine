#pragma once

// Shared by the native replay browser and the WebAssembly player.
struct VisionSpec {
	int owner = -1; // -1 = observer
	std::string owner_label = "observer";
	std::string fog_mode = "none";
};

struct TileVisionCounts {
	size_t tile_count = 0;
	size_t visible = 0;
	size_t explored = 0; // explored, but not currently visible
	size_t unexplored = 0;
};

// SD tileset render data. Mirrors bwgame::tileset_image_data (ui.h:26-35)
// except megatile->minitile refs are uint32 (SC:R vx4ex), because SC:R .vr4
// minitile counts exceed what classic uint16 vx4 entries can index.
struct sd_tileset_data {
	bwgame::a_vector<uint8_t> wpe;
	bwgame::a_vector<bwgame::vr4_entry> vr4;
	struct vx4ex_entry {
		std::array<uint32_t, 16> images;
	};
	bwgame::a_vector<vx4ex_entry> vx4ex;
	bwgame::pcx_image dark_pcx;
	std::array<bwgame::pcx_image, 7> light_pcx;
	bwgame::grp_t creep_grp;
	std::array<uint8_t, 256> cloak_fade_selector{};
	std::string tileset_name;
};

// Adapted from ui.h load_tileset_image_data (ui.h:184-273). Differences:
// - loads Tileset/<n>.vx4ex (uint32 entries) instead of Tileset/<n>.vx4
//   (absent from SC:R CASC; see asset_proof.json);
// - fail-closed bounds check: every vx4ex minitile index must be inside vr4;
// - skips resource_minimap_color (only used by selection circles/minimap,
//   neither drawn in M1).
template<typename load_data_file_F>
void load_sd_tileset_data(sd_tileset_data& img, size_t tileset_index, load_data_file_F&& load_data_file) {
	using namespace bwgame;
	std::array<const char*, 8> tileset_names = {
		"badlands", "platform", "install", "AshWorld", "Jungle", "Desert", "Ice", "Twilight"
	};
	const char* tileset_name = tileset_names.at(tileset_index);
	img.tileset_name = tileset_name;

	a_vector<uint8_t> vr4_data;
	a_vector<uint8_t> vx4ex_data;
	load_data_file(vr4_data, format("Tileset/%s.vr4", tileset_name));
	load_data_file(vx4ex_data, format("Tileset/%s.vx4ex", tileset_name));
	load_data_file(img.wpe, format("Tileset/%s.wpe", tileset_name));

	a_vector<uint8_t> grp_data;
	load_data_file(grp_data, format("Tileset/%s.grp", tileset_name));
	img.creep_grp = read_grp(data_loading::data_reader_le(grp_data.data(), grp_data.data() + grp_data.size()));

	// vr4 unpack identical to ui.h:205-220.
	data_loading::data_reader<true, false> vr4_r(vr4_data.data(), nullptr);
	img.vr4.resize(vr4_data.size() / 64);
	for (size_t i = 0; i != img.vr4.size(); ++i) {
		for (size_t i2 = 0; i2 != 8; ++i2) {
			auto r2 = vr4_r;
			auto v = vr4_r.get<uint64_t, true>();
			auto iv = r2.get<uint64_t, false>();
			size_t n = 8 / sizeof(vr4_entry::bitmap_t);
			for (size_t i3 = 0; i3 != n; ++i3) {
				img.vr4[i].bitmap[i2 * n + i3] = (vr4_entry::bitmap_t)v;
				img.vr4[i].inverted_bitmap[i2 * n + i3] = (vr4_entry::bitmap_t)iv;
				v >>= n == 1 ? 0 : 8 * sizeof(vr4_entry::bitmap_t);
				iv >>= n == 1 ? 0 : 8 * sizeof(vr4_entry::bitmap_t);
			}
		}
	}
	// vx4ex unpack: ui.h:221-227 pattern with uint32 entries (16 per megatile).
	if (vx4ex_data.size() % 64 != 0) {
		throw std::runtime_error("Tileset/" + std::string(tileset_name) + ".vx4ex size " + std::to_string(vx4ex_data.size()) + " is not a multiple of 64");
	}
	data_loading::data_reader<true, false> vx4_r(vx4ex_data.data(), vx4ex_data.data() + vx4ex_data.size());
	img.vx4ex.resize(vx4ex_data.size() / 64);
	for (size_t i = 0; i != img.vx4ex.size(); ++i) {
		for (size_t i2 = 0; i2 != 16; ++i2) {
			uint32_t v = vx4_r.get<uint32_t>();
			if ((size_t)(v >> 1) >= img.vr4.size()) {
				throw std::runtime_error("Tileset/" + std::string(tileset_name) + ".vx4ex megatile " + std::to_string(i)
					+ " minitile " + std::to_string(i2) + " refs vr4 index " + std::to_string(v >> 1)
					+ " (raw " + std::to_string(v) + ") out of range (vr4 count " + std::to_string(img.vr4.size()) + ") -- fail closed");
			}
			img.vx4ex[i].images[i2] = v;
		}
	}

	a_vector<uint8_t> tmp_data;
	auto load_pcx_file = [&](a_string filename) {
		load_data_file(tmp_data, std::move(filename));
		return load_pcx_data(tmp_data);
	};

	// dark.pcx + identity row fixup, ui.h:235-239.
	img.dark_pcx = load_pcx_file(format("Tileset/%s/dark.pcx", tileset_name));
	if (img.dark_pcx.width != 256 || img.dark_pcx.height != 32) throw std::runtime_error("invalid dark.pcx");
	for (size_t x = 0; x != 256; ++x) {
		img.dark_pcx.data[256 * 31 + x] = (uint8_t)x;
	}
	// light ramps, ui.h:241-244.
	std::array<const char*, 7> light_names = {"ofire", "gfire", "bfire", "bexpl", "trans50", "red", "green"};
	for (size_t i = 0; i != 7; ++i) {
		img.light_pcx[i] = load_pcx_file(format("Tileset/%s/%s.pcx", tileset_name, light_names[i]));
	}

	if (img.wpe.size() != 256 * 4) throw std::runtime_error(format("wpe size invalid (%d)", img.wpe.size()).c_str());

	// cloak fade selector, ui.h:265-271.
	for (size_t i = 0; i != 256; ++i) {
		int r = img.wpe[4 * i + 0];
		int g = img.wpe[4 * i + 1];
		int b = img.wpe[4 * i + 2];
		int strength = (r * 28 + g * 77 + b * 151 + 4096) / 8192;
		img.cloak_fade_selector[i] = strength;
	}
}

// Adapted from ui.h draw_tile (ui.h:275-321): identical pixel walk, but the
// megatile entry comes from sd_tileset_data::vx4ex (uint32; bit0 = use
// inverted/flipped minitile bitmap, value>>1 = vr4 index — same encoding as
// classic vx4 uint16 entries, widened).
template<bool bounds_check>
void draw_tile_t(sd_tileset_data& img, size_t megatile_index, uint8_t* dst, size_t pitch, size_t offset_x, size_t offset_y, size_t width, size_t height) {
	using bwgame::vr4_entry;
	auto* images = &img.vx4ex.at(megatile_index).images[0];
	size_t x = 0;
	size_t y = 0;
	for (size_t image_iy = 0; image_iy != 4; ++image_iy) {
		for (size_t image_ix = 0; image_ix != 4; ++image_ix) {
			auto image_index = *images;
			bool inverted = (image_index & 1) == 1;
			auto* bitmap = inverted ? &img.vr4.at(image_index / 2).inverted_bitmap[0] : &img.vr4.at(image_index / 2).bitmap[0];

			for (size_t iy = 0; iy != 8; ++iy) {
				for (size_t iv = 0; iv != 8 / sizeof(vr4_entry::bitmap_t); ++iv) {
					for (size_t b = 0; b != sizeof(vr4_entry::bitmap_t); ++b) {
						if (!bounds_check || (x >= offset_x && y >= offset_y && x < width && y < height)) {
							*dst = (uint8_t)(*bitmap >> (8 * b));
						}
						++dst;
						++x;
					}
					++bitmap;
				}
				x -= 8;
				++y;
				dst -= 8;
				dst += pitch;
			}
			x += 8;
			y -= 8;
			dst -= pitch * 8;
			dst += 8;
			++images;
		}
		x -= 32;
		y += 8;
		dst += pitch * 8;
		dst -= 32;
	}
}

void draw_tile(sd_tileset_data& img, size_t megatile_index, uint8_t* dst, size_t pitch, size_t offset_x, size_t offset_y, size_t width, size_t height) {
	if (offset_x == 0 && offset_y == 0 && width == 32 && height == 32) {
		draw_tile_t<false>(img, megatile_index, dst, pitch, offset_x, offset_y, width, height);
	} else {
		draw_tile_t<true>(img, megatile_index, dst, pitch, offset_x, offset_y, width, height);
	}
}

// SDL-free renderer over live engine state. Derives from ui_util_functions
// (ui.h:438-551, SDL-free) for get_image_map_position / sprite_depth_order;
// never instantiates ui_functions (the SDL-coupled orchestrator).
struct frame_renderer : bwgame::ui_util_functions {
	std::unique_ptr<ExperimentalSdGrey> sd_grey;
	bwgame::image_data img;       // filled by engine free fn load_image_data (ui.h:120-182)
	sd_tileset_data tileset_img;  // vx4ex-capable tileset data (see above)

	bwgame::xy screen_pos;
	size_t screen_width = 0;
	size_t screen_height = 0;
	// view == screen at scale 1 (ui_functions uses separate view_* for scaling).
	size_t view_width = 0;
	size_t view_height = 0;

	// Cosmetic creep tile variation. Upstream seeds this from the wall clock
	// (ui.h:713-723) which would break determinism; we use a fixed CLI seed
	// recorded in the sidecar. Same LCG and distribution as upstream.
	bwgame::a_vector<uint8_t> creep_random_tile_indices = bwgame::a_vector<uint8_t>(256 * 256);
	uint32_t creep_seed = 1;

	size_t drawn_sprite_count = 0;
	size_t drawn_image_count = 0;
	size_t considered_sprite_count = 0;
	size_t suppressed_sprite_count = 0;
	size_t retained_explored_resource_sprite_count = 0;
	size_t fog_explored_pixel_count = 0;
	size_t fog_unexplored_pixel_count = 0;
	VisionSpec vision;

	frame_renderer(bwgame::state& st, bwgame::action_state& action_st, bwgame::replay_state& replay_st)
		: ui_util_functions(st, action_st, replay_st) {}

	void init_creep_random(uint32_t seed) {
		creep_seed = seed;
		uint32_t rand_state = seed; // ui.h:715 uses clock.now(); fixed seed here
		auto rand = [&]() {
			rand_state = rand_state * 22695477 + 1;
			return (rand_state >> 16) & 0x7fff;
		};
		for (auto& v : creep_random_tile_indices) {
			if (rand() % 100 < 4) v = 6 + rand() % 7;
			else v = rand() % 6;
		}
	}

	bool tile_visible_for_owner(const bwgame::tile_t& tile, int owner) const {
		if (owner < 0) return true;
		return (tile.visible & (1u << owner)) == 0;
	}

	bool tile_explored_for_owner(const bwgame::tile_t& tile, int owner) const {
		if (owner < 0) return true;
		return (tile.explored & (1u << owner)) == 0;
	}

	TileVisionCounts compute_tile_vision_counts() const {
		TileVisionCounts counts;
		counts.tile_count = st.tiles.size();
		if (vision.owner < 0) {
			counts.visible = counts.tile_count;
			return counts;
		}
		for (const auto& tile : st.tiles) {
			if (tile_visible_for_owner(tile, vision.owner)) ++counts.visible;
			else if (tile_explored_for_owner(tile, vision.owner)) ++counts.explored;
			else ++counts.unexplored;
		}
		return counts;
	}

	bool resource_sprite_explored_for_owner(const bwgame::sprite_t* sprite) {
		using namespace bwgame;
		if (vision.owner < 0) return true;
		for (const unit_t* u : ptr(st.visible_units)) {
			if (u->sprite != sprite) continue;
			if (!u->unit_type || (u->unit_type->flags & unit_type_t::flag_resource) == 0) return false;

			int tile_from_x = (sprite->position.x - u->unit_type->placement_size.x / 2) / 32;
			int tile_from_y = (sprite->position.y - u->unit_type->placement_size.y / 2) / 32;
			int tile_to_x = tile_from_x + (u->unit_type->placement_size.x + 31) / 32;
			int tile_to_y = tile_from_y + (u->unit_type->placement_size.y + 31) / 32;
			if (tile_from_x < 0) tile_from_x = 0;
			if (tile_from_y < 0) tile_from_y = 0;
			if (tile_to_x > (int)game_st.map_tile_width) tile_to_x = (int)game_st.map_tile_width;
			if (tile_to_y > (int)game_st.map_tile_height) tile_to_y = (int)game_st.map_tile_height;

			for (int y = tile_from_y; y < tile_to_y; ++y) {
				for (int x = tile_from_x; x < tile_to_x; ++x) {
					const auto& tile = st.tiles[(size_t)y * game_st.map_tile_width + (size_t)x];
					if (tile_explored_for_owner(tile, vision.owner)) return true;
				}
			}
			return false;
		}
		return false;
	}

	bool sprite_visible_for_perspective(const bwgame::sprite_t* sprite) {
		if (vision.owner < 0) return true;
		if (sprite->visibility_flags & (1 << vision.owner)) return true;
		if (resource_sprite_explored_for_owner(sprite)) {
			++retained_explored_resource_sprite_count;
			return true;
		}
		return false;
	}

	struct FogSample { int terrain, sight; };
	std::vector<uint8_t> fog_light, sight_light;

	FogSample tile_light(int x, int y) const {
		x = std::clamp(x, 0, int(game_st.map_tile_width) - 1);
		y = std::clamp(y, 0, int(game_st.map_tile_height) - 1);
		const auto& tile = st.tiles[size_t(y) * game_st.map_tile_width + x];
		if (tile_visible_for_owner(tile, vision.owner)) return {31, 31};
		return {tile_explored_for_owner(tile, vision.owner) ? 18 : 0, 0};
	}

	// Each axis contributes five fractional bits. Keep both until the final
	// rounding so rendering and selection agree at the first visible pixel.
	static FogSample interpolate(FogSample a, FogSample b, int fraction) {
		return {a.terrain * (32 - fraction) + b.terrain * fraction,
				a.sight * (32 - fraction) + b.sight * fraction};
	}

	FogSample light_at(bwgame::xy point) const {
		if (vision.owner < 0 || vision.fog_mode != "classic-mask") return {31, 31};
		if (point.x < 0 || point.y < 0 || point.x >= int(game_st.map_width) || point.y >= int(game_st.map_height))
			return {0, 0};
		const int x = point.x + 16, y = point.y + 16;
		const int tx = x / 32 - 1, ty = y / 32 - 1;
		const auto left = interpolate(tile_light(tx, ty), tile_light(tx, ty + 1), y % 32);
		const auto right = interpolate(tile_light(tx + 1, ty), tile_light(tx + 1, ty + 1), y % 32);
		const auto result = interpolate(left, right, x % 32);
		return {(result.terrain + 512) / 1024, (result.sight + 512) / 1024};
	}

	int sight_level_at(bwgame::xy point) const { return light_at(point).sight; }
	int terrain_level_at(bwgame::xy point) const { return light_at(point).terrain; }

	void apply_classic_fog_mask(uint8_t* data, size_t data_pitch) {
		if (vision.owner < 0 || vision.fog_mode != "classic-mask") {
			fog_light.clear();
			sight_light.clear();
			return;
		}
		const auto tiles = screen_tile_bounds();
		for (size_t ty = tiles.from.y; ty < tiles.to.y; ++ty) {
			for (size_t tx = tiles.from.x; tx < tiles.to.x; ++tx) {
				const auto& tile = st.tiles[ty * game_st.map_tile_width + tx];
				if (tile_visible_for_owner(tile, vision.owner)) continue;
				const int x = int(tx) * 32 - screen_pos.x;
				const int y = int(ty) * 32 - screen_pos.y;
				const size_t count = (std::min(int(screen_width), x + 32) - std::max(0, x)) *
					(std::min(int(screen_height), y + 32) - std::max(0, y));
				if (tile_explored_for_owner(tile, vision.owner)) fog_explored_pixel_count += count;
				else fog_unexplored_pixel_count += count;
			}
		}

		const auto* palette_ramps = tileset_img.dark_pcx.data.data();
		fog_light.resize(data_pitch * screen_height);
		sight_light.resize(data_pitch * screen_height);
		// Interpolate between the centers of four sight tiles in world coordinates
		// so the contour stays in place while the camera scrolls or zooms.
		for (size_t y = 0; y < screen_height; ++y) {
			const int wy = screen_pos.y + int(y) + 16;
			const int ty = wy / 32 - 1;
			const int dy = wy % 32;
			auto column_light = [&](int tx) {
				return interpolate(tile_light(tx, ty), tile_light(tx, ty + 1), dy);
			};
			const int wx = screen_pos.x + 16;
			int tx = wx / 32 - 1;
			int dx = wx % 32;
			auto left = column_light(tx);
			auto* pixels = data + y * data_pitch;
			auto* light = fog_light.data() + y * data_pitch;
			auto* sight = sight_light.data() + y * data_pitch;
			size_t x = 0;
			while (x < screen_width) {
				const auto right = column_light(++tx);
				const size_t end = std::min(screen_width, x + 32 - dx);
				if (left.terrain == right.terrain && left.sight == right.sight) {
					const int level = (left.terrain + 16) / 32;
					std::fill(sight + x, sight + end, uint8_t((left.sight + 16) / 32));
					std::fill(light + x, light + end, uint8_t(level));
					if (level == 0) std::fill(pixels + x, pixels + end, uint8_t(0));
					else if (level != 31) {
						const auto* remap = palette_ramps + level * 256;
						for (size_t i = x; i < end; ++i) pixels[i] = remap[pixels[i]];
					}
					x = end;
				} else {
					for (; x < end; ++x, ++dx) {
						const auto sample = interpolate(left, right, dx);
						const int level = (sample.terrain + 512) / 1024;
						sight[x] = uint8_t((sample.sight + 512) / 1024);
						light[x] = uint8_t(level);
						pixels[x] = palette_ramps[level * 256 + pixels[x]];
					}
				}
				left = right;
				dx = 0;
			}
		}
	}

	// ui.h:759-770 verbatim (member lookups only).
	bwgame::rect_t<bwgame::xy_t<size_t>> screen_tile_bounds() {
		size_t from_tile_y = screen_pos.y / 32u;
		if (from_tile_y >= game_st.map_tile_height) from_tile_y = 0;
		size_t to_tile_y = (screen_pos.y + view_height + 31) / 32u;
		if (to_tile_y > game_st.map_tile_height) to_tile_y = game_st.map_tile_height;
		size_t from_tile_x = screen_pos.x / 32u;
		if (from_tile_x >= game_st.map_tile_width) from_tile_x = 0;
		size_t to_tile_x = (screen_pos.x + view_width + 31) / 32u;
		if (to_tile_x > game_st.map_tile_width) to_tile_x = game_st.map_tile_width;
		return {{from_tile_x, from_tile_y}, {to_tile_x, to_tile_y}};
	}

	// Shared tile selection for both the indexed and high-resolution renderers.
	std::pair<size_t, size_t> tile_art(size_t x, size_t y) const {
		const size_t width = game_st.map_tile_width, index = y * width + x;
		if (st.tiles[index].flags & bwgame::tile_t::flag_has_creep)
			return {game_st.cv5.at(1).mega_tile_index[creep_random_tile_indices[index]], 0};
		static constexpr int dx[] = {1, 0, -1, 1, -1, 1, 0, -1};
		static constexpr int dy[] = {1, 1, 1, 0, 0, -1, -1, -1};
		unsigned mask = 0;
		for (size_t i = 0; i < 8; ++i) {
			const size_t xx = x + dx[i], yy = y + dy[i];
			if (xx < width && yy < game_st.map_tile_height &&
				(st.tiles[yy * width + xx].flags & bwgame::tile_t::flag_has_creep))
				mask |= 1u << i;
		}
		return {st.tiles_mega_tile_index[index], img.creep_edge_frame_index[mask]};
	}

	// ui.h:773-865 verbatim except: sd draw_tile (vx4ex) and fixed-seed creep
	// variation array.
	void draw_tiles(uint8_t* data, size_t data_pitch) {
		auto screen_tile = screen_tile_bounds();

		for (size_t tile_y = screen_tile.from.y; tile_y != screen_tile.to.y; ++tile_y) {
			for (size_t tile_x = screen_tile.from.x; tile_x != screen_tile.to.x; ++tile_x) {

				int screen_x = tile_x * 32 - screen_pos.x;
				int screen_y = tile_y * 32 - screen_pos.y;

				size_t offset_x = 0;
				size_t offset_y = 0;
				if (screen_x < 0) {
					offset_x = -screen_x;
				}
				if (screen_y < 0) {
					offset_y = -screen_y;
				}

				uint8_t* dst = data + screen_y * data_pitch + screen_x;

				size_t width = 32;
				size_t height = 32;

				width = std::min(width, screen_width - screen_x);
				height = std::min(height, screen_height - screen_y);

				auto [index, creep_frame] = tile_art(tile_x, tile_y);
				draw_tile(tileset_img, index, dst, data_pitch, offset_x, offset_y, width, height);

				if (creep_frame) {

					auto& frame = tileset_img.creep_grp.frames.at(creep_frame - 1);

					screen_x += frame.offset.x;
					screen_y += frame.offset.y;

					size_t width = frame.size.x;
					size_t height = frame.size.y;

					if (screen_x < (int)screen_width && screen_y < (int)screen_height) {
						if (screen_x + (int)width > 0 && screen_y + (int)height > 0) {

							size_t offset_x = 0;
							size_t offset_y = 0;
							if (screen_x < 0) {
								offset_x = -screen_x;
							}
							if (screen_y < 0) {
								offset_y = -screen_y;
							}

							uint8_t* dst = data + screen_y * data_pitch + screen_x;

							width = std::min(width, screen_width - screen_x);
							height = std::min(height, screen_height - screen_y);

							bwgame::draw_frame(frame, false, dst, data_pitch, offset_x, offset_y, width, height);
						}
					}
				}

			}
		}
	}

	bwgame::a_vector<uint8_t> temporary_warp_texture_buffer;

	enum class SpriteFog { none, terrain, sight };

	SpriteFog sprite_fog(const bwgame::sprite_t* sprite) {
		if (vision.owner < 0 || vision.fog_mode != "classic-mask") return SpriteFog::none;
		if (sprite_is_doodad(sprite->sprite_type) || !(sprite->visibility_flags & (1 << vision.owner)) ||
				(sprite->owner == 11 && resource_sprite_explored_for_owner(sprite)))
			return SpriteFog::terrain;
		if (sprite->owner == vision.owner || (sprite->owner < 8 && st.alliances[vision.owner][sprite->owner]))
			return SpriteFog::none;
		return SpriteFog::sight;
	}

	// The game's 50% palette table can blend an enemy sprite into the actual
	// destination, including remembered terrain, at intermediate sight levels.
	uint8_t blend_at_sight_edge(uint8_t front, uint8_t back, int sight) const {
		if (sight == 31 || front == back) return front;
		const auto* trans50 = tileset_img.light_pcx[4].data.data();
		const int alpha = (sight + 1) / 2;
		uint8_t mixed = back;
		for (int bit = 1; bit <= 8; bit <<= 1) {
			const uint8_t endpoint = (alpha & bit) ? front : back;
			if (mixed == endpoint) continue;
			// The table stores rows for palette indices 1..255. Blending black
			// uses the nonblack endpoint's row and black as its column.
			mixed = endpoint ? trans50[(endpoint - 1) * 256 + mixed] : trans50[(mixed - 1) * 256];
		}
		return mixed;
	}

	// ui.h:869-976 with the is_new_image/HD branch removed (use_new_images is
	// always false here) and the unknown-modifier error extended with exact
	// repro context. Light/dark/cloak tables come from sd_tileset_data.
	void draw_image(const bwgame::image_t* image, uint8_t* data, size_t data_pitch, size_t color_index, SpriteFog fog) {
		using namespace bwgame;

		xy map_pos = get_image_map_position(image);

		int screen_x = map_pos.x - screen_pos.x;
		int screen_y = map_pos.y - screen_pos.y;

		if (screen_x >= (int)screen_width || screen_y >= (int)screen_height) return;

		auto& frame = image->grp->frames.at(image->frame_index);

		size_t width = frame.size.x;
		size_t height = frame.size.y;

		if (screen_x + (int)width <= 0 || screen_y + (int)height <= 0) return;

		size_t offset_x = 0;
		size_t offset_y = 0;
		if (screen_x < 0) {
			offset_x = -screen_x;
		}
		if (screen_y < 0) {
			offset_y = -screen_y;
		}

		uint8_t* dst = data + screen_y * data_pitch + screen_x;

		width = std::min(width, screen_width - screen_x);
		height = std::min(height, screen_height - screen_y);

		const bool flipped = i_flag(image, image_t::flag_horizontally_flipped);
		auto paint = [&](auto remap, const uint8_t* texture = nullptr) {
			auto render = [&](auto transform) {
				if (texture) draw_frame_textured(frame, texture, flipped, dst, data_pitch, offset_x, offset_y, width, height, transform);
				else draw_frame(frame, flipped, dst, data_pitch, offset_x, offset_y, width, height, transform);
			};
			if (fog == SpriteFog::none) {
				render(remap);
				return;
			}
			const auto& levels = fog == SpriteFog::terrain ? fog_light : sight_light;
			render([&](uint8_t source, uint8_t& dest) {
				const int light = levels[size_t(&dest - data)];
				if (light == 0) return dest;
				const uint8_t color = remap(source, dest);
				if (fog == SpriteFog::sight) return blend_at_sight_edge(color, dest, light);
				// Scenery shadows already composite against the shaded destination.
				if (image->modifier == 0 || image->modifier == 1)
					return tileset_img.dark_pcx.data[light * 256 + color];
				return color;
			});
		};

		auto draw_alpha = [&](size_t index, auto remap_f) {
			auto& data = tileset_img.light_pcx.at(index).data;
			uint8_t* ptr = data.data();
			size_t size = data.size() / 256;
			auto glow = [ptr, size, remap_f](uint8_t new_value, uint8_t old_value) {
				new_value = remap_f(new_value, old_value);
				--new_value;
				if (new_value >= size) return (uint8_t)0;
				return ptr[256u * new_value + old_value];
			};
			paint(glow);
		};

		const bool grey = sd_grey && color_index == 22;
		// Normal main body images share the full-cloak dispatch. Their GRP and SD
		// coverage are registered below before applying the spectator blend.
		const bool spectator_body_cloak = grey && vision.owner < 0 && image->modifier == 3 && image->modifier_data1 == 8 &&
			image == image->sprite->main_image && image->image_type->always_visible &&
			image->image_type->modifier == 0 && image->image_type->color_shift == 0;
		// Preserve GRP source indices under the RGB plane without assigning a substitute player color.
		static constexpr std::array<uint8_t, 8> source_team_indices = {{8, 9, 10, 11, 12, 13, 14, 15}};
		const auto* indexed_colors = grey ? source_team_indices.data() : img.player_unit_colors.at(color_index).data();
		if (image->modifier == 0 || image->modifier == 1) {
			const uint8_t* ptr = indexed_colors;
			auto player_color = [ptr](uint8_t new_value, uint8_t) {
				if (new_value >= 8 && new_value < 16) return ptr[new_value - 8];
				return new_value;
			};
			paint(player_color);
		} else if (image->modifier == 2 || image->modifier == 4) {
			const uint8_t* color_ptr = indexed_colors;
			draw_alpha(4, [color_ptr](uint8_t new_value, uint8_t) {
				if (new_value >= 8 && new_value < 16) return color_ptr[new_value - 8];
				return new_value;
			});
			uint8_t* selector = tileset_img.cloak_fade_selector.data();
			int value = image->modifier_data1;
			auto cloaking = [color_ptr, selector, value](uint8_t new_value, uint8_t old_value) {
				if (selector[new_value] <= value) return old_value;
				if (new_value >= 8 && new_value < 16) return color_ptr[new_value - 8];
				return new_value;
			};
			paint(cloaking);
		} else if (image->modifier == 3) {
			if (spectator_body_cloak) {
				// Preserve the destination RGB before the ordinary indexed cloak draw.
				// Both the opaque footprint and the independent team mask must register.
				const size_t id = size_t(image->image_type->id);
				const auto asset = sd_grey->frame(id, image->frame_index, frame, ExperimentalSdGrey::Mask::silhouette);
				sd_grey->frame(id, image->frame_index, frame, ExperimentalSdGrey::Mask::team);
				const bool flipped = i_flag(image, image_t::flag_horizontally_flipped);
				auto blend = [&](uint8_t source, uint8_t& indexed) {
					const size_t pos = size_t(&indexed - data);
					auto& pixel = sd_grey->pixels.at(pos);
					if (pixel & ExperimentalSdGrey::unresolved) return indexed;
					const size_t x = size_t(int(pos % data_pitch) - screen_x);
					const size_t y = size_t(int(pos / data_pitch) - screen_y);
					const auto* rgb = &tileset_img.wpe[4u * indexed];
					const uint32_t background = pixel ? pixel : (uint32_t(rgb[0]) << 16 | uint32_t(rgb[1]) << 8 | rgb[2]);
					pixel = sd_grey->blend_cloaked(asset, flipped ? frame.size.x - 1 - x : x, y,
						source >= 8 && source < 16, background);
					++sd_grey->cloaked_pixels;
					return indexed;
				};
				draw_frame(frame, flipped, dst, data_pitch, offset_x, offset_y, width, height, blend);
			}
			const uint8_t* color_ptr = indexed_colors;
			draw_alpha(4, [color_ptr](uint8_t new_value, uint8_t) {
				if (new_value >= 8 && new_value < 16) return color_ptr[new_value - 8];
				return new_value;
			});
		} else if (image->modifier == 8) {
			size_t data_size = data_pitch * screen_height;
			auto distortion = [data_size, dst, data](uint8_t new_value, uint8_t& old_value) {
				size_t offset = &old_value - dst;
				if (offset >= new_value && data_size - offset > new_value && data + data_size - &old_value > new_value) return *(&old_value + new_value);
				return old_value;
			};
			paint(distortion);
		} else if (image->modifier == 10) {
			uint8_t* ptr = &tileset_img.dark_pcx.data[256 * 18];
			auto shadow = [ptr](uint8_t, uint8_t old_value) {
				return ptr[old_value];
			};
			paint(shadow);
		} else if (image->modifier == 9) {
			draw_alpha(image->image_type->color_shift - 1, no_remap());
		} else if (image->modifier == 12) {
			if (temporary_warp_texture_buffer.size() < frame.size.x * frame.size.y) temporary_warp_texture_buffer.resize(frame.size.x * frame.size.y);
			auto& texture_frame = global_st.image_grp[(size_t)ImageTypes::IMAGEID_Warp_Texture]->frames.at(image->modifier_data1);
			draw_frame(texture_frame, false, temporary_warp_texture_buffer.data(), frame.size.x, 0, 0, frame.size.x, frame.size.y);
			paint(no_remap(), temporary_warp_texture_buffer.data());
		} else if (image->modifier == 17) {
			auto& data = tileset_img.light_pcx.at(0).data;
			uint8_t* ptr = &data.at(256u * (image->modifier_data1 - 1));
			size_t size = data.data() + data.size() - ptr;
			auto glow = [ptr, size](uint8_t, uint8_t old_value) {
				if (old_value >= size) return (uint8_t)0;
				return ptr[old_value];
			};
			paint(glow);
		} else {
			throw std::runtime_error(format("don't know how to draw image modifier %d (frame %d, image_type %d, image frame_index %d, map pos %d,%d) -- fail closed",
				image->modifier, st.current_frame, (int)image->image_type->id, image->frame_index, map_pos.x, map_pos.y).c_str());
		}
		if (sd_grey && !spectator_body_cloak) {
			const bool opaque = image->modifier == 0 || image->modifier == 1;
			bool silhouette_verified = false;
			const int flash_alpha = image->modifier == 17
				? sd_grey->robotics_flash_alpha(image->image_type->id, image->modifier_data1) : -1;
			using Effect = ExperimentalSdGrey::Effect;
			const Effect effect = image->modifier == 9 ? sd_grey->source_over_kind(image->image_type->id) : Effect::none;
			const auto effect_frame = effect != Effect::none
				? sd_grey->frame(size_t(image->image_type->id), image->frame_index, frame, ExperimentalSdGrey::Mask::effect)
				: ExperimentalSdGrey::Frame{};
			const auto asset_frame = grey && opaque
				? sd_grey->frame((size_t)image->image_type->id, image->frame_index, frame)
				: ExperimentalSdGrey::Frame{};
			const bool flipped = i_flag(image, image_t::flag_horizontally_flipped);
			// The game's GRP rasterizer supplies exact clipping, transparency and pixel order.
			// This pass returns the underlying index unchanged. It only updates the RGB plane.
			auto overlay = [&](uint8_t source, uint8_t& indexed) {
				const size_t pos = size_t(&indexed - data);
				auto& pixel = sd_grey->pixels.at(pos);
				if (fog != SpriteFog::none) {
					const auto level = (fog == SpriteFog::terrain ? fog_light : sight_light)[pos];
					if (level == 0) return indexed;
					// A partial enemy pixel has already been composited into the
					// indexed plane. Keep it instead of overlaying an opaque RGB pixel.
					if (level != 31) { pixel = 0; return indexed; }
				}
				const size_t dx = size_t(int(pos % data_pitch) - screen_x);
				const size_t dy = size_t(int(pos / data_pitch) - screen_y);
				const bool team = source >= 8 && source < 16;
				if (opaque || image->modifier == 12) {
					if (pixel) ++sd_grey->overwritten_pixels;
					pixel = grey && opaque ? sd_grey->shade(asset_frame, flipped ? frame.size.x - 1 - dx : dx, dy, team) : 0;
					if (pixel) ++sd_grey->covered_pixels;
				} else if ((image->modifier == 10 || flash_alpha >= 0) && pixel && !(pixel & ExperimentalSdGrey::unresolved)) {
					if (!silhouette_verified) {
						sd_grey->frame(size_t(image->image_type->id), image->frame_index, frame, ExperimentalSdGrey::Mask::silhouette);
						silhouette_verified = true;
					}
					if (flash_alpha >= 0) {
						pixel = sd_grey->brighten(pixel, unsigned(flash_alpha));
						++sd_grey->robotics_flash_pixels;
					} else {
						pixel = sd_grey->opaque_shadow(pixel);
						++sd_grey->shadow_pixels;
					}
				} else if (effect != Effect::none) {
					if (!pixel || (pixel & ExperimentalSdGrey::unresolved)) return indexed;
					if (!sd_grey->source_over_effect(effect_frame, flipped ? frame.size.x - 1 - dx : dx, dy, pixel)) return indexed;
					if (effect == Effect::nexus_glow) ++sd_grey->nexus_glow_pixels;
					else if (effect == Effect::mining_beam) ++sd_grey->particle_beam_pixels;
					else ++sd_grey->combat_effect_pixels[size_t(image->image_type->id)];
				} else if (image->modifier == 8) {
					// Distortion samples another indexed destination pixel. Refuse an
					// unresolved read instead of giving it a plausible indexed value.
					const size_t other = pos + source;
					if (pixel || (other < sd_grey->pixels.size() && sd_grey->pixels[other])) {
						pixel = ExperimentalSdGrey::unresolved | (uint32_t(image->image_type->id) << 8) | uint32_t(image->modifier);
						++sd_grey->effect_pixels;
					}
				} else if (pixel || (grey && team && (image->modifier == 2 || image->modifier == 3 || image->modifier == 4))) {
					pixel = ExperimentalSdGrey::unresolved | (uint32_t(image->image_type->id) << 8) | uint32_t(image->modifier);
					++sd_grey->effect_pixels;
				}
				return indexed;
			};
			draw_frame(frame, flipped, dst, data_pitch, offset_x, offset_y, width, height, overlay);
		}
		++drawn_image_count;
	}

	// ui.h:1203-1217 with selection-circle/health-bar layers dropped (no
	// selection exists in a headless render) and a fail-closed check on
	// player color indices (SC:R custom colors >= 16 cannot be represented by
	// tunit.pcx player_unit_colors; renderer-plan §3.2).
	void draw_sprite(const bwgame::sprite_t* sprite, uint8_t* data, size_t data_pitch) {
		using namespace bwgame;
		size_t color_index = st.players[sprite->owner].color;
		if (color_index >= 16 && !(sd_grey && color_index == 22)) {
			throw std::runtime_error(format("sprite owner %d has color index %d >= 16 (frame %d, sprite index %d at %d,%d) -- fail closed, custom SC:R colors unsupported",
				sprite->owner, color_index, st.current_frame, sprite->index, sprite->position.x, sprite->position.y).c_str());
		}
		const auto fog = fog_light.empty() ? SpriteFog::none : sprite_fog(sprite);
		for (auto* image : ptr(reverse(sprite->images))) {
			if (i_flag(image, image_t::flag_hidden)) continue;
			draw_image(image, data, data_pitch, color_index, fog);
		}
		++drawn_sprite_count;
	}

	bwgame::a_vector<std::pair<uint32_t, const bwgame::sprite_t*>> sorted_sprites;

	// ui.h:1221-1259 minus image_draw_queue (HD path) and selection bookkeeping.
	template<class F> void visit_visible_sprites(F visit) {
		using namespace bwgame;
		sorted_sprites.clear();

		auto screen_tile = screen_tile_bounds();

		size_t from_y = screen_tile.from.y;
		if (from_y < 4) from_y = 0;
		else from_y -= 4;
		size_t to_y = screen_tile.to.y;
		if (to_y >= game_st.map_tile_height - 4) to_y = game_st.map_tile_height - 1;
		else to_y += 4;
		for (size_t y = from_y; y != to_y; ++y) {
			for (auto* sprite : ptr(st.sprites_on_tile_line.at(y))) {
				if (s_hidden(sprite)) continue;
				sorted_sprites.emplace_back(sprite_depth_order(sprite), sprite);
			}
		}

		// Sprite storage grows in separate heap blocks. Pointer ordering makes
		// equal-depth overlap depend on allocation addresses (even output paths
		// can change it). Use logical pool order, preserving address order within
		// each block. This is a deterministic renderer policy, not official-client
		// pixel-order certification.
		auto pool_offset = [&](const sprite_t* sprite) {
			return sprite->index == 0 ? size_t{0} : st.sprites_container.capacity - sprite->index;
		};
		std::sort(sorted_sprites.begin(), sorted_sprites.end(), [&](const auto& a, const auto& b) {
			if (a.first != b.first) return a.first < b.first;
			return pool_offset(a.second) < pool_offset(b.second);
		});

		for (auto& v : sorted_sprites) {
			++considered_sprite_count;
			if (!sprite_visible_for_perspective(v.second)) {
				++suppressed_sprite_count;
				continue;
			}
			visit(v.second);
		}
	}
	void draw_sprites(uint8_t* data, size_t data_pitch) {
		visit_visible_sprites([&](const bwgame::sprite_t* sprite) { draw_sprite(sprite, data, data_pitch); });
	}

};
