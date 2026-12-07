// openbw_render_frame: headless single/multi-frame SD renderer (Track A, M1).
//
// Renders OpenBW simulation state for a replay package using the real SC:R
// classic (SD) art assets loaded from the installed client's CASC storage.
//
// Exactness discipline: every output is a *sim_candidate* visualization.
// OpenBW's draw code is a reimplementation of 1.16.1 rendering; nothing here
// is claimed pixel- or frame-perfect versus the official client. The sidecar
// JSON written next to each PNG carries provenance and exactness labels.
//
// Draw code provenance: the drawing members of frame_renderer below are
// adaptations of external/openbw/ui/ui.h (unpatched upstream); each function
// cites the exact source lines. The engine checkout itself is NOT modified.
//
// Deviation from docs/renderer-plan.md §3.1 (recorded): the plan called for
// reusing engine load_tileset_image_data (ui.h:184-273) directly. M0 asset
// proof (artifacts/render/asset_proof.json, 2026-06-10) showed SC:R CASC does
// not carry classic Tileset/<n>.vx4 (CASC error 2 for all 8 tilesets); it
// ships extended Tileset/<n>.vx4ex instead (16x uint32 per megatile), and the
// SC:R .vr4 files exceed 32768 minitiles (e.g. Jungle.vr4 = 55690), which
// cannot be represented in OpenBW's uint16 vx4_entry. So this tool carries
// its own sd_tileset_data (uint32 minitile refs) + vx4ex loader, modeled
// line-by-line on ui.h:184-273, and a draw_tile adapted from ui.h:275-321.

#include "ui/ui.h" // pulls common.h, ../bwgame.h, ../replay.h (and actions.h via replay.h)

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBIW_WINDOWS_UTF8 0
#include "stb_image_write.h"

#include "CascLib.h"
#include "replay_asset_path.h"
#include "experimental_sd_grey.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <new>
#include <set>
#include <sstream>
#include <string_view>
#include <stdexcept>
#include <string>
#include <vector>

// --- Snapshot memory accounting (M2, docs/renderer-plan.md §4.2) ---
//
// Explicit replacement for gfxtest.cpp's dlmalloc interposition hack
// (gfxtest.cpp:158-245): we replace the global operator new/delete and, while
// a tracking window is open around a snapshot deep copy, account the net heap
// bytes the snapshot owns. bwgame containers all allocate through
// std::allocator -> operator new (containers.h:21-25), so a window around
// copy_state captures every byte of the copy (the saved_state block itself,
// with its inline static_vector storage, is also allocated inside the
// window via make_unique, as is the snapshot map node). Byte counts use
// malloc_size() (the allocator's actual block size), so the accounting is
// exact for the snapshot's owned heap memory.
#if !defined(__APPLE__)
#error "snapshot memory accounting uses malloc_size(); this tool is macOS-only (matches the CascLib .framework link in the Makefile)"
#endif
#include <malloc/malloc.h>

namespace snapshot_mem {
static thread_local bool tracking = false;
static thread_local long long net_bytes = 0;
inline void note_alloc(void* p) {
	if (tracking && p) net_bytes += (long long)malloc_size(p);
}
inline void note_free(void* p) {
	if (tracking && p) net_bytes -= (long long)malloc_size(p);
}
} // namespace snapshot_mem

void* operator new(std::size_t size) {
	void* p = std::malloc(size ? size : 1);
	if (!p) throw std::bad_alloc();
	snapshot_mem::note_alloc(p);
	return p;
}
void* operator new[](std::size_t size) { return ::operator new(size); }
void* operator new(std::size_t size, const std::nothrow_t&) noexcept {
	void* p = std::malloc(size ? size : 1);
	snapshot_mem::note_alloc(p);
	return p;
}
void* operator new[](std::size_t size, const std::nothrow_t& t) noexcept { return ::operator new(size, t); }
void operator delete(void* p) noexcept {
	if (!p) return;
	snapshot_mem::note_free(p);
	std::free(p);
}
void operator delete[](void* p) noexcept { ::operator delete(p); }
void operator delete(void* p, std::size_t) noexcept { ::operator delete(p); }
void operator delete[](void* p, std::size_t) noexcept { ::operator delete(p); }
void operator delete(void* p, const std::nothrow_t&) noexcept { ::operator delete(p); }
void operator delete[](void* p, const std::nothrow_t&) noexcept { ::operator delete(p); }
#if defined(__cpp_aligned_new)
void* operator new(std::size_t size, std::align_val_t al) {
	void* p = nullptr;
	size_t alignment = std::max(sizeof(void*), (size_t)al);
	if (posix_memalign(&p, alignment, size ? size : 1) != 0) throw std::bad_alloc();
	snapshot_mem::note_alloc(p);
	return p;
}
void* operator new[](std::size_t size, std::align_val_t al) { return ::operator new(size, al); }
void* operator new(std::size_t size, std::align_val_t al, const std::nothrow_t&) noexcept {
	void* p = nullptr;
	size_t alignment = std::max(sizeof(void*), (size_t)al);
	if (posix_memalign(&p, alignment, size ? size : 1) != 0) return nullptr;
	snapshot_mem::note_alloc(p);
	return p;
}
void* operator new[](std::size_t size, std::align_val_t al, const std::nothrow_t& t) noexcept { return ::operator new(size, al, t); }
void operator delete(void* p, std::align_val_t) noexcept {
	if (!p) return;
	snapshot_mem::note_free(p);
	std::free(p);
}
void operator delete[](void* p, std::align_val_t al) noexcept { ::operator delete(p, al); }
void operator delete(void* p, std::size_t, std::align_val_t al) noexcept { ::operator delete(p, al); }
void operator delete[](void* p, std::size_t, std::align_val_t al) noexcept { ::operator delete(p, al); }
void operator delete(void* p, std::align_val_t al, const std::nothrow_t&) noexcept { ::operator delete(p, al); }
void operator delete[](void* p, std::align_val_t al, const std::nothrow_t&) noexcept { ::operator delete(p, al); }
#endif

// ui/common.h declares bwgame::ui::log_str / fatal_error_str (used by ui::log
// etc). gfxtest.cpp:24-41 defines them with std::terminate; we throw instead
// so all failures surface as catchable exceptions with repro context.
namespace bwgame {
namespace ui {
void log_str(a_string str) {
	fwrite(str.data(), str.size(), 1, stderr);
	fflush(stderr);
}
void fatal_error_str(a_string str) {
	throw std::runtime_error("bwgame fatal error: " + std::string(str.c_str()));
}
}
}

namespace {

struct PlayerSpec {
	int slot = -1;
	int player_id = -1;
	int race = 0;
	int team = 0;
	int color = 0;
};

struct AssetLoadRecord {
	std::string path;
	std::string status;
	size_t bytes = 0;
	std::string hash_fnv1a64;
	std::string error;
};

#include "openbw_sd_frame_renderer.h"

std::vector<std::string> split(const std::string& value, char delimiter) {
	std::vector<std::string> out;
	std::string current;
	for (char c : value) {
		if (c == delimiter) {
			out.push_back(current);
			current.clear();
		} else {
			current.push_back(c);
		}
	}
	out.push_back(current);
	return out;
}

int parse_vision_owner(const std::string& value) {
	if (value == "observer") return -1;
	size_t parsed = 0;
	int owner = std::stoi(value, &parsed);
	if (parsed != value.size() || owner < 0 || owner > 7) {
		throw std::runtime_error("--vision-owner must be 0..7 or observer: " + value);
	}
	return owner;
}

std::string vision_owner_label(int owner) {
	if (owner < 0) return "observer";
	return std::to_string(owner);
}

// Same wire format as openbw_headless_probe --players: slot:id:race:team:color
std::vector<PlayerSpec> parse_players(const std::string& value) {
	std::vector<PlayerSpec> out;
	if (value.empty()) return out;
	for (const auto& item : split(value, ',')) {
		auto parts = split(item, ':');
		if (parts.size() != 5) throw std::runtime_error("invalid player spec: " + item);
		PlayerSpec p;
		p.slot = std::stoi(parts[0]);
		p.player_id = std::stoi(parts[1]);
		p.race = std::stoi(parts[2]);
		p.team = std::stoi(parts[3]);
		p.color = std::stoi(parts[4]);
		if (p.slot < 0 || p.slot >= 8) throw std::runtime_error("invalid player slot: " + item);
		out.push_back(p);
	}
	return out;
}

uint64_t fnv1a64(const uint8_t* data, size_t size) {
	uint64_t hash = 14695981039346656037ULL;
	for (size_t i = 0; i != size; ++i) {
		hash ^= (uint64_t)data[i];
		hash *= 1099511628211ULL;
	}
	return hash;
}

std::string hex64(uint64_t value) {
	std::ostringstream out;
	out << std::hex << std::setfill('0') << std::setw(16) << value;
	return out.str();
}

std::string json_escape(const std::string& value) {
	std::ostringstream out;
	for (unsigned char c : value) {
		switch (c) {
		case '\\': out << "\\\\"; break;
		case '"': out << "\\\""; break;
		case '\n': out << "\\n"; break;
		case '\r': out << "\\r"; break;
		case '\t': out << "\\t"; break;
		default:
			if (c < 0x20) {
				static const char* hex = "0123456789abcdef";
				out << "\\u00" << hex[(c >> 4) & 0xf] << hex[c & 0xf];
			} else {
				out << c;
			}
		}
	}
	return out.str();
}

std::vector<uint8_t> read_bytes(const std::string& path) {
	std::ifstream in(path, std::ios::binary);
	if (!in) throw std::runtime_error("failed to read " + path);
	std::vector<uint8_t> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	return data;
}

void write_text(const std::string& path, const std::string& text) {
	std::ofstream out(path, std::ios::binary);
	if (!out) throw std::runtime_error("failed to write " + path);
	out << text;
}

// CASC-backed loader matching the openbw_headless_probe.cpp:146-218 pattern
// (fail closed on open/size/short read, FNV-1a64 per-file trace).
class CascLoader {
	HANDLE storage = nullptr;
	std::filesystem::path loose_assets;
	std::vector<AssetLoadRecord>* trace = nullptr;

