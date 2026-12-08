#pragma once

#include "launcher/model.hpp"

#include "vultra/core/config.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace vultra::launcher {

std::vector<LibraryItemView> BuildLibraryView(const config::ConfigStore& store);

// Creates and persists a profile for an executable selected by the user.
bool AddProfileFromExecutable(config::ConfigStore& store, const std::filesystem::path& executable,
                              std::string* profile_name, std::string* error);

// Creates a profile with an explicit display name. Used by library discovery.
bool AddProfileFromGame(config::ConfigStore& store, const std::string& name,
                        const std::filesystem::path& executable,
                        const std::string& notes, std::string* error);

// Launches the game unmodified (no injection in this build). Returns the PID.
bool LaunchProfile(const config::GameProfile& profile, uint32_t* process_id, std::string* error);

} // namespace vultra::launcher
