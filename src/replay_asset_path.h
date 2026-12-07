#pragma once

#include <filesystem>
#include <stdexcept>
#include <string>

// CASC names are case-insensitive and the game's tables use both path separators.
inline std::filesystem::path replay_asset_path(std::string name) {
	for (char& c : name) {
		if (c == '\\') c = '/';
		else if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
	}
	const std::filesystem::path path(name);
	if (path.empty() || path.is_absolute()) throw std::runtime_error("invalid asset name: " + name);
	for (const auto& part : path) {
		if (part == "..") throw std::runtime_error("invalid asset name: " + name);
	}
	return path;
}
