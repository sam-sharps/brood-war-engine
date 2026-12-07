#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

// Optional true-color plane for named Grey (22) on the installed classic SD sprites.
// An ordinary indexed pixel, a composited RGB pixel, and an unresolved indexed
// effect have distinct values. A later opaque draw can occlude any of them.
class ExperimentalSdGrey {
public:
	static constexpr uint32_t unresolved = 0x80000000u;
	static constexpr uint32_t rgb_tag = 0x01000000u;
	bwgame::a_vector<uint8_t> atlas;
	std::vector<uint32_t> pixels;
	size_t covered_pixels = 0;
	size_t overwritten_pixels = 0;
	size_t effect_pixels = 0;
	size_t nexus_glow_pixels = 0;
	size_t shadow_pixels = 0;
	size_t particle_beam_pixels = 0;
	size_t robotics_flash_pixels = 0;
	size_t cloaked_pixels = 0;
	std::map<size_t, size_t> combat_effect_pixels;

	void begin_frame(size_t size) {
		pixels.assign(size, 0);
		combat_effect_pixels.clear();
		covered_pixels = overwritten_pixels = effect_pixels = nexus_glow_pixels = shadow_pixels =
			particle_beam_pixels = robotics_flash_pixels = cloaked_pixels = 0;
		if (atlas.size() < 0x14c || !magic(0, "ANIM") || atlas[4] != 1 || atlas[5] != 1 || u16(8) != 2 ||
			u16(10) != 999 || !magic(12, "diffuse", 8) || !magic(44, "teamcolor", 10))
			throw std::runtime_error("unsupported installed SD ANIM header or layer layout");
	}

	struct Frame {
		size_t diffuse = 0;
		size_t mask = 0;
		size_t pitch = 0;
		size_t tex_x = 0;
		size_t tex_y = 0;
	};

	enum class Mask { team, silhouette, effect };

	enum class Effect { none, nexus_glow, mining_beam, combat };

	// Each of these effects has a registered native classic-mode sample.
	static Effect source_over_kind(bwgame::ImageTypes id) {
		using ID = bwgame::ImageTypes;
		switch (id) {
		case ID::IMAGEID_Nexus_Overlay: return Effect::nexus_glow;
		case ID::IMAGEID_Particle_Beam_Hit: return Effect::mining_beam;
		case ID::IMAGEID_Shield_Overlay:
		case ID::IMAGEID_Arclite_Shock_Cannon_Hit:
		case ID::IMAGEID_Fragmentation_Grenade_Hit:
		case ID::IMAGEID_Flames1_Type3_Large:
		case ID::IMAGEID_Flames2_Type1_Large:
		case ID::IMAGEID_Flames2_Type2_Large:
		case ID::IMAGEID_Flames7_Type3_Large:
		case ID::IMAGEID_C_10_Canister_Rifle_Hit:
			return Effect::combat;
		default: return Effect::none;
		}
	}

	Frame frame(size_t id, size_t index, const bwgame::grp_t::frame_t& original, Mask kind = Mask::team) {
		const auto key = std::make_tuple(id, index, kind);
		auto found = registered.find(key);
		if (found != registered.end() && found->second.original == &original) return found->second.frame;
		try {
			Frame result = kind == Mask::effect ? bc3_effect_frame(id, index, original)
												: bc1_frame(id, index, original, kind);
			const size_t width = original.size.x, height = original.size.y;
			std::vector<uint8_t> grp_mask(width * height);
			bwgame::draw_frame(original, false, grp_mask.data(), width, 0, 0, width, height,
							   [kind](uint8_t source, uint8_t) {
								   return uint8_t(kind != Mask::team || (source >= 8 && source < 16) ? 255 : 0);
							   });
			// Include transparent RLE runs in the registration. Checking only
			// drawn pixels could miss a displaced team texel in the installed mask.
			for (size_t y = 0; y < height; ++y) {
				for (size_t x = 0; x < width; ++x) {
					uint8_t mask = 0;
					if (kind == Mask::effect) {
						const auto texel = compressed_texel(result, x, y, 16);
						mask = effect_alpha(texel.block, texel.ordinal) ? 255 : 0;
					} else if (kind == Mask::silhouette)
						mask = bc1_opaque(result, x, y) ? 255 : 0;
					else if (result.mask)
						mask = atlas[result.mask + (result.tex_y + y) * result.pitch + result.tex_x + x];
					// Some GRP effects draw extra low-intensity palette bytes where
					// the installed RGBA is transparent. Source-over leaves those
					// RGB pixels intact. Every positive RGBA sample must still be drawn.
					if (mask != grp_mask[y * width + x] && !(kind == Mask::effect && mask == 0))
						throw std::runtime_error(kind == Mask::team ? "SD and GRP team masks differ"
							: "SD and GRP effect coverage differs");
				}
			}
			registered[key] = {&original, result};
			return result;
		} catch (const std::runtime_error& ex) {
			throw std::runtime_error("experimental Grey image " + std::to_string(id) + " frame " +
									 std::to_string(index) + ": " + ex.what());
		}
	}

private:
	struct RegisteredFrame {
		const bwgame::grp_t::frame_t* original;
		Frame frame;
	};
	std::map<std::tuple<size_t, size_t, Mask>, RegisteredFrame> registered;

