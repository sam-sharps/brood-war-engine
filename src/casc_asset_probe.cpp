#include "CascLib.h"
#include "replay_asset_path.h"

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

static std::string json_escape(const std::string& value) {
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

static void write_text(const std::string& path, const std::string& text) {
	std::ofstream out(path);
	if (!out) throw std::runtime_error("failed to write " + path);
	out << text;
}

struct RequiredPath {
	std::string path;
	std::string kind;
};

static std::vector<RequiredPath> required_paths() {
	std::vector<RequiredPath> out;
	// Paths loaded by OpenBW global_init (bwgame.h) -- the validated baseline set.
	for (const char* path : {
			"arr/units.dat",
			"arr/weapons.dat",
			"arr/upgrades.dat",
			"arr/techdata.dat",
			"arr/flingy.dat",
			"arr/sprites.dat",
			"arr/images.dat",
			"arr/orders.dat",
			"arr/images.tbl",
			"scripts/iscript.bin",
			"triggers/Melee.trg",
		}) {
		out.push_back({path, "static_openbw_global"});
	}
	// Tileset names exactly as OpenBW requests them (ui/ui.h load_tileset_image_data:188-189
	// and bwgame.h global_init tileset loads).
	const char* tilesets[] = {"badlands", "platform", "install", "AshWorld", "Jungle", "Desert", "Ice", "Twilight"};
	for (auto tileset : tilesets) {
		out.push_back({std::string("Tileset/") + tileset + ".vf4", "static_openbw_global"});
		out.push_back({std::string("Tileset/") + tileset + ".cv5", "static_openbw_global"});
	}
	// SD render-only assets needed by the faithful renderer (docs/renderer-plan.md M0):
	// ui/ui.h load_image_data (lines 120-182) loads game/t*.pcx;
	// ui/ui.h load_tileset_image_data (lines 184-273) loads per-tileset
	// .vr4/.vx4/.wpe/.grp plus dark.pcx and 7 light PCX ramps.
	for (const char* path : {
			"game/tunit.pcx",
			"game/tminimap.pcx",
			"game/tselect.pcx",
			"game/thpbar.pcx",
		}) {
		out.push_back({path, "static_render_sd"});
	}
	const char* light_pcx_names[] = {"ofire", "gfire", "bfire", "bexpl", "trans50", "red", "green"};
	for (auto tileset : tilesets) {
		out.push_back({std::string("Tileset/") + tileset + ".vr4", "static_render_sd"});
		out.push_back({std::string("Tileset/") + tileset + ".vx4", "static_render_sd"});
		// SC:R CASC drops classic .vx4 and ships the extended 32-bit format instead
		// (observed 2026-06-10: all 8 .vx4 paths -> CASC error 2, all 8 .vx4ex resolve).
		out.push_back({std::string("Tileset/") + tileset + ".vx4ex", "static_render_sd_vx4ex"});
		out.push_back({std::string("Tileset/") + tileset + ".wpe", "static_render_sd"});
		out.push_back({std::string("Tileset/") + tileset + ".grp", "static_render_sd"});
		out.push_back({std::string("Tileset/") + tileset + "/dark.pcx", "static_render_sd"});
		for (auto light : light_pcx_names) {
			out.push_back({std::string("Tileset/") + tileset + "/" + light + ".pcx", "static_render_sd"});
		}
	}
	// Remastered HD art candidates -- ASSESSMENT ONLY (renderer-plan M3 recon).
	// not_found_by_name here is informational, not a gate failure.
	for (const char* path : {
			"anim/main_000.anim",
			"anim/main_001.anim",
			"anim/main_228.anim",
			"anim/main_998.anim",
			"HD2/anim/main_000.anim",
			"SD/anim/main_000.anim",
			"SD/mainSD.anim",
			"anim/mainSD.anim",
			"TileSet/jungle.dds.vr4",
			"TileSet/jungle.dds.grp",
			"HD2/TileSet/jungle.dds.vr4",
		}) {
		out.push_back({path, "hd_anim_candidate_assessment"});
	}
	return out;
}

struct Result {
	std::string path;
	std::string kind;
	std::string status;
	ULONGLONG bytes = 0;
	DWORD error = 0;
};

static uint16_t read_le16(const std::vector<uint8_t>& data, size_t offset) {
	if (offset + 2 > data.size()) throw std::runtime_error("short little-endian uint16 read");
	return (uint16_t)data[offset] | ((uint16_t)data[offset + 1] << 8);
}

static std::vector<uint8_t> read_casc_file(HANDLE storage, const std::string& path) {
	HANDLE file = nullptr;
	if (!CascOpenFile(storage, path.c_str(), 0, CASC_OPEN_BY_NAME, &file)) {
		throw std::runtime_error("CascOpenFile failed for " + path + ": " + std::to_string(GetCascError()));
	}
	ULONGLONG size64 = 0;
	if (!CascGetFileSize64(file, &size64)) {
		DWORD error = GetCascError();
		CascCloseFile(file);
		throw std::runtime_error("CascGetFileSize64 failed for " + path + ": " + std::to_string(error));
	}
	if (size64 > 0xffffffffULL) {
		CascCloseFile(file);
		throw std::runtime_error("CASC file too large for probe: " + path);
	}
	std::vector<uint8_t> data((size_t)size64);
	DWORD read = 0;
	if (!data.empty() && !CascReadFile(file, data.data(), (DWORD)data.size(), &read)) {
		DWORD error = GetCascError();
		CascCloseFile(file);
		throw std::runtime_error("CascReadFile failed for " + path + ": " + std::to_string(error));
	}
	CascCloseFile(file);
	if (read != data.size()) throw std::runtime_error("short CASC read for " + path);
	return data;
}

static Result probe_casc_path(HANDLE storage, const std::string& path, const std::string& kind) {
	HANDLE file = nullptr;
	Result item;
	item.path = path;
	item.kind = kind;
	if (CascOpenFile(storage, path.c_str(), 0, CASC_OPEN_BY_NAME, &file)) {
		item.status = "found_by_name";
		CascGetFileSize64(file, &item.bytes);
		CascCloseFile(file);
	} else {
		item.status = "not_found_by_name";
		item.error = GetCascError();
	}
	return item;
}

static std::vector<std::string> parse_tbl_strings(const std::vector<uint8_t>& data) {
	std::vector<std::string> out;
	if (data.size() < 2) throw std::runtime_error("arr/images.tbl is too short");
	size_t count = read_le16(data, 0);
	size_t table_end = 2 + count * 2;
	if (table_end > data.size()) throw std::runtime_error("arr/images.tbl offset table exceeds file size");
	for (size_t i = 0; i != count; ++i) {
		size_t offset = read_le16(data, 2 + i * 2);
		if (offset >= data.size()) continue;
		std::string value;
		for (size_t pos = offset; pos != data.size() && data[pos] != 0; ++pos) {
			value.push_back((char)data[pos]);
		}
		out.push_back(std::move(value));
	}
	return out;
}

static std::vector<std::string> unit_paths_from_images_tbl(const std::vector<uint8_t>& data) {
	std::set<std::string> paths;
	for (const auto& value : parse_tbl_strings(data)) {
		if (value.empty()) continue;
		paths.insert("unit/" + value);
	}
	return std::vector<std::string>(paths.begin(), paths.end());
}

int main(int argc, char** argv) {
	std::string install = "/Applications/StarCraft";
	std::string out_path = "artifacts/casc/casc-probe.json";
	std::filesystem::path export_dir;
	for (int i = 1; i < argc; ++i) {
		std::string arg = argv[i];
		auto need_value = [&](const char* name) -> std::string {
			if (i + 1 >= argc) throw std::runtime_error(std::string(name) + " requires a value");
			return argv[++i];
		};
		if (arg == "--install") install = need_value("--install");
		else if (arg == "--out") out_path = need_value("--out");
		else if (arg == "--export-browser-assets") export_dir = need_value("--export-browser-assets");
		else throw std::runtime_error("unknown argument: " + arg);
	}

	HANDLE storage = nullptr;
	bool opened = CascOpenStorage(install.c_str(), 0, &storage);
	DWORD open_error = opened ? 0 : GetCascError();

	std::vector<Result> results;
	std::vector<std::string> image_table_unit_paths;
	size_t dynamic_found_count = 0;
	size_t dynamic_missing_count = 0;
	if (opened) {
		for (const auto& req : required_paths()) {
			Result item = probe_casc_path(storage, req.path, req.kind);
			results.push_back(item);
		}
		image_table_unit_paths = unit_paths_from_images_tbl(read_casc_file(storage, "arr/images.tbl"));
		for (const auto& path : image_table_unit_paths) {
			Result item = probe_casc_path(storage, path, "dynamic_unit_image_from_arr_images_tbl");
			if (item.status == "found_by_name") ++dynamic_found_count;
			else ++dynamic_missing_count;
			results.push_back(item);
		}
		if (!export_dir.empty()) {
			const std::string wireframes = "unit/wirefram/wirefram.grp";
			results.push_back(probe_casc_path(storage, wireframes, "browser_selection_art"));
			for (const auto& item : results) {
				if (item.kind == "hd_anim_candidate_assessment" || std::filesystem::path(item.path).extension() == ".vx4") continue;
				const auto dest = export_dir / replay_asset_path(item.path);
				auto bytes = read_casc_file(storage, item.path);
				std::filesystem::create_directories(dest.parent_path());
				std::ofstream file(dest, std::ios::binary);
				file.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
				file.close();
				if (!file) throw std::runtime_error("could not write asset " + dest.string());
			}
		}
		CascCloseStorage(storage);
	}

	std::ostringstream out;
	out << "{\n";
	out << "  \"schema_version\": \"casc_asset_probe.v0\",\n";
	out << "  \"notes\": [\n";
	out << "    \"static_render_sd: SD render assets for the faithful renderer (docs/renderer-plan.md M0); loaded by ui/ui.h load_image_data + load_tileset_image_data\",\n";
	out << "    \"SC:R CASC does not carry classic Tileset/<n>.vx4 (error 2); it ships extended Tileset/<n>.vx4ex (16x uint32 minitile refs per megatile) -- kind static_render_sd_vx4ex\",\n";
	out << "    \"hd_anim_candidate_assessment entries are M3 recon only; not_found_by_name there is informational\"\n";
	out << "  ],\n";
	out << "  \"install\": \"" << json_escape(install) << "\",\n";
	out << "  \"open_storage\": {\"status\": \"" << (opened ? "ok" : "error") << "\", \"error\": " << open_error << "},\n";
	out << "  \"image_table\": {\n";
	out << "    \"source_path\": \"arr/images.tbl\",\n";
	out << "    \"unit_path_count\": " << image_table_unit_paths.size() << ",\n";
	out << "    \"found_by_name_count\": " << dynamic_found_count << ",\n";
	out << "    \"not_found_by_name_count\": " << dynamic_missing_count << ",\n";
	out << "    \"sample_unit_paths\": [";
	for (size_t i = 0; i != image_table_unit_paths.size() && i != 20; ++i) {
		if (i) out << ", ";
		out << "\"" << json_escape(image_table_unit_paths[i]) << "\"";
	}
	out << "]\n";
	out << "  },\n";
	out << "  \"kinds_summary\": {\n";
	{
		std::vector<std::string> kind_order;
		std::map<std::string, std::pair<size_t, size_t>> by_kind; // kind -> (found, missing)
		for (const auto& item : results) {
			if (!by_kind.count(item.kind)) kind_order.push_back(item.kind);
			auto& entry = by_kind[item.kind];
			if (item.status == "found_by_name") ++entry.first;
			else ++entry.second;
		}
		for (size_t i = 0; i != kind_order.size(); ++i) {
			const auto& kind = kind_order[i];
			const auto& entry = by_kind[kind];
			out << "    \"" << json_escape(kind) << "\": {\"found_by_name\": " << entry.first
				<< ", \"not_found_by_name\": " << entry.second << "}";
			if (i + 1 != kind_order.size()) out << ",";
			out << "\n";
		}
	}
	out << "  },\n";
	out << "  \"requirements\": [\n";
	for (size_t i = 0; i != results.size(); ++i) {
		const auto& item = results[i];
		out << "    {\"path\": \"" << json_escape(item.path) << "\", \"status\": \"" << item.status
			<< "\", \"kind\": \"" << json_escape(item.kind) << "\", \"bytes\": " << item.bytes << ", \"error\": " << item.error << "}";
		if (i + 1 != results.size()) out << ",";
		out << "\n";
	}
	out << "  ]\n";
	out << "}\n";
	write_text(out_path, out.str());
	std::cout << "wrote " << out_path << "\n";
	return opened ? 0 : 2;
}
