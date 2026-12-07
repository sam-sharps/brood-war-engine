#ifndef FABLE_OPENBW_MODERN_REPLAY_H
#define FABLE_OPENBW_MODERN_REPLAY_H

#include <array>
#include <algorithm>
#include <cstring>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>
#include <zlib.h>

namespace fable {

// Explicit experimental input, extracted from a native replay on this map.
// These opaque settings are preserved, not implemented or certified by the
// exporter. In particular, a matching unit pool is not BFIX/GCFG compatibility.
struct experimental_modern_replay_template {
    std::vector<uint8_t> map;
    std::vector<uint8_t> skin, lmts, bfix, cclr, gcfg;
    // Historical four-section recordings precede GCFG. Select this explicitly
    // from the source envelope so a missing payload still fails by default.
    bool source_has_gcfg = true;
    // The shared header has a separate eight-entry legacy fallback palette.
    // The CCLR extension carries the displayed colors in modern recordings.
    std::optional<std::array<uint32_t, 8>> source_header_colors;
};

namespace modern_replay_detail {

// A checked export policy, not a statement about ladder-map/game limits.
// Callers must fail explicitly rather than truncate a large map or history.
constexpr size_t max_payload_bytes = 16 * 1024 * 1024;
constexpr size_t chunk_bytes = 8192;

inline uint32_t word(const uint8_t* p) {
    return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}

// These are the CCLR wire footprints recognized by screp's ColorByFootprint.
// Three differ from the palette used for rendering those named colors.
inline bool matches_cclr_color(const uint8_t* footprint, int color) {
    constexpr std::array<int, 24> rgb{{
        0xf40404, 0x0c48cc, 0x2cb494, 0x88409c, 0xf88c14, 0x703014, 0xcce0d0, 0xfcfc38,
        0x088008, 0xfcfc7c, 0xecc4b0, -1, 0x74a47c, 0x7290b8, -1, 0x00e4fc,
        0xffc4e4, 0x808000, 0xd2f53c, 0x000080, 0x4068d4, 0xf032e6, 0x808080, 0x3c3c3c}};
    if (color < 0 || size_t(color) >= rgb.size() || rgb[color] < 0 || word(footprint + 12) != 0x3f800000)
        return false;
    for (int component = 0; component < 3; ++component) {
        const unsigned channel = (rgb[color] >> (16 - 8 * component)) & 255;
        const float value = float(channel) / 255.0f;
        uint32_t bits;
        static_assert(sizeof(value) == sizeof(bits), "CCLR components are 32-bit floats");
        std::memcpy(&bits, &value, sizeof(bits));
        if (word(footprint + 4 * component) != bits) return false;
    }
    return true;
}

inline void put_word(std::vector<uint8_t>& out, uint32_t value) {
    for (unsigned shift = 0; shift < 32; shift += 8) out.push_back(uint8_t(value >> shift));
}

inline void check_size(size_t size) {
    if (size > max_payload_bytes) throw std::length_error("modern export payload exceeds 16 MiB");
}

inline void section(std::vector<uint8_t>& out, const uint8_t* bytes, size_t size) {
    check_size(size);
    // The existing decoder consumes no framing bytes for a zero-size payload.
    // An idle game therefore has a zero length followed directly by map size.
    if (size == 0) return;
    const auto crc = crc32(crc32(0, Z_NULL, 0), bytes, static_cast<uInt>(size));
    put_word(out, static_cast<uint32_t>(crc) ^ 0xffffffffu);
    put_word(out, static_cast<uint32_t>((size + chunk_bytes - 1) / chunk_bytes));
    for (size_t start = 0; start < size; start += chunk_bytes) {
        const size_t count = std::min(chunk_bytes, size - start);
        const uint8_t* raw = bytes + start;
        uLongf packed_size = compressBound(static_cast<uLong>(count));
        std::vector<uint8_t> packed(packed_size);
        if (compress2(packed.data(), &packed_size, raw, static_cast<uLong>(count), 9) != Z_OK)
            throw std::runtime_error("modern replay compression failed");
        // screp recognizes zlib by its header. Escape a raw chunk that could
        // otherwise be mistaken for compressed data, even if packing grows it.
        const bool looks_compressed = count > 4 && raw[0] == 0x78;
        const bool compressed = packed_size < count || looks_compressed;
        const size_t encoded_size = compressed ? packed_size : count;
        const uint8_t* encoded = compressed ? packed.data() : raw;
        put_word(out, static_cast<uint32_t>(encoded_size));
        out.insert(out.end(), encoded, encoded + encoded_size);
    }
}

inline void section(std::vector<uint8_t>& out, const std::vector<uint8_t>& bytes) {
    section(out, bytes.data(), bytes.size());
}

// The original five-pool experimental API retains its byte-compatible behavior.
// Explicit lone/fog selections also bind their LMTS words. Fog capacity does
// not encode a replay view or waive independent BFIX/GCFG compatibility checks.
inline void validate_template(const experimental_modern_replay_template& settings,
                              const std::vector<uint8_t>& map,
                              const std::array<uint32_t, 5>& pools,
                              uint32_t selected_lone_slots = 0,
                              uint32_t selected_fog_slots = 0) {
    check_size(map.size());
    if (map.empty() || settings.map != map)
        throw std::invalid_argument("modern metadata template must contain the same map");
    if (settings.skin.size() != 5600 || settings.lmts.size() != 28 || settings.bfix.size() != 8 ||
        settings.cclr.size() != 192 || settings.gcfg.size() != (settings.source_has_gcfg ? 25u : 0u))
        throw std::invalid_argument("modern export requires complete SKIN/LMTS/BFIX/CCLR payloads and matching GCFG presence");
    if (settings.source_header_colors) {
        for (uint32_t index : *settings.source_header_colors)
            if (index >= 8) throw std::invalid_argument("modern fallback color index exceeds the eight map colors");
    }
    for (size_t i = 0; i < 7; ++i)
        if (word(settings.lmts.data() + 4 * i) == 0)
            throw std::invalid_argument("modern metadata declares a zero capacity");
    if (selected_lone_slots != 0 &&
        ((selected_lone_slots != 500 && selected_lone_slots != 1000) ||
         word(settings.lmts.data() + 8) != selected_lone_slots))
        throw std::invalid_argument("modern metadata does not match the explicit lone sprite capacity profile");
    if (selected_fog_slots != 0 &&
        (selected_fog_slots != 1000 || word(settings.lmts.data() + 24) != selected_fog_slots))
        throw std::invalid_argument("modern metadata does not match the explicit fog capacity profile");
    const std::array<size_t, 5> offsets{12, 16, 4, 0, 20}; // units, bullets, sprites, images, orders
    for (size_t i = 0; i < offsets.size(); ++i)
        if (word(settings.lmts.data() + offsets[i]) != pools[i])
            throw std::invalid_argument("modern metadata does not match the session's explicit capacity profiles");
}

inline std::vector<uint8_t> encode_experimental(const std::array<uint8_t, 633>& header,
                               const std::vector<uint8_t>& map, const std::vector<uint8_t>& commands,
                               const std::array<std::string, 12>& names,
                               const std::array<uint32_t, 5>& pools,
                               const experimental_modern_replay_template& settings,
                               uint32_t selected_lone_slots = 0,
                               uint32_t selected_fog_slots = 0) {
    validate_template(settings, map, pools, selected_lone_slots, selected_fog_slots);
    check_size(commands.size());
    std::array<uint8_t, 12 * 96> name_bytes{};
    for (size_t i = 0; i < names.size(); ++i) {
        if (names[i].size() >= 96 || names[i].find('\0') != std::string::npos)
            throw std::invalid_argument("modern player names must be at most 95 bytes without embedded NUL");
        std::copy(names[i].begin(), names[i].end(), name_bytes.begin() + i * 96);
    }
    std::vector<uint8_t> out;
    const uint8_t magic[]{'s', 'e', 'R', 'S'};
    section(out, magic, sizeof(magic));
    const size_t extension_pointer = out.size();
    put_word(out, 0);
    auto recorded_header = header;
    if (settings.source_header_colors) {
        for (size_t i = 0; i < settings.source_header_colors->size(); ++i) {
            const uint32_t index = (*settings.source_header_colors)[i];
            for (unsigned byte = 0; byte < 4; ++byte)
                recorded_header[0x251 + i * 4 + byte] = uint8_t(index >> (8 * byte));
        }
    }
    section(out, recorded_header.data(), recorded_header.size());
    for (const auto* payload : {&commands, &map}) {
        std::vector<uint8_t> length;
        put_word(length, static_cast<uint32_t>(payload->size()));
        section(out, length);
        section(out, *payload);
    }
    section(out, name_bytes.data(), name_bytes.size());
    const uint32_t extension_start = static_cast<uint32_t>(out.size());
    for (unsigned i = 0; i < 4; ++i) out[extension_pointer + i] = uint8_t(extension_start >> (8 * i));
    const std::array<const char*, 5> ids{"SKIN", "LMTS", "BFIX", "CCLR", "GCFG"};
    const std::array<const std::vector<uint8_t>*, 5> payloads{
        &settings.skin, &settings.lmts, &settings.bfix, &settings.cclr, &settings.gcfg};
    const size_t section_count = settings.source_has_gcfg ? ids.size() : ids.size() - 1;
    for (size_t i = 0; i < section_count; ++i) {
        std::vector<uint8_t> framed;
        section(framed, *payloads[i]);
        out.insert(out.end(), ids[i], ids[i] + 4);
        put_word(out, static_cast<uint32_t>(framed.size()));
        out.insert(out.end(), framed.begin(), framed.end());
    }
    return out;
}

} // namespace modern_replay_detail
} // namespace fable

#endif