	size_t image_entry(size_t id) const {
		size_t current = id;
		size_t entry = 0;
		for (size_t visited = 0;; ++visited) {
			if (current >= u16(10) || visited >= u16(10))
				throw std::runtime_error("invalid SD ANIM image reference");
			entry = u32(0x14c + 4 * current);
			const size_t reference = u16(entry + 2);
			if (reference == 65535) break;
			current = reference;
		}
		return entry;
	}

	Frame bc1_frame(size_t id, size_t index, const bwgame::grp_t::frame_t& original, Mask kind) const {
		const size_t entry = image_entry(id);
		// The installed BMP layer is the authoritative binary team mask. An absent
		// layer has no team pixels, independently of the sprite owner's color.
		const size_t mask = u32(entry + 24);
		if (kind == Mask::team && !mask) return {};
		if (index >= u16(entry)) throw std::runtime_error("missing SD ANIM frame");
		const size_t frame_pos = u32(entry + 8) + 16 * index;
		const size_t x = u16(frame_pos), y = u16(frame_pos + 2);
		const size_t w = u16(frame_pos + 8), h = u16(frame_pos + 10);
		const size_t diffuse = u32(entry + 12), pitch = u16(entry + 20), height = u16(entry + 22);
		const size_t diffuse_size = u32(entry + 16), mask_size = u32(entry + 28);
		if (u16(frame_pos + 4) != original.offset.x || u16(frame_pos + 6) != original.offset.y ||
			w != original.size.x || h != original.size.y || !pitch || !height || x + w > pitch || y + h > height ||
			(mask && (u16(entry + 32) != pitch || u16(entry + 34) != height)))
			throw std::runtime_error("SD atlas and classic GRP frame geometry differ");
		if ((mask && (!magic(mask, "BMP ") || mask_size != 4 + pitch * height)) || !magic(diffuse, "DDS ") ||
			u32(diffuse + 4) != 124 || !magic(diffuse + 84, "DXT1") || u32(diffuse + 12) != height ||
			u32(diffuse + 16) != pitch || diffuse_size != 128 + ((pitch + 3) / 4) * ((height + 3) / 4) * 8)
			throw std::runtime_error("unsupported SD team mask or diffuse format");
		if (mask) bounds(mask, mask_size);
		bounds(diffuse, diffuse_size);
		return {diffuse + 128, mask ? mask + 4 : 0, pitch, x, y};
	}

	struct CompressedTexel {
		size_t block;
		unsigned ordinal;
	};

	static CompressedTexel compressed_texel(const Frame& frame, size_t x, size_t y, size_t block_bytes) {
		x += frame.tex_x;
		y += frame.tex_y;
		const size_t blocks_per_row = (frame.pitch + 3) / 4;
		return {frame.diffuse + block_bytes * ((y / 4) * blocks_per_row + x / 4), unsigned(4 * (y % 4) + x % 4)};
	}