	void record(std::string path, std::string status, size_t bytes, std::string hash, std::string error) {
		if (!trace) return;
		trace->push_back(AssetLoadRecord{std::move(path), std::move(status), bytes, std::move(hash), std::move(error)});
	}

public:
	explicit CascLoader(const std::string& install, std::vector<AssetLoadRecord>* trace = nullptr, bool loose = false)
		: trace(trace) {
		if (loose) {
			loose_assets = std::filesystem::absolute(install);
			return;
		}
		if (!CascOpenStorage(install.c_str(), 0, &storage)) {
			throw std::runtime_error("CascOpenStorage failed: " + std::to_string(GetCascError()));
		}
	}
	~CascLoader() {
		if (storage) CascCloseStorage(storage);
	}
	CascLoader(const CascLoader&) = delete;
	CascLoader& operator=(const CascLoader&) = delete;

	void operator()(bwgame::a_vector<uint8_t>& dst, bwgame::a_string filename) {
		std::string requested = filename.c_str();
		if (!loose_assets.empty()) {
			const auto path = loose_assets / replay_asset_path(requested);
			std::ifstream file(path, std::ios::binary | std::ios::ate);
			if (!file) throw std::runtime_error("missing bundled asset: " + requested);
			const auto size = file.tellg();
			if (size < 0 || size > UINT32_MAX) throw std::runtime_error("invalid asset size: " + requested);
			dst.resize(static_cast<size_t>(size));
			file.seekg(0);
			if (!file.read(reinterpret_cast<char*>(dst.data()), size)) throw std::runtime_error("failed to read asset: " + requested);
			if (trace) record(requested, "ok", dst.size(), hex64(fnv1a64(dst.data(), dst.size())), "");
			return;
		}
		HANDLE file = nullptr;
		if (!CascOpenFile(storage, requested.c_str(), 0, CASC_OPEN_BY_NAME, &file)) {
			DWORD err = GetCascError();
			record(requested, "error", 0, "", "CascOpenFile:" + std::to_string(err));
			throw std::runtime_error("CascOpenFile failed for " + requested + ": " + std::to_string(err));
		}
		ULONGLONG size64 = 0;
		if (!CascGetFileSize64(file, &size64)) {
			DWORD err = GetCascError();
			CascCloseFile(file);
			record(requested, "error", 0, "", "CascGetFileSize64:" + std::to_string(err));
			throw std::runtime_error("CascGetFileSize64 failed for " + requested + ": " + std::to_string(err));
		}
		if (size64 > 0xffffffffULL) {
			CascCloseFile(file);
			record(requested, "error", 0, "", "file_too_large");
			throw std::runtime_error("CASC file too large: " + requested);
		}
		dst.resize((size_t)size64);
		DWORD read = 0;
		if (!dst.empty() && !CascReadFile(file, dst.data(), (DWORD)dst.size(), &read)) {
			DWORD err = GetCascError();
			CascCloseFile(file);
			record(requested, "error", (size_t)read, "", "CascReadFile:" + std::to_string(err));
			throw std::runtime_error("CascReadFile failed for " + requested + ": " + std::to_string(err));
		}
		CascCloseFile(file);
		if (read != dst.size()) {
			record(requested, "error", (size_t)read, "", "short_read");
			throw std::runtime_error("short CASC read for " + requested);
		}
		record(requested, "ok", dst.size(), hex64(fnv1a64(dst.data(), dst.size())), "");
	}
};

// Reverse one transparent Citadel texel in an in-memory copy of the installed
// SD mask. A cropped or opaque-pixels-only registration would miss this case.
int self_test_sd_mask_registration(const std::string& data_dir) {
	CascLoader loader(data_dir);
	ExperimentalSdGrey art;
	loader(art.atlas, "SD/mainSD.anim");
	art.begin_frame(1);
	bwgame::a_vector<uint8_t> bytes;
	loader(bytes, "unit/protoss/citadel.grp");
	auto grp = bwgame::read_grp(bwgame::data_loading::data_reader_le(bytes.data(), bytes.data() + bytes.size()));
	const auto& original = grp.frames.at(0);
	const auto registered = art.frame(164, 0, original);
	if (!registered.mask) throw std::runtime_error("Citadel test needs the installed binary team mask");
	auto other_grp = original;
	const size_t width = original.size.x, height = original.size.y;
	std::vector<uint8_t> occupied(width * height);
	bwgame::draw_frame(original, false, occupied.data(), width, 0, 0, width, height,
		[](uint8_t, uint8_t) { return uint8_t(1); });
	auto hole = std::find(occupied.begin(), occupied.end(), 0);
	if (hole == occupied.end()) throw std::runtime_error("Citadel test needs a transparent RLE run");
	const size_t pos = size_t(hole - occupied.begin());
	art.atlas[registered.mask + (registered.tex_y + pos / width) * registered.pitch + registered.tex_x + pos % width] = 255;
	try {
		art.frame(164, 0, other_grp);
	} catch (const std::runtime_error& ex) {
		if (std::string(ex.what()).find("SD and GRP team masks differ") == std::string::npos) throw;
		std::cout << "{\"valid_original\":true,\"rejected_displaced_mask\":true}\n";
		return 0;
	}
	throw std::runtime_error("displaced SD mask accepted on a transparent GRP texel");
}

// Exercise the production sprite draw path with synthetic opaque GRPs. Logical
// pool chunks occupy both physical address orders, without depending on malloc
// to happen to return a particular layout or on installed game assets.
int self_test_sprite_layer_order() {
	using namespace bwgame;
	auto global = std::make_unique<global_state>();
	auto game = std::make_unique<game_state>();
	auto state_ptr = std::make_unique<state>();
	auto actions = std::make_unique<action_state>();
	replay_state replay{};
	auto& st = *state_ptr;
	st.global = global.get();
	st.game = game.get();
	game->map_tile_width = game->map_tile_height = 16;
	game->map_width = game->map_height = 512;
	st.sprites_on_tile_line.resize(16);
	st.players[0].color = 0;
	frame_renderer renderer(st, *actions, replay);
	renderer.img = {};
	renderer.screen_pos = {0, 0};
	renderer.screen_width = renderer.view_width = 8;
	renderer.screen_height = renderer.view_height = 8;

	using chunk_t = std::array<sprite_t, 25>;
	auto storage_a = std::make_unique<chunk_t>();
	auto storage_b = std::make_unique<chunk_t>();
	chunk_t* low = storage_a.get();
	chunk_t* high = storage_b.get();
	if (reinterpret_cast<uintptr_t>(low) > reinterpret_cast<uintptr_t>(high)) std::swap(low, high);

	struct test_case {
		const char* name;
		size_t first_slot, second_slot;
		size_t first_index, second_index;
		int first_elevation, second_elevation;
		uint8_t expected;
	};
	// Fixed examples from object_container's 2500-slot pool, not another sort
	// implementation. Palette 31 belongs to the first sprite, 47 to the second.
	const std::array<test_case, 4> cases{{
		{"across_chunks", 24, 25, 2476, 2475, 4, 4, 47},
		{"within_chunk", 1, 2, 2499, 2498, 4, 4, 47},
		{"index_zero", 0, 1, 0, 2499, 4, 4, 47},
		{"depth_before_pool_order", 24, 25, 2476, 2475, 5, 4, 31},
	}};
	std::ostringstream checks;
	int failures = 0;
	int count = 0;
	for (bool reverse_chunks : {false, true}) {
		std::array<chunk_t*, 2> chunks = reverse_chunks
			? std::array<chunk_t*, 2>{high, low} : std::array<chunk_t*, 2>{low, high};
		for (bool reverse_traversal : {false, true}) {
			for (const auto& test : cases) {
				std::array<sprite_t*, 2> sprites{{
					&(*chunks[test.first_slot / 25])[test.first_slot % 25],
					&(*chunks[test.second_slot / 25])[test.second_slot % 25],
				}};
				std::array<image_t, 2> images{};
				std::array<grp_t, 2> grps{};
				for (size_t i = 0; i != sprites.size(); ++i) {
					auto& sprite = *sprites[i];
					sprite = {};
					sprite.index = i == 0 ? test.first_index : test.second_index;
					sprite.position = {4, 4};
					sprite.elevation_level = i == 0 ? test.first_elevation : test.second_elevation;
					grps[i].width = grps[i].height = 1;
					grps[i].frames.resize(1);
					auto& frame = grps[i].frames.front();
					frame.offset = {0, 0};
					frame.size = {1, 1};
					frame.line_data_offset = {0};
					frame.data_container = {1, static_cast<uint8_t>(i == 0 ? 31 : 47)};
					images[i].grp = &grps[i];
					images[i].sprite = &sprite;
					sprite.main_image = &images[i];
					sprite.images.push_back(images[i]);
				}
				auto& line = st.sprites_on_tile_line[0];
				line.push_back(*sprites[reverse_traversal ? 1 : 0]);
				line.push_back(*sprites[reverse_traversal ? 0 : 1]);
				std::array<uint8_t, 64> pixels{};
				renderer.drawn_sprite_count = renderer.drawn_image_count = 0;
				renderer.draw_sprites(pixels.data(), 8);
				bool pass = renderer.drawn_sprite_count == 2 && renderer.drawn_image_count == 2;
				for (size_t pixel = 0; pixel != pixels.size(); ++pixel) {
					if (pixels[pixel] != (pixel == 36 ? test.expected : 0)) pass = false;
				}
				if (!pass) ++failures;
				if (count++) checks << ",";
				checks << "{\"name\":\"" << test.name << "\",\"reverse_chunks\":" << (reverse_chunks ? "true" : "false")
					<< ",\"reverse_traversal\":" << (reverse_traversal ? "true" : "false")
					<< ",\"status\":\"" << (pass ? "pass" : "fail") << "\",\"pixel\":" << (int)pixels[36]
					<< ",\"expected_pixel\":" << (int)test.expected << "}";
				line.clear();
				for (auto* sprite : sprites) sprite->images.clear();
			}
		}
	}
	std::cout << "{\"schema_version\":\"openbw_renderer_sprite_layer_order_selftest.v0\",\"exactness\":\"sim_candidate\",\"status\":\""
		<< (failures ? "fail" : "pass") << "\",\"checks\":[" << checks.str() << "]}\n";
	return failures ? 1 : 0;
}

struct ViewportSpec {
	bool full = true;
	int x = 0;
	int y = 0;
	size_t width = 0;
	size_t height = 0;
	std::string raw = "full";
};

ViewportSpec parse_viewport(const std::string& value) {
	ViewportSpec spec;
	spec.raw = value;
	if (value.empty() || value == "full") {
		spec.full = true;
		return spec;
	}
	// x,y,WxH (map-pixel origin)
	auto parts = split(value, ',');
	if (parts.size() != 3) throw std::runtime_error("invalid --viewport (want 'full' or 'x,y,WxH'): " + value);
	auto dims = split(parts[2], 'x');
	if (dims.size() != 2) throw std::runtime_error("invalid --viewport dimensions (want WxH): " + value);
	spec.full = false;
	spec.x = std::stoi(parts[0]);
	spec.y = std::stoi(parts[1]);
	spec.width = (size_t)std::stoul(dims[0]);
	spec.height = (size_t)std::stoul(dims[1]);
	if (spec.width == 0 || spec.height == 0) throw std::runtime_error("viewport dimensions must be positive: " + value);
	if (spec.x < 0 || spec.y < 0) throw std::runtime_error("viewport origin must be non-negative: " + value);
	return spec;
}

std::vector<int> parse_frames(const std::string& value) {
	std::vector<int> out;
	for (const auto& item : split(value, ',')) {
		if (item.empty()) continue;
		int frame = std::stoi(item);
		if (frame < 0) throw std::runtime_error("frame must be non-negative: " + item);
		out.push_back(frame);
	}
	return out;
}

// --frame-range start:end[:step], inclusive bounds (end included only when
// start + k*step lands on it), step defaults to 1.
std::vector<int> parse_frame_range(const std::string& value) {
	auto parts = split(value, ':');
	if (parts.size() != 2 && parts.size() != 3) throw std::runtime_error("invalid --frame-range (want start:end[:step]): " + value);
	long long start = std::stoll(parts[0]);
	long long end = std::stoll(parts[1]);
	long long step = parts.size() == 3 ? std::stoll(parts[2]) : 1;
	if (start < 0) throw std::runtime_error("--frame-range start must be non-negative: " + value);
	if (end < start) throw std::runtime_error("--frame-range end must be >= start: " + value);
	if (step <= 0) throw std::runtime_error("--frame-range step must be positive: " + value);
	std::vector<int> out;
	for (long long f = start; f <= end; f += step) out.push_back((int)f);
	return out;
}

// --- Scrub snapshots (M2): gfxtest.cpp:47-51 saved_state precedent with the
// apm tracking dropped (not simulated here). copy_state is the engine's
// in-memory deep copy (bwgame.h:20457, state_copier bwgame.h:20256;
// action_state overload actions.h:528).
//
// action_st is held behind unique_ptr because the patched engine's
// action_state is ~80 MB (inline static_vector instrumentation buffers,
// actions.h:462-526); a by-value member/temporary would blow the 8 MB main
// stack (the headless probe heap-allocates its action_state for the same
// reason). All action_state copies below are materialized directly in heap
// storage via `new action_state(copy_state(...))` (C++17 guaranteed copy
// elision of the prvalue into the new-allocation).
struct saved_state {
	bwgame::state st;
	std::unique_ptr<bwgame::action_state> action_st;
};

struct budget_exceeded_error : std::runtime_error {
	std::string accounting_json;
	budget_exceeded_error(const std::string& what, std::string accounting)
		: std::runtime_error(what), accounting_json(std::move(accounting)) {}
};

struct snapshot_store {
	int interval = 240;
	long long budget_mb = 2048;
	long long budget_bytes = 2048ll * 1024 * 1024;
	long long total_bytes = 0;
	std::map<int, std::unique_ptr<saved_state>> by_frame;
	std::map<int, long long> bytes_by_frame; // committed (within-budget) snapshots only

