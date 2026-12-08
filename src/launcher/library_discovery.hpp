#pragma once

#include "vultra/core/config.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace vultra::launcher {

struct DiscoveredGame {
    std::string source = "steam";
    std::string app_id;
    std::string name;
    std::filesystem::path install_dir;
    std::filesystem::path executable;
};

struct LibraryDiscoveryResult {
    bool steam_found = false;
    std::filesystem::path steam_root;
    std::vector<std::filesystem::path> library_roots;
    std::vector<DiscoveredGame> games;
    std::vector<std::string> warnings;
    uint32_t manifest_count = 0;
    uint32_t apps_with_executable = 0;
    uint32_t shared_executable_count = 0;
};

// Parses a Steam root/libraryfolders.vdf and the appmanifest_*.acf files in
// every discovered library. Missing or malformed entries are warnings, never
// fatal. Does not modify anything.
LibraryDiscoveryResult DiscoverSteamLibrary(
    const std::filesystem::path& steam_root);

// Reads HKCU\Software\Valve\Steam\SteamPath (then the HKLM fallback) and calls
// DiscoverSteamLibrary. Returns steam_found=false when Steam is not installed.
LibraryDiscoveryResult DiscoverSteamLibraryFromRegistry();

struct ImportSummary {
    uint32_t imported = 0;
    uint32_t skipped = 0;
    std::vector<std::string> errors;
};

// Creates profiles for discovered games whose executable is not already in the
// store. Idempotent: re-running skips existing executables.
ImportSummary ImportDiscoveredGames(config::ConfigStore& store,
                                    const LibraryDiscoveryResult& discovery);

} // namespace vultra::launcher