	bool bc1_opaque(const Frame& frame, size_t x, size_t y) const {
		const auto texel = compressed_texel(frame, x, y, 8);
		return u16(texel.block) > u16(texel.block + 2) ||
			((u32(texel.block + 4) >> (2 * texel.ordinal)) & 3) != 3;
	}

public:
	// The installed sprite effect halves the current RGB at a fully opaque
	// shadow texel. Native controls also measure quarter intensity where two
	// ordinary shadow images paint the same terrain texel in succession.
	static uint32_t opaque_shadow(uint32_t old) {
		uint32_t rgb = rgb_tag;
		for (unsigned shift : {0u, 8u, 16u}) {
			const unsigned channel = (old >> shift) & 255;
			rgb |= ((channel + 1) / 2) << shift;
		}
		return rgb;
	}

	// The installed brighten shader paints white using sprite alpha times an
	// external opacity. These coefficients were measured at the indicated
	// Robotics Facility levels in normal classic-mode replay captures.
	static int robotics_flash_alpha(bwgame::ImageTypes id, unsigned level) {
		if (id != bwgame::ImageTypes::IMAGEID_Robotics_Facility_Warp_Flash || level < 48 || level > 63)
			return -1;
		static constexpr std::array<int, 16> opacity = {
			255, 189, 162, 141, 123, 108, 94, 81, 69, 57, -1, -1, 27, -1, -1, -1
		};
		return opacity[level - 48];
	}

	static uint32_t brighten(uint32_t old, unsigned alpha) {
		uint32_t rgb = rgb_tag;
		for (unsigned shift : {0u, 8u, 16u}) {
			const unsigned channel = (old >> shift) & 255;
			rgb |= ((alpha * 255 + (255 - alpha) * channel + 127) / 255) << shift;
		}
		return rgb;
	}

private:
	// Only ordinary effects whose actual native blend was independently measured.
	Frame bc3_effect_frame(size_t id, size_t index, const bwgame::grp_t::frame_t& original) const {
		if (source_over_kind(bwgame::ImageTypes(id)) == Effect::none) throw std::runtime_error("unverified SD effect");
		const size_t entry = image_entry(id);
		if (index >= u16(entry) || u32(entry + 24))
			throw std::runtime_error("unsupported installed SD effect layout");
		const size_t pos = u32(entry + 8) + 16 * index;
		const size_t x = u16(pos), y = u16(pos + 2);
		const size_t w = u16(pos + 8), h = u16(pos + 10);
		const size_t offset = u32(entry + 12), size = u32(entry + 16);
		const size_t pitch = u16(entry + 20), height = u16(entry + 22);
		if (w != original.size.x || h != original.size.y || u16(pos + 4) != original.offset.x ||
			u16(pos + 6) != original.offset.y || x + w > pitch || y + h > height || !magic(offset, "DDS ") ||
			!magic(offset + 84, "DXT5") || u32(offset + 4) != 124 || u32(offset + 12) != height ||
			u32(offset + 16) != pitch || size != 128 + ((pitch + 3) / 4) * ((height + 3) / 4) * 16)
			throw std::runtime_error("SD effect and classic frame geometry or format differ");
		bounds(offset, size);
		return {offset + 128, 0, pitch, x, y};
	}

	unsigned effect_alpha(size_t block, unsigned ordinal) const {
		uint64_t bits = 0;
		for (unsigned i = 0; i != 6; ++i)
			bits |= uint64_t(atlas[block + 2 + i]) << (8 * i);
		const unsigned index = (bits >> (3 * ordinal)) & 7;
		const auto a = unsigned(atlas[block]), b = unsigned(atlas[block + 1]);
		unsigned alpha = a;
		if (index == 1)
			alpha = b;
		else if (index >= 2 && a > b)
			alpha = ((8 - index) * a + (index - 1) * b) / 7;
		else if (index >= 2 && index <= 5)
			alpha = ((6 - index) * a + (index - 1) * b) / 5;
		else if (index >= 6)
			alpha = index == 6 ? 0 : 255;
		return alpha;
	}

public:
	bool source_over_effect(const Frame& frame, size_t x, size_t y, uint32_t& pixel) const {
		const auto texel = compressed_texel(frame, x, y, 16);
		const unsigned alpha = effect_alpha(texel.block, texel.ordinal);
		if (!alpha) return false;
		auto front = block_color(texel.block + 8, texel.ordinal, true);
		uint32_t result = rgb_tag;
		for (unsigned channel = 0; channel != 3; ++channel) {
			unsigned shift = 16 - 8 * channel;
			unsigned back = (pixel >> shift) & 255;
			result |= ((alpha * front[channel] + (255 - alpha) * back + 127) / 255) << shift;
		}
		pixel = result;
		return true;
	}