	// Exact accounting dump: every committed snapshot with its measured byte
	// footprint, plus the pending snapshot that tripped the budget (if any).
	std::string accounting_json(int pending_frame, long long pending_bytes) const {
		std::ostringstream out;
		out << "{\"snapshot_interval\": " << interval
			<< ", \"budget_mb\": " << budget_mb
			<< ", \"budget_bytes\": " << budget_bytes
			<< ", \"committed_snapshot_count\": " << bytes_by_frame.size()
			<< ", \"committed_total_bytes\": " << total_bytes
			<< ", \"byte_metric\": \"net malloc_size of all heap blocks allocated during the snapshot deep copy (saved_state block + every container allocation + snapshot map node)\"";
		if (pending_frame >= 0) {
			out << ", \"pending_snapshot\": {\"frame\": " << pending_frame << ", \"bytes\": " << pending_bytes
				<< ", \"would_be_total_bytes\": " << (total_bytes + pending_bytes) << "}";
		}
		out << ", \"snapshots\": [";
		bool first = true;
		for (const auto& v : bytes_by_frame) {
			if (!first) out << ", ";
			first = false;
			out << "{\"frame\": " << v.first << ", \"bytes\": " << v.second << "}";
		}
		out << "]}";
		return out.str();
	}
};

struct RenderResult {
	std::string png_path;
	size_t png_bytes = 0;
	std::string png_hash_fnv1a64;
	size_t drawn_sprites = 0;
	size_t drawn_images = 0;
	size_t considered_sprites = 0;
	size_t suppressed_sprites = 0;
	size_t retained_explored_resource_sprites = 0;
	size_t fog_explored_pixels = 0;
	size_t fog_unexplored_pixels = 0;
	TileVisionCounts tile_counts;
	double draw_ms = 0.0;
	double encode_ms = 0.0;
};

double ms_since(std::chrono::steady_clock::time_point t0) {
	return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

std::string substitute_frame(const std::string& tmpl, int frame) {
	std::string token = "{frame}";
	auto pos = tmpl.find(token);
	if (pos == std::string::npos) return tmpl;
	std::ostringstream frame_str;
	frame_str << std::setfill('0') << std::setw(6) << frame;
	std::string out = tmpl;
	out.replace(pos, token.size(), frame_str.str());
	return out;
}

struct InputFileInfo {
	std::string path;
	size_t bytes = 0;
	std::string hash_fnv1a64;
};

#include "openbw_browser_view.h"
#include "openbw_browser_timeline.h"
#include "openbw_scv_production.h"

} // namespace

int main(int argc, char** argv) {
	std::string data_dir = "/Applications/StarCraft";
	std::string asset_mode = "casc";
	std::string map_chk;
	std::string commands_bin;
	std::string replay_input_profile = "literal";
	std::string players_arg;
	std::string frames_arg;
	std::string frame_range_arg;
	std::string viewport_arg = "full";
	std::string out_template;
	std::string engine_sha = "unknown";
	std::string self_test;
	bool experimental_sd_grey = false;
	std::string experiment_unit_capacity_profile = "current";
	std::string experiment_projectile_capacity_profile = "current";
	std::string experiment_visual_capacity_profile = "current";
	std::string order_capacity_profile = "current";
	std::string lone_sprite_capacity_profile = "current";
	std::string fog_view_profile = "current";
	VisionSpec vision;
	uint32_t random_seed = 0;
	bool has_random_seed = false;
	bool has_replay_unit_tag_delta = false;
	int replay_unit_tag_delta = 0;
	uint32_t creep_seed = 1;
	bool serve = false;
	std::string browser_labels;
	int browser_last_frame = -1;
	int snapshot_interval = 240;
	long long snapshot_budget_mb = 2048;

	try {
		for (int i = 1; i < argc; ++i) {
			std::string arg = argv[i];
			auto need_value = [&](const char* name) -> std::string {
				if (i + 1 >= argc) throw std::runtime_error(std::string(name) + " requires a value");
				return argv[++i];
			};
			if (arg == "--data-dir") data_dir = need_value("--data-dir");
			else if (arg == "--browser-labels") browser_labels = need_value("--browser-labels");
			else if (arg == "--browser-last-frame") browser_last_frame = std::stoi(need_value("--browser-last-frame"));
			else if (arg == "--experimental-sd-grey") experimental_sd_grey = true;
			else if (arg == "--asset-mode") asset_mode = need_value("--asset-mode");
			else if (arg == "--map-chk") map_chk = need_value("--map-chk");
			else if (arg == "--commands-bin") commands_bin = need_value("--commands-bin");
			else if (arg == "--replay-input-profile") replay_input_profile = need_value("--replay-input-profile");
			else if (arg == "--players") players_arg = need_value("--players");
			else if (arg == "--frame" || arg == "--frames") frames_arg = need_value(arg.c_str());
			else if (arg == "--frame-range") frame_range_arg = need_value("--frame-range");
			else if (arg == "--viewport") viewport_arg = need_value("--viewport");
			else if (arg == "--out") out_template = need_value("--out");
			else if (arg == "--engine-sha") engine_sha = need_value("--engine-sha");
			else if (arg == "--self-test") self_test = need_value("--self-test");
			else if (arg == "--experiment-unit-capacity-profile") experiment_unit_capacity_profile = need_value("--experiment-unit-capacity-profile");
			else if (arg == "--experiment-projectile-capacity-profile") experiment_projectile_capacity_profile = need_value("--experiment-projectile-capacity-profile");
			else if (arg == "--experiment-visual-capacity-profile") experiment_visual_capacity_profile = need_value("--experiment-visual-capacity-profile");
			else if (arg == "--experiment-order-capacity-profile") order_capacity_profile = need_value("--experiment-order-capacity-profile");
			else if (arg == "--experiment-lone-sprite-capacity-profile") lone_sprite_capacity_profile = need_value("--experiment-lone-sprite-capacity-profile");
			else if (arg == "--experiment-fog-profile") fog_view_profile = need_value("--experiment-fog-profile");
			else if (arg == "--vision-owner") {
				vision.owner = parse_vision_owner(need_value("--vision-owner"));
				vision.owner_label = vision_owner_label(vision.owner);
			}
			else if (arg == "--fog-mode") vision.fog_mode = need_value("--fog-mode");
			else if (arg == "--random-seed") {
				random_seed = (uint32_t)std::stoul(need_value("--random-seed"), nullptr, 0);
				has_random_seed = true;
			}
			else if (arg == "--replay-unit-tag-delta") {
				replay_unit_tag_delta = std::stoi(need_value("--replay-unit-tag-delta"));
				has_replay_unit_tag_delta = true;
			}
			else if (arg == "--creep-seed") creep_seed = (uint32_t)std::stoul(need_value("--creep-seed"), nullptr, 0);
			else if (arg == "--serve") serve = true;
			else if (arg == "--snapshot-interval") snapshot_interval = std::stoi(need_value("--snapshot-interval"));
			else if (arg == "--snapshot-budget-mb") snapshot_budget_mb = std::stoll(need_value("--snapshot-budget-mb"));
			else throw std::runtime_error("unknown argument: " + arg);
		}
		if (experiment_unit_capacity_profile != "current" && experiment_unit_capacity_profile != "remastered-3400") {
			throw std::runtime_error("unknown experiment unit capacity profile: " + experiment_unit_capacity_profile);
		}
		if (experiment_unit_capacity_profile == "remastered-3400" && has_replay_unit_tag_delta) {
			throw std::runtime_error("remastered-3400 uses direct replay identities; --replay-unit-tag-delta is incompatible");
		}
		if (experiment_projectile_capacity_profile != "current" && experiment_projectile_capacity_profile != "remastered-400") {
			throw std::runtime_error("unknown experiment projectile capacity profile: " + experiment_projectile_capacity_profile);
		}
		if (experiment_visual_capacity_profile != "current" && experiment_visual_capacity_profile != "remastered-5000-10000") {
			throw std::runtime_error("unknown experiment visual capacity profile: " + experiment_visual_capacity_profile);
		}
		if (order_capacity_profile != "current" && order_capacity_profile != "remastered-4000") {
			throw std::runtime_error("unknown experiment order capacity profile: " + order_capacity_profile);
		}
		if (lone_sprite_capacity_profile != "current" && lone_sprite_capacity_profile != "remastered-1000") {
			throw std::runtime_error("unknown experiment lone sprite capacity profile: " + lone_sprite_capacity_profile);
		}
		if (fog_view_profile != "current" && fog_view_profile != "fixed-view-255") {
			throw std::runtime_error("unknown experiment fog profile: " + fog_view_profile);
		}
		if (!self_test.empty()) {
			if (self_test == "sd-mask-registration") return self_test_sd_mask_registration(data_dir);
			if (self_test != "sprite-layer-order") throw std::runtime_error("unknown self-test: " + self_test);
			return self_test_sprite_layer_order();
		}
		if (asset_mode != "casc" && asset_mode != "directory") throw std::runtime_error("unknown asset mode: " + asset_mode);
		if (map_chk.empty()) throw std::runtime_error("--map-chk is required");
		if (commands_bin.empty()) throw std::runtime_error("--commands-bin is required");
		bwgame::replay_input_profile input_profile;
		if (!bwgame::parse_replay_input_profile(replay_input_profile, input_profile))
			throw std::runtime_error("unknown --replay-input-profile: " + replay_input_profile);
		if (players_arg.empty()) throw std::runtime_error("--players is required");
		if (out_template.empty()) throw std::runtime_error("--out is required");
		if (snapshot_interval <= 0) throw std::runtime_error("--snapshot-interval must be positive");
		if (snapshot_budget_mb <= 0) throw std::runtime_error("--snapshot-budget-mb must be positive");
		if (vision.fog_mode != "none" && vision.fog_mode != "classic-mask") {
			throw std::runtime_error("--fog-mode must be none or classic-mask: " + vision.fog_mode);
		}
		if (vision.owner < 0 && vision.fog_mode == "classic-mask") {
			throw std::runtime_error("--fog-mode classic-mask requires --vision-owner 0..7");
		}

		auto player_specs = parse_players(players_arg);
		std::vector<int> frames;
		if (!frames_arg.empty()) frames = parse_frames(frames_arg);
		if (!frame_range_arg.empty()) {
			auto range_frames = parse_frame_range(frame_range_arg);
			frames.insert(frames.end(), range_frames.begin(), range_frames.end());
		}
		std::sort(frames.begin(), frames.end());
		frames.erase(std::unique(frames.begin(), frames.end()), frames.end());
		if (serve) {
			if (!frames.empty()) throw std::runtime_error("--serve does not take --frame/--frames/--frame-range (frames come as 'frame N' requests on stdin)");
			if (browser_labels.empty() && out_template.find("{frame}") == std::string::npos) throw std::runtime_error("--serve requires --out to contain {frame}");
		} else {
			if (frames.empty()) throw std::runtime_error("--frame/--frames or --frame-range is required");
		}
		auto viewport = parse_viewport(viewport_arg);
		std::unique_ptr<browser_view> browser;
		if (!browser_labels.empty()) {
			if (!serve || browser_last_frame < 0) throw std::runtime_error("browser mode requires a completed frame range and --serve");
			browser = std::make_unique<browser_view>(browser_labels);
		}
		if (frames.size() > 1 && out_template.find("{frame}") == std::string::npos) {
			throw std::runtime_error("--out must contain {frame} when rendering multiple frames");
		}

		std::vector<AssetLoadRecord> asset_load_records;

		// 1. Global init from CASC (probe pattern, openbw_headless_probe.cpp:2111-2115).
		auto player_ptr = std::make_unique<bwgame::game_player>();
		auto action_st_ptr = std::make_unique<bwgame::action_state>();
		bwgame::game_player& player = *player_ptr;
		bwgame::action_state& action_st = *action_st_ptr;
		bwgame::replay_state replay_st_dummy; // only read by UI/slider code we do not call

		CascLoader loader(data_dir, &asset_load_records, asset_mode == "directory");
		player.init([&](bwgame::a_vector<uint8_t>& dst, bwgame::a_string filename) {
			loader(dst, std::move(filename));
		});

		player.st().unit_capacity = experiment_unit_capacity_profile == "remastered-3400"
			? bwgame::unit_capacity_profile::experimental_remastered_3400()
			: bwgame::unit_capacity_profile::legacy_1700();
		player.st().projectile_capacity = experiment_projectile_capacity_profile == "remastered-400"
			? bwgame::projectile_capacity_profile::experimental_remastered_400()
			: bwgame::projectile_capacity_profile::legacy_100();
		player.st().visual_capacity = experiment_visual_capacity_profile == "remastered-5000-10000"
			? bwgame::visual_capacity_profile::experimental_remastered_5000_10000()
			: bwgame::visual_capacity_profile::legacy_2500_5000();
		player.st().order_capacity = order_capacity_profile == "remastered-4000"
			? bwgame::order_capacity_profile::experimental_remastered_4000()
			: bwgame::order_capacity_profile::legacy_2000();
		player.st().lone_sprite_capacity = lone_sprite_capacity_profile == "remastered-1000"
			? bwgame::lone_sprite_capacity_profile::experimental_remastered_1000()
			: bwgame::lone_sprite_capacity_profile::legacy_500();
		player.st().fog_view = fog_view_profile == "fixed-view-255"
			? bwgame::fog_view_profile::experimental_fixed_view_255()
			: bwgame::fog_view_profile::disabled();

		// 2. Map load with the same setup_info as the validated probe path
		//    (openbw_headless_probe.cpp:2131-2155). Default-hook
		//    game_load_functions evolves state identically to the probe's
		//    subclass with experiments off (hooks are observation-only).
		auto chk_bytes = read_bytes(map_chk);
		InputFileInfo map_chk_info{map_chk, chk_bytes.size(), hex64(fnv1a64(chk_bytes.data(), chk_bytes.size()))};
		{
			bwgame::game_load_functions load_funcs(player.st());
			load_funcs.setup_info.victory_condition = 1;
			load_funcs.setup_info.starting_units = 1;
			load_funcs.setup_info.resource_type = 1;
			load_funcs.setup_info.starting_minerals = 50;
			for (const auto& spec : player_specs) {
				load_funcs.setup_info.create_melee_units_for_player[spec.slot] = true;
			}
			load_funcs.load_map_data(chk_bytes.data(), chk_bytes.size(), [&]() {
				if (has_random_seed) player.st().lcg_rand_state = random_seed;
				for (size_t i = 0; i != 8; ++i) {
					player.st().players[i].controller = bwgame::player_t::controller_closed;
				}
				for (const auto& spec : player_specs) {
					auto& p = player.st().players[spec.slot];
					p.controller = bwgame::player_t::controller_occupied;
					p.race = (bwgame::race_t)spec.race;
					p.force = spec.team;
				}
			});
		}
		// load_map_data reads the map's COLR section after setup_f. A replay's
		// header colors override those map defaults, matching replay.h:224-230.
		for (const auto& spec : player_specs) {
			player.st().players[spec.slot].color = spec.color;
		}

		// 3. Render-only assets (M0-proven): game/t*.pcx + active tileset.
		frame_renderer renderer(player.st(), action_st, replay_st_dummy);
		renderer.vision = vision;
		if (experimental_sd_grey) {
			renderer.sd_grey = std::make_unique<ExperimentalSdGrey>();
			loader(renderer.sd_grey->atlas, "SD/mainSD.anim");
		}
		bwgame::load_image_data(renderer.img, [&](bwgame::a_vector<uint8_t>& dst, bwgame::a_string filename) {
			loader(dst, std::move(filename));
		});
		size_t tileset_index = player.st().game->tileset_index;
		load_sd_tileset_data(renderer.tileset_img, tileset_index, [&](bwgame::a_vector<uint8_t>& dst, bwgame::a_string filename) {
			loader(dst, std::move(filename));
		});
		renderer.init_creep_random(creep_seed);

		// 4. Sim driver identical to the probe (openbw_headless_probe.cpp:2164-2210)
		//    with default experiments: plain action_functions, state_functions
		//    next_frame (not replay_functions::next_frame).
		auto commands_bytes = read_bytes(commands_bin);
		const auto replay_input = bwgame::prepare_replay_input(input_profile, commands_bytes.data(), commands_bytes.size());
		InputFileInfo commands_info{commands_bin, commands_bytes.size(), hex64(fnv1a64(commands_bytes.data(), commands_bytes.size()))};
		action_st.player_id.fill(-1);
		for (const auto& spec : player_specs) {
			action_st.player_id[spec.slot] = spec.player_id;
		}
		action_st.has_replay_unit_tag_delta = has_replay_unit_tag_delta;
		action_st.replay_unit_tag_delta = replay_unit_tag_delta;
		bwgame::action_functions action_funcs(player.st(), action_st);

		const auto& game_st = *player.st().game;
		size_t map_pixel_width = game_st.map_width;
		size_t map_pixel_height = game_st.map_height;

		if (viewport.full) {
			renderer.screen_pos = {0, 0};
			renderer.screen_width = map_pixel_width;
			renderer.screen_height = map_pixel_height;
		} else {
			if ((size_t)viewport.x + viewport.width > map_pixel_width || (size_t)viewport.y + viewport.height > map_pixel_height) {
				throw std::runtime_error("viewport exceeds map bounds (" + std::to_string(map_pixel_width) + "x" + std::to_string(map_pixel_height) + "): " + viewport.raw);
			}
			renderer.screen_pos = {viewport.x, viewport.y};
			renderer.screen_width = viewport.width;
			renderer.screen_height = viewport.height;
		}
		renderer.view_width = renderer.screen_width;
		renderer.view_height = renderer.screen_height;

		if (renderer.tileset_img.wpe.size() != 256 * 4) throw std::runtime_error("tileset wpe palette invalid");
		if (browser) browser->write_overview(renderer, player.st(), out_template);

		// 5. Render helper shared by the one-shot path and the --serve scrub
		//    path (byte-identical render + sidecar code on both paths):
		//    indexed layer (tiles back, sprites front), then wpe palette ->
		//    RGBA, then PNG.
		auto render_at_current_frame = [&](int target_frame) -> RenderResult {
			if (player.st().current_frame != target_frame) {
				throw std::runtime_error("render requested at frame " + std::to_string(target_frame) + " but simulation is at frame " + std::to_string(player.st().current_frame));
			}
			RenderResult result;
			auto draw_t0 = std::chrono::steady_clock::now();
			renderer.drawn_sprite_count = 0;
			renderer.drawn_image_count = 0;
			renderer.considered_sprite_count = 0;
			renderer.suppressed_sprite_count = 0;
			renderer.retained_explored_resource_sprite_count = 0;
			renderer.fog_explored_pixel_count = 0;
			renderer.fog_unexplored_pixel_count = 0;
			if (!browser) result.tile_counts = renderer.compute_tile_vision_counts();
			const size_t world_width = renderer.screen_width, world_height = renderer.screen_height;
			const size_t pixel_width = browser ? browser->bitmap_extent(world_width) : world_width;
			const size_t pixel_height = browser ? browser->bitmap_extent(world_height) : world_height;
			const auto& wpe = renderer.tileset_img.wpe;
			std::array<std::array<uint8_t, 4>, 256> palette;
			for (size_t i = 0; i != 256; ++i) {
				palette[i] = {wpe[4 * i], wpe[4 * i + 1], wpe[4 * i + 2], 255};
			}

			// Render the same terrain, sight and sprites at all zoom levels. Wide
			// views use bounded strips so an 8192-square map needs no full-size
			// RGBA surface. Sample at the centers of equally sized world cells.
			const size_t step = browser ? browser->sample_step : 1;
			const size_t rows_per_strip = step == 1 ? pixel_height : std::max(size_t(1), 512 / step);
			const int origin_y = renderer.screen_pos.y;
			auto source_pixel = [](size_t i, size_t world, size_t pixels) {
				return ((i * 2 + 1) * world) / (2 * pixels);
			};
			std::vector<size_t> sample_x(pixel_width);
			for (size_t i = 0; i < pixel_width; ++i) sample_x[i] = source_pixel(i, world_width, pixel_width);
			std::vector<uint8_t> rgba(pixel_width * pixel_height * 4);
			std::vector<uint8_t> indexed;
			size_t nonzero_index_count = 0;
			for (size_t row = 0; row < pixel_height; row += rows_per_strip) {
				const size_t end = std::min(pixel_height, row + rows_per_strip);
				const size_t first_y = source_pixel(row, world_height, pixel_height);
				const size_t last_y = source_pixel(end - 1, world_height, pixel_height);
				// Include the next line because a distortion sprite can sample ahead.
				const size_t strip_end = std::min(world_height, last_y + 2);
				renderer.screen_pos.y = origin_y + int(first_y);
				renderer.screen_height = renderer.view_height = strip_end - first_y;
				indexed.assign(world_width * renderer.screen_height, 0);
				if (renderer.sd_grey) renderer.sd_grey->begin_frame(indexed.size());
				renderer.draw_tiles(indexed.data(), world_width);
				renderer.apply_classic_fog_mask(indexed.data(), world_width);
				renderer.draw_sprites(indexed.data(), world_width);

				for (size_t y = row; y < end; ++y) {
					const size_t src_row = (source_pixel(y, world_height, pixel_height) - first_y) * world_width;
					for (size_t x = 0; x < pixel_width; ++x) {
						const size_t src = src_row + sample_x[x];
						const uint8_t index = indexed[src];
						if (index) ++nonzero_index_count;
						auto color = palette[index];
						if (renderer.sd_grey && renderer.sd_grey->pixels[src]) {
							const uint32_t rgb = renderer.sd_grey->pixels[src];
							if (rgb & ExperimentalSdGrey::unresolved)
								throw std::runtime_error("experimental Grey intersects an unsupported indexed effect at viewport pixel " +
									std::to_string(sample_x[x]) + "," + std::to_string(src_row / world_width + first_y) +
									" (image " + std::to_string((rgb >> 8) & 65535) + ", modifier " + std::to_string(rgb & 255) + ")");
							color = {uint8_t(rgb >> 16), uint8_t(rgb >> 8), uint8_t(rgb), 255};
						}
						std::copy(color.begin(), color.end(), rgba.data() + (y * pixel_width + x) * 4);
					}
				}
			}
			renderer.screen_pos.y = origin_y;
			renderer.screen_height = renderer.view_height = world_height;
			result.drawn_sprites = renderer.drawn_sprite_count;
			result.drawn_images = renderer.drawn_image_count;
			result.considered_sprites = renderer.considered_sprite_count;
			result.suppressed_sprites = renderer.suppressed_sprite_count;
			result.retained_explored_resource_sprites = renderer.retained_explored_resource_sprite_count;
			result.fog_explored_pixels = renderer.fog_explored_pixel_count;
			result.fog_unexplored_pixels = renderer.fog_unexplored_pixel_count;

			result.draw_ms = ms_since(draw_t0);
			if (browser) {
				browser_view::write_pixels(out_template, rgba.data(), rgba.size());
				return result;
			}

			auto encode_t0 = std::chrono::steady_clock::now();
			std::string out_png = substitute_frame(out_template, target_frame);
			if (!stbi_write_png(out_png.c_str(), (int)renderer.screen_width, (int)renderer.screen_height, 4, rgba.data(), (int)(renderer.screen_width * 4))) {
				throw std::runtime_error("stbi_write_png failed for " + out_png);
			}
			auto png_bytes = read_bytes(out_png);
			std::string png_hash = hex64(fnv1a64(png_bytes.data(), png_bytes.size()));
			result.encode_ms = ms_since(encode_t0);

			// 6. Sidecar provenance JSON (no wall-clock content: byte-identical
			//    across reruns; determinism gate compares PNG bytes anyway).
			std::ostringstream meta;
			meta << "{\n";
			meta << "  \"schema_version\": \"openbw_frame_render.v0\",\n";
			if (renderer.sd_grey) {
				meta << "  \"experimental_sd_grey\": {\"source\": \"SD/mainSD.anim diffuse and teamcolor, named Grey 128/255\", "
					<< "\"masked_pixel_writes\": " << renderer.sd_grey->covered_pixels
					<< ", \"overwritten_pixel_writes\": " << renderer.sd_grey->overwritten_pixels
					<< ", \"nexus_glow_pixel_writes\": " << renderer.sd_grey->nexus_glow_pixels
					<< ", \"shadow_pixel_writes\": " << renderer.sd_grey->shadow_pixels
					<< ", \"particle_beam_pixel_writes\": " << renderer.sd_grey->particle_beam_pixels
					<< ", \"robotics_flash_pixel_writes\": " << renderer.sd_grey->robotics_flash_pixels
					<< ", \"cloaked_pixel_writes\": " << renderer.sd_grey->cloaked_pixels
					<< ", \"indexed_effect_pixel_writes\": " << renderer.sd_grey->effect_pixels
					<< ", \"combat_effect_pixel_writes_by_image\": {";
				bool first = true;
				for (const auto& item : renderer.sd_grey->combat_effect_pixels) {
					if (!first) meta << ", ";
					meta << "\"" << item.first << "\": " << item.second;
					first = false;
				}
				meta << "}},\n";
			}
			meta << "  \"exactness\": \"sim_candidate\",\n";
			meta << "  \"official_client_evidence\": false,\n";
			meta << "  \"faithful_render\": \"" << (renderer.sd_grey ? "openbw_sd_pipeline_experimental_grey" : "openbw_sd_pipeline") << "\",\n";
			meta << "  \"vision_owner\": ";
			if (vision.owner < 0) meta << "\"observer\"";
			else meta << vision.owner;
			meta << ",\n";
			meta << "  \"fog_mode\": \"" << json_escape(vision.fog_mode) << "\",\n";
			meta << "  \"faithfulness_notes\": [\n";
			meta << "    \"OpenBW draw pipeline with real SC:R classic SD assets; OpenBW rendering is a 1.16.1 reimplementation, NOT claimed pixel- or frame-perfect versus the official client\",\n";
			if (vision.owner < 0) {
				meta << "    \"no fog of war: observer view of full simulation state\",\n";
			} else if (vision.fog_mode == "classic-mask") {
				meta << "    \"player-perspective vision owner " << vision.owner << ": terrain uses visible and explored tiles; enemy sprite pixels use current sight\",\n";
			} else {
				meta << "    \"player-perspective vision owner " << vision.owner << ": terrain fog overlay disabled by --fog-mode none; non-visible non-resource sprites are still suppressed\",\n";
			}
			meta << "    \"creep tile variation uses a fixed cosmetic RNG seed (upstream seeds from wall clock); megatile selection for creep cells follows game_st.cv5 exactly\",\n";
			meta << "    \"non-visible sprites are suppressed for player perspective, with explored map-resource sprites retained to preserve resource-map rendering assumptions\",\n";
			meta << "    \"selection circles, health bars and minimap are not drawn\"\n";
			meta << "  ],\n";
			meta << "  \"engine\": {\"name\": \"openbw\", \"checkout_sha\": \"" << json_escape(engine_sha) << "\", \"draw_code\": \"adapted from ui/ui.h (see src/openbw_render_frame.cpp provenance comments)\"},\n";
			meta << "  \"inputs\": {\n";
			if (fog_view_profile != "current") {
				meta << "    \"fog_view_profile\": \"" << fog_view_profile << "\",\n";
				meta << "    \"fog_capacity_verified\": true,\n";
				meta << "    \"fog_sprite_slots\": " << bwgame::fog_view_profile::fixed_view_capacity << ",\n";
			}
			if (lone_sprite_capacity_profile != "current") {
				meta << "    \"lone_sprite_capacity_profile\": \"" << lone_sprite_capacity_profile << "\",\n";
				meta << "    \"lone_sprite_slots\": " << player.st().lone_sprite_capacity.lone_sprite_slots << ",\n";
			}
			if (order_capacity_profile != "current") {
				meta << "    \"order_capacity_profile\": \"" << order_capacity_profile << "\",\n";
				meta << "    \"order_slots\": " << player.st().order_capacity.order_slots << ",\n";
				meta << "    \"ordinary_queue_limit\": " << player.st().order_capacity.ordinary_queue_limit() << ",\n";
			}
			meta << "    \"experiment_unit_capacity_profile\": \"" << experiment_unit_capacity_profile << "\",\n";
			meta << "    \"effective_unit_capacity\": " << player.st().unit_capacity.unit_slots << ",\n";
			meta << "    \"experiment_projectile_capacity_profile\": \"" << experiment_projectile_capacity_profile << "\",\n";
			meta << "    \"experiment_visual_capacity_profile\": \"" << experiment_visual_capacity_profile << "\",\n";
			meta << "    \"effective_projectile_capacity\": " << player.st().projectile_capacity.bullet_slots << ",\n";
			meta << "    \"effective_sprite_capacity\": " << player.st().visual_capacity.sprite_slots << ",\n";
			meta << "    \"effective_image_capacity\": " << player.st().visual_capacity.image_slots << ",\n";
			meta << "    \"halo_active_limit\": " << player.st().projectile_capacity.halo_active_limit << ",\n";
			meta << "    \"data_dir\": \"" << json_escape(data_dir) << "\",\n";
			meta << "    \"asset_mode\": \"" << json_escape(asset_mode) << "\",\n";
			meta << "    \"map_chk\": {\"path\": \"" << json_escape(map_chk_info.path) << "\", \"bytes\": " << map_chk_info.bytes << ", \"hash_fnv1a64\": \"" << map_chk_info.hash_fnv1a64 << "\"},\n";
			if (input_profile != bwgame::replay_input_profile::literal) meta << "    \"replay_input_profile\": \"" << replay_input_profile << "\",\n";
			meta << "    \"commands_bin\": {\"path\": \"" << json_escape(commands_info.path) << "\", \"bytes\": " << commands_info.bytes << ", \"hash_fnv1a64\": \"" << commands_info.hash_fnv1a64 << "\"},\n";
			meta << "    \"players\": \"" << json_escape(players_arg) << "\",\n";
			meta << "    \"random_seed\": ";
			if (has_random_seed) meta << random_seed;
			else meta << "null";
			meta << ",\n";
			meta << "    \"random_seed_supplied\": " << (has_random_seed ? "true" : "false") << ",\n";
			meta << "    \"replay_unit_tag_delta\": ";
			if (has_replay_unit_tag_delta) meta << replay_unit_tag_delta;
			else meta << "null";
			meta << ",\n";
			meta << "    \"replay_unit_tag_delta_supplied\": " << (has_replay_unit_tag_delta ? "true" : "false") << ",\n";
			meta << "    \"creep_seed\": " << creep_seed << ",\n";
			meta << "    \"viewport\": \"" << json_escape(viewport.raw) << "\",\n";
			meta << "    \"vision_owner\": \"" << json_escape(vision.owner_label) << "\",\n";
			meta << "    \"fog_mode\": \"" << json_escape(vision.fog_mode) << "\"\n";
			meta << "  },\n";
			meta << "  \"frame\": " << target_frame << ",\n";
			meta << "  \"state\": {\"player_colors\": [";
			for (size_t i = 0; i != player.st().players.size(); ++i) {
				if (i) meta << ", ";
				meta << player.st().players[i].color;
			}
			meta << "]},\n";
			meta << "  \"map\": {\"tileset_index\": " << tileset_index << ", \"tileset_name\": \"" << json_escape(renderer.tileset_img.tileset_name) << "\", \"tile_width\": " << game_st.map_tile_width << ", \"tile_height\": " << game_st.map_tile_height << ", \"pixel_width\": " << map_pixel_width << ", \"pixel_height\": " << map_pixel_height << "},\n";
			meta << "  \"vision\": {\n";
			meta << "    \"vision_owner\": \"" << json_escape(vision.owner_label) << "\",\n";
			meta << "    \"vision_owner_slot\": ";
			if (vision.owner < 0) meta << "null";
			else meta << vision.owner;
			meta << ",\n";
			meta << "    \"fog_mode\": \"" << json_escape(vision.fog_mode) << "\",\n";
			meta << "    \"owner_bit_semantics\": \"cleared owner bit means visible/explored\",\n";
			meta << "    \"tile_counts\": {\"tile_count\": " << result.tile_counts.tile_count
				 << ", \"visible\": " << result.tile_counts.visible
				 << ", \"explored\": " << result.tile_counts.explored
				 << ", \"unexplored\": " << result.tile_counts.unexplored << "},\n";
			meta << "    \"classic_mask\": {\"explored_remap\": \"Tileset/" << json_escape(renderer.tileset_img.tileset_name)
				 << "/dark.pcx row 18\", \"unexplored_palette_index\": 0, \"edge_filter\": \"bilinear tile-center lighting\", \"applied_after\": \"terrain_draw\", \"applied_before\": \"sprite_draw\", \"enemy_sprite_mask\": \"current sight per pixel\", \"scenery_lighting\": true, \"logical_tile_pixel_counts\": true, \"fogged_explored_pixels\": "
				 << result.fog_explored_pixels << ", \"fogged_unexplored_pixels\": " << result.fog_unexplored_pixels << "}\n";
			meta << "  },\n";
			meta << "  \"render\": {\n";
			meta << "    \"png\": \"" << json_escape(out_png) << "\",\n";
			meta << "    \"png_bytes\": " << png_bytes.size() << ",\n";
			meta << "    \"png_hash_fnv1a64\": \"" << png_hash << "\",\n";
			meta << "    \"width\": " << renderer.screen_width << ",\n";
			meta << "    \"height\": " << renderer.screen_height << ",\n";
			meta << "    \"screen_pos\": [" << renderer.screen_pos.x << ", " << renderer.screen_pos.y << "],\n";
			meta << "    \"considered_sprite_count\": " << renderer.considered_sprite_count << ",\n";
			meta << "    \"drawn_sprite_count\": " << renderer.drawn_sprite_count << ",\n";
			meta << "    \"suppressed_non_visible_sprite_count\": " << renderer.suppressed_sprite_count << ",\n";
			meta << "    \"retained_explored_resource_sprite_count\": " << renderer.retained_explored_resource_sprite_count << ",\n";
			meta << "    \"drawn_image_count\": " << renderer.drawn_image_count << ",\n";
			meta << "    \"nonzero_palette_index_pixels\": " << nonzero_index_count << ",\n";
			meta << "    \"palette\": \"Tileset/" << json_escape(renderer.tileset_img.tileset_name) << ".wpe (alpha forced to 255)\",\n";
			meta << "    \"tileset_vx4_source\": \"Tileset/" << json_escape(renderer.tileset_img.tileset_name) << ".vx4ex (SC:R extended; classic .vx4 absent from CASC, see artifacts/render/asset_proof.json)\"\n";
			meta << "  },\n";
			{
				size_t ok_count = 0;
				size_t error_count = 0;
				size_t total_bytes = 0;
				for (const auto& rec : asset_load_records) {
					if (rec.status == "ok") {
						++ok_count;
						total_bytes += rec.bytes;
					} else {
						++error_count;
					}
				}
				meta << "  \"asset_load_trace_summary\": {\"record_count\": " << asset_load_records.size()
					 << ", \"ok_count\": " << ok_count << ", \"error_count\": " << error_count
					 << ", \"total_bytes\": " << total_bytes << "},\n";
			}
			meta << "  \"render_asset_records\": [\n";
			{
				// Full per-file records only for the render-only assets this
				// tool loaded beyond global_init (tileset, game PCX, optional SD atlas).
				std::vector<const AssetLoadRecord*> render_records;
				for (const auto& rec : asset_load_records) {
					if (rec.path.rfind("Tileset/", 0) == 0 || rec.path.rfind("game/", 0) == 0 || rec.path == "SD/mainSD.anim") {
						if (rec.path.size() > 4 && (rec.path.substr(rec.path.size() - 4) == ".vf4" || rec.path.substr(rec.path.size() - 4) == ".cv5")) continue;
						render_records.push_back(&rec);
					}
				}
				for (size_t i = 0; i != render_records.size(); ++i) {
					const auto& rec = *render_records[i];
					meta << "    {\"path\": \"" << json_escape(rec.path) << "\", \"status\": \"" << json_escape(rec.status)
						 << "\", \"bytes\": " << rec.bytes << ", \"hash_fnv1a64\": \"" << rec.hash_fnv1a64 << "\"}";
					if (i + 1 != render_records.size()) meta << ",";
					meta << "\n";
				}
			}
			meta << "  ]\n";
			meta << "}\n";
			write_text(out_png + ".render.json", meta.str());
			result.png_path = out_png;
			result.png_bytes = png_bytes.size();
			result.png_hash_fnv1a64 = png_hash;
			return result;
		};

		// Per-frame sim step, identical on every path (probe pattern,
		// openbw_headless_probe.cpp:2197-2210). execute_actions is idempotent
		// within a frame (actions.h:3559-3561), so the extra initial call
		// below matches the validated M1 sequence exactly.
		auto step_frame = [&]() {
			action_funcs.execute_actions(commands_bytes.data(), commands_bytes.data() + commands_bytes.size(), &replay_input);
			if (browser) browser->record_income(player.st(), player_specs);
			action_funcs.next_frame();
		};

		// Scrub snapshots (--serve only): in-memory copy_state at frame
		// boundaries divisible by --snapshot-interval, taken in passing while
		// simulating forward (gfxtest.cpp:83-102 precedent). Fails closed via
		// budget_exceeded_error when --snapshot-budget-mb would be exceeded
		// (explicit accounting instead of gfxtest's dlmalloc eviction hack).
		snapshot_store snaps;
		snaps.interval = snapshot_interval;
		snaps.budget_mb = snapshot_budget_mb;
		snaps.budget_bytes = snapshot_budget_mb * 1024ll * 1024ll;

		auto take_snapshot_if_due = [&]() {
			int frame = player.st().current_frame;
			if (frame % snaps.interval != 0) return;
			if (snaps.by_frame.count(frame)) return;
			snapshot_mem::net_bytes = 0;
			snapshot_mem::tracking = true;
			auto v = std::make_unique<saved_state>();
			v->st = bwgame::copy_state(player.st());
			v->action_st.reset(new bwgame::action_state(bwgame::copy_state(action_st, player.st(), v->st)));
			snaps.by_frame[frame] = std::move(v);
			snapshot_mem::tracking = false;
			long long bytes = snapshot_mem::net_bytes;
			// A browser can seek arbitrarily far into a recording. Gradually
			// widen checkpoint spacing, always retaining the initial state.
			while (browser && frame > 0 && snaps.total_bytes + bytes > snaps.budget_bytes) {
				if (snaps.interval > std::numeric_limits<int>::max() / 2) {
					snaps.by_frame.erase(frame);
					return;
				}
				snaps.interval *= 2;
				for (auto i = snaps.bytes_by_frame.begin(); i != snaps.bytes_by_frame.end();) {
					if (i->first % snaps.interval == 0) { ++i; continue; }
					snaps.by_frame.erase(i->first);
					snaps.total_bytes -= i->second;
					i = snaps.bytes_by_frame.erase(i);
				}
				if (frame % snaps.interval != 0) {
					snaps.by_frame.erase(frame);
					return;
				}
			}
			if (snaps.total_bytes + bytes > snaps.budget_bytes) {
				throw budget_exceeded_error(
					"snapshot budget exceeded: snapshot at frame " + std::to_string(frame) + " (" + std::to_string(bytes)
						+ " bytes) would raise the committed total " + std::to_string(snaps.total_bytes) + " to "
						+ std::to_string(snaps.total_bytes + bytes) + " bytes > budget " + std::to_string(snaps.budget_bytes)
						+ " bytes (--snapshot-budget-mb " + std::to_string(snaps.budget_mb) + ") -- fail closed",
					snaps.accounting_json(frame, bytes));
			}
			snaps.bytes_by_frame[frame] = bytes;
			snaps.total_bytes += bytes;
		};

		// Browser views and the index both apply frame-zero actions themselves.
		if (!browser) action_funcs.execute_actions(commands_bytes.data(), commands_bytes.data() + commands_bytes.size(), &replay_input);

		if (!serve) {
			// One-shot path: frames are sorted ascending; simulate forward
			// once, rendering each requested frame in passing (no re-sim from
			// 0 per frame, no snapshots needed).
			for (int target_frame : frames) {
				while (player.st().current_frame < target_frame) step_frame();
				auto result = render_at_current_frame(target_frame);
				std::cout << "rendered frame " << target_frame << " -> " << result.png_path << " (" << result.png_bytes << " bytes, sprites " << result.drawn_sprites << ", images " << result.drawn_images << ")\n";
			}
			return 0;
		}

		// --serve scrub mode: newline-delimited requests on stdin
		//   frame N   render frame N, respond with one JSON line (PNG path)
		//   stats     respond with exact snapshot accounting
		//   quit/exit stop (EOF also stops)
		// Backward scrubs restore the nearest snapshot <= N and re-simulate
		// forward (gfxtest.cpp:107-127 pattern; upper_bound-1 instead of
		// lower_bound-1 so an exact-frame snapshot is restored directly).
		// Malformed requests fail closed (respond, then exit nonzero).
		std::string line;
		std::string timeline_json;
		while (std::getline(std::cin, line)) {
			while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
			size_t start = line.find_first_not_of(" \t");
			if (start == std::string::npos) continue;
			line = line.substr(start);

			std::istringstream request(line);
			std::string verb;
			request >> verb;
			if (verb == "quit" || verb == "exit") break;
			if (browser && line == "wireframes") {
				bwgame::a_vector<uint8_t> bytes;
				loader(bytes, "unit/wirefram/wirefram.grp");
				const auto path = std::filesystem::path(out_template).parent_path() / "wireframes.grp";
				std::ofstream out(path, std::ios::binary);
				out.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
				out.close();
				if (!out) throw std::runtime_error("could not write replay selection wireframes");
				std::cout << R"({"ok":true,"event":"wireframes"})" << std::endl;
				continue;
			}
			if (browser && line == "scv-production") {
				auto initial = snaps.by_frame.find(0);
				auto& state = initial == snaps.by_frame.end() ? player.st() : initial->second->st;
				auto& inputs = initial == snaps.by_frame.end() ? action_st : *initial->second->action_st;
				std::cout << scv_production(state, inputs, player_specs, browser_last_frame,
					commands_bytes, replay_input) << std::endl;
				continue;
			}
			if (browser && line == "timeline") {
				if (timeline_json.empty()) {
					// A dedicated background reader usually starts at frame zero. Reuse its
					// initial checkpoint if a caller already advanced the interactive view.
					auto initial = snaps.by_frame.find(0);
					const auto& base = initial == snaps.by_frame.end() ? player.st() : initial->second->st;
					const auto& base_actions = initial == snaps.by_frame.end() ? action_st : *initial->second->action_st;
					if (base.current_frame != 0) throw std::runtime_error("timeline requires the initial replay state");
					auto sim = std::unique_ptr<bwgame::state>(new bwgame::state(bwgame::copy_state(base)));
					auto inputs = std::unique_ptr<bwgame::action_state>(new bwgame::action_state(bwgame::copy_state(base_actions, base, *sim)));
					browser_timeline index(*sim, *inputs, player_specs);
					for (;;) {
						index.execute_actions(commands_bytes.data(), commands_bytes.data() + commands_bytes.size(), &replay_input);
						index.sample();
						if (sim->current_frame == browser_last_frame) break;
						index.next_frame();
					}
					timeline_json = index.json(browser->unit_names);
				}
				std::cout << timeline_json << std::endl;
				continue;
			}
			if (verb == "stats") {
				std::cout << "{\"ok\": true, \"stats\": " << snaps.accounting_json(-1, 0) << "}" << std::endl;
				continue;
			}
			long long request_frame = -1;
			std::string extra;
			if (browser) {
				int x, y, w, h;
				int owner = -1, sample_step = 1;
				bool valid = verb == "view" && bool(request >> request_frame >> x >> y >> w >> h);
				if (valid && (request >> std::ws).peek() != std::char_traits<char>::eof()) {
					valid = bool(request >> owner) && (owner == -1 ||
					    std::any_of(player_specs.begin(), player_specs.end(), [&](const PlayerSpec& p) { return p.slot == owner; }));
				}
				if (valid && (request >> std::ws).peek() != std::char_traits<char>::eof())
					valid = bool(request >> sample_step) && !(request >> extra) && sample_step >= 1;
				if (!valid
				    || request_frame < 0 || request_frame > browser_last_frame || x < 0 || y < 0
				    || w < 1 || h < 1
				    || static_cast<size_t>(x) + w > map_pixel_width || static_cast<size_t>(y) + h > map_pixel_height) {
					std::cout << "{\"ok\":false,\"error\":\"frame or viewport outside the replay\"}" << std::endl;
					continue;
				}
				// Bound the transmitted bitmap independently of the requested world area.
				browser->sample_step = std::max({sample_step, 1 + (w - 1) / 2048, 1 + (h - 1) / 1600});
				renderer.screen_pos = {x, y};
				renderer.vision.owner = owner;
				renderer.vision.fog_mode = owner < 0 ? "none" : "classic-mask";
				renderer.screen_width = renderer.view_width = w;
				renderer.screen_height = renderer.view_height = h;
			} else if (verb != "frame" || !(request >> request_frame) || request_frame < 0 || (request >> extra)) {
				std::cout << "{\"ok\": false, \"error\": \"invalid_request\", \"line\": \"" << json_escape(line) << "\", \"expected\": \"frame N | stats | quit\"}" << std::endl;
				throw std::runtime_error("invalid serve request: " + line);
			}

			try {
				auto request_t0 = std::chrono::steady_clock::now();
				int restored_from = -1;
				double restore_ms = 0.0;
				if (!snaps.by_frame.empty()) {
					auto i = snaps.by_frame.upper_bound((int)request_frame);
					if (i != snaps.by_frame.begin()) {
						--i; // nearest snapshot <= request_frame
						if (player.st().current_frame > (int)request_frame || i->first > player.st().current_frame) {
							auto restore_t0 = std::chrono::steady_clock::now();
							player.st() = bwgame::copy_state(i->second->st);
							// Heap-materialized copy (see saved_state comment),
							// then member-wise move into the live action_state
							// (action_funcs holds a reference to it).
							std::unique_ptr<bwgame::action_state> restored(new bwgame::action_state(bwgame::copy_state(*i->second->action_st, i->second->st, player.st())));
							action_st = std::move(*restored);
							restored_from = i->first;
							restore_ms = ms_since(restore_t0);
						}
					}
				}
				if (player.st().current_frame > (int)request_frame) {
					std::cout << "{\"ok\": false, \"error\": \"no_snapshot_at_or_before_frame\", \"frame\": " << request_frame << ", \"current_frame\": " << player.st().current_frame << "}" << std::endl;
					throw std::runtime_error("no snapshot at or before frame " + std::to_string(request_frame) + " (simulation at frame " + std::to_string(player.st().current_frame) + ") -- fail closed");
				}

				int frames_simulated = (int)request_frame - player.st().current_frame;
				auto sim_t0 = std::chrono::steady_clock::now();
				while (player.st().current_frame < (int)request_frame) {
					take_snapshot_if_due();
					step_frame();
				}
				// The observer HUD samples after this frame's commands, as in the
				// qualified corpus. The cursor makes repeated views idempotent.
				if (browser) {
					action_funcs.execute_actions(commands_bytes.data(), commands_bytes.data() + commands_bytes.size(), &replay_input);
					browser->record_income(player.st(), player_specs);
				}
				double sim_ms = ms_since(sim_t0);

				auto result = render_at_current_frame((int)request_frame);
				if (browser) {
					browser->reply(out_template, renderer, player.st(), player_specs, action_st);
					continue;
				}

				std::ostringstream resp;
				resp << "{\"ok\": true, \"frame\": " << request_frame
					 << ", \"png\": \"" << json_escape(result.png_path) << "\""
					 << ", \"png_bytes\": " << result.png_bytes
					 << ", \"png_hash_fnv1a64\": \"" << result.png_hash_fnv1a64 << "\""
					 << ", \"drawn_sprite_count\": " << result.drawn_sprites
					 << ", \"drawn_image_count\": " << result.drawn_images
					 << ", \"restored_from_snapshot\": ";
				if (restored_from >= 0) resp << restored_from;
				else resp << "null";
				resp << ", \"frames_simulated\": " << frames_simulated
					 << ", \"snapshot_count\": " << snaps.bytes_by_frame.size()
					 << ", \"snapshot_total_bytes\": " << snaps.total_bytes
					 << ", \"timings_ms\": {\"restore\": " << restore_ms << ", \"sim\": " << sim_ms
					 << ", \"draw\": " << result.draw_ms << ", \"encode\": " << result.encode_ms
					 << ", \"total\": " << ms_since(request_t0) << "}}";
				std::cout << resp.str() << std::endl;
			} catch (const budget_exceeded_error& e) {
				std::cout << "{\"ok\": false, \"error\": \"snapshot_budget_exceeded\", \"frame\": " << request_frame << ", \"accounting\": " << e.accounting_json << "}" << std::endl;
				throw;
			}
		}
		return 0;
	} catch (const budget_exceeded_error& e) {
		// Fail closed with exact snapshot accounting + repro context.
		std::cerr << "{\"error\": \"" << json_escape(e.what())
			<< "\", \"accounting\": " << e.accounting_json
			<< ", \"repro\": {\"map_chk\": \"" << json_escape(map_chk)
			<< "\", \"commands_bin\": \"" << json_escape(commands_bin)
			<< "\", \"players\": \"" << json_escape(players_arg)
			<< "\", \"serve\": " << (serve ? "true" : "false")
			<< ", \"snapshot_interval\": " << snapshot_interval
			<< ", \"snapshot_budget_mb\": " << snapshot_budget_mb
			<< ", \"viewport\": \"" << json_escape(viewport_arg) << "\""
			<< ", \"vision_owner\": \"" << json_escape(vision.owner_label) << "\""
			<< ", \"fog_mode\": \"" << json_escape(vision.fog_mode) << "\""
			<< ", \"replay_unit_tag_delta\": ";
		if (has_replay_unit_tag_delta) std::cerr << replay_unit_tag_delta;
		else std::cerr << "null";
		std::cerr
			<< ", \"random_seed\": ";
		if (has_random_seed) std::cerr << random_seed;
		else std::cerr << "null";
		std::cerr
			<< ", \"random_seed_supplied\": " << (has_random_seed ? "true" : "false")
			<< ", \"creep_seed\": " << creep_seed << "}}\n";
		return 1;
	} catch (const std::exception& e) {
		// Fail closed with exact repro context.
		std::cerr << "{\"error\": \"" << json_escape(e.what())
			<< "\", \"repro\": {\"map_chk\": \"" << json_escape(map_chk)
			<< "\", \"commands_bin\": \"" << json_escape(commands_bin)
			<< "\", \"players\": \"" << json_escape(players_arg)
			<< "\", \"frames\": \"" << json_escape(frames_arg)
			<< "\", \"frame_range\": \"" << json_escape(frame_range_arg)
			<< "\", \"serve\": " << (serve ? "true" : "false")
			<< ", \"snapshot_interval\": " << snapshot_interval
			<< ", \"snapshot_budget_mb\": " << snapshot_budget_mb
			<< ", \"viewport\": \"" << json_escape(viewport_arg) << "\""
			<< ", \"vision_owner\": \"" << json_escape(vision.owner_label) << "\""
			<< ", \"fog_mode\": \"" << json_escape(vision.fog_mode) << "\""
			<< ", \"replay_unit_tag_delta\": ";
		if (has_replay_unit_tag_delta) std::cerr << replay_unit_tag_delta;
		else std::cerr << "null";
		std::cerr
			<< ", \"random_seed\": ";
		if (has_random_seed) std::cerr << random_seed;
		else std::cerr << "null";
		std::cerr
			<< ", \"random_seed_supplied\": " << (has_random_seed ? "true" : "false")
			<< ", \"creep_seed\": " << creep_seed << "}}\n";
		return 1;
	}
}
