#pragma once

#include "launcher/model.hpp"

#include "vultra/addon/manifest.hpp"

#include <map>
#include <string>
#include <vector>

namespace vultra::launcher {

using AddonGrantMap = std::map<std::string, std::vector<std::string>>;

std::vector<AddonView> BuildAddonViews(
    const std::vector<vultra::addon::ScanEntry>& entries,
    const AddonGrantMap& grants);

bool IsAddonPermissionGranted(const AddonGrantMap& grants, const std::string& addon_id,
                              const std::string& permission_id);

// Returns whether the grant state changed. An empty permission list removes the
// addon entry from the map.
bool SetAddonPermission(AddonGrantMap* grants, const std::string& addon_id,
                        const std::string& permission_id, bool granted);

// Stable action encoding for the immediate-mode UI. Addon IDs and permission
// IDs are validated by the loader and never contain '|'.
std::string AddonPermissionAction(const std::string& addon_id,
                                  const std::string& permission_id);
bool ParseAddonPermissionAction(const std::string& text, std::string* addon_id,
                                std::string* permission_id);

} // namespace vultra::launcher