	// Fully cloaked Grey body images blend their diffuse and team texels
	// with the scene below, as measured on a native Observer and Dragoons.
	uint32_t blend_cloaked(const Frame& frame, size_t x, size_t y, bool team, uint32_t background) const {
		const auto texel = compressed_texel(frame, x, y, 8);
		const auto diffuse = block_color(texel.block, texel.ordinal, false);
		uint32_t result = rgb_tag;
		for (size_t channel = 0; channel != 3; ++channel) {
			const unsigned shift = 16 - 8 * channel;
			const unsigned front = team ? (diffuse[channel] * 128 + 127) / 255 : diffuse[channel];
			const unsigned back = (background >> shift) & 255;
			result |= ((front + back + 1) / 2) << shift;
		}
		return result;
	}

	// Only called on opaque bytes in the original GRP, so a discrepancy in the
	// registered masks is actionable and cannot be hidden by an indexed fallback.
	uint32_t shade(const Frame& frame, size_t x, size_t y, bool team_index) const {
		if (!frame.mask) {
			if (team_index) throw std::runtime_error("classic team pixel lacks an SD team mask");
			return 0;
		}
		const uint8_t mask = atlas[frame.mask + (frame.tex_y + y) * frame.pitch + frame.tex_x + x];
		if (mask != (team_index ? 255 : 0)) throw std::runtime_error("SD and GRP team masks differ");
		if (!mask) return 0;
		const auto texel = compressed_texel(frame, x, y, 8);
		const auto color = block_color(texel.block, texel.ordinal, false);
		uint32_t result = rgb_tag;
		for (size_t channel = 0; channel != 3; ++channel) {
			// Named Grey is encoded as 128/255 in each CCLR RGB channel.
			result |= ((color[channel] * 128 + 127) / 255) << (16 - 8 * channel);
		}
		return result;
	}

private:
	std::array<unsigned, 3> block_color(size_t block, unsigned ordinal, bool four_color) const {
		const uint16_t low = u16(block), high = u16(block + 2);
		const unsigned selector = (u32(block + 4) >> (2 * ordinal)) & 3;
		if (selector == 3 && !four_color && low <= high)
			throw std::runtime_error("transparent diffuse at an opaque team pixel");
		auto a = rgb565(low), b = rgb565(high);
		if (!selector) return a;
		if (selector == 1) return b;
		for (size_t i = 0; i != 3; ++i) {
			if (selector == 2)
				a[i] = four_color || low > high ? (2 * a[i] + b[i]) / 3 : (a[i] + b[i]) / 2;
			else
				a[i] = (a[i] + 2 * b[i]) / 3;
		}
		return a;
	}
	void bounds(size_t at, size_t count) const {
		if (at > atlas.size() || count > atlas.size() - at) throw std::runtime_error("truncated SD ANIM asset");
	}
	bool magic(size_t at, const char* str, size_t len = 4) const {
		bounds(at, len);
		return std::memcmp(atlas.data() + at, str, len) == 0;
	}
	uint16_t u16(size_t at) const {
		bounds(at, 2);
		return uint16_t(atlas[at]) | uint16_t(atlas[at + 1]) << 8;
	}
	uint32_t u32(size_t at) const { return uint32_t(u16(at)) | uint32_t(u16(at + 2)) << 16; }
	static std::array<unsigned, 3> rgb565(uint16_t v) {
		const unsigned r = v >> 11, g = (v >> 5) & 63, b = v & 31;
		return {{(r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)}};
	}
};
