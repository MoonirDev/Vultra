#include "launcher/addon_view.hpp"

#include <algorithm>

namespace vultra::launcher {

bool IsAddonPermissionGranted(const AddonGrantMap& grants, const std::string& addon_id,
                              const std::string& permission_id) {
    const auto addon = grants.find(addon_id);
    if (addon == grants.end()) return false;
    return std::find(addon->second.begin(), addon->second.end(), permission_id) !=
           addon->second.end();
}

bool SetAddonPermission(AddonGrantMap* grants, const std::string& addon_id,
                        const std::string& permission_id, bool granted) {
    if (grants == nullptr || addon_id.empty() || permission_id.empty()) return false;
    auto addon = grants->find(addon_id);
    if (granted) {
        if (addon == grants->end()) {
            (*grants)[addon_id] = {permission_id};
            return true;
        }
        if (std::find(addon->second.begin(), addon->second.end(), permission_id) !=
            addon->second.end()) {
            return false;
        }
        addon->second.push_back(permission_id);
        return true;
    }
    if (addon == grants->end()) return false;
    const auto found =
        std::find(addon->second.begin(), addon->second.end(), permission_id);
    if (found == addon->second.end()) return false;
    addon->second.erase(found);
    if (addon->second.empty()) grants->erase(addon);
    return true;
}

std::vector<AddonView> BuildAddonViews(
    const std::vector<vultra::addon::ScanEntry>& entries,
    const AddonGrantMap& grants) {
    std::vector<AddonView> views;
    views.reserve(entries.size());
    for (const auto& entry : entries) {
        AddonView view;
        view.valid = entry.ok;
        view.error = entry.error;
        view.directory = entry.directory.string();
        for (const auto& warning : entry.warnings) {
            // Internal scan detail; users see the "metadata only" statement on
            // the page itself.
            if (warning.find("permission enforcement disabled") != std::string::npos) {
                continue;
            }
            view.warnings.push_back(warning);
        }
        view.id = entry.manifest.id;
        view.name = entry.manifest.name;
        view.version = entry.manifest.version;
        view.kind = std::string(vultra::addon::AddonKindId(entry.manifest.kind));
        view.entry_point = entry.manifest.entry_point;
        view.description = entry.manifest.description;
        view.compatibility = entry.manifest.compatibility;
        view.capabilities = entry.manifest.capabilities;
        for (const auto permission : entry.manifest.permissions) {
            AddonPermissionView permission_view;
            permission_view.id = std::string(vultra::addon::PermissionId(permission));
            for (const auto& info : vultra::addon::Permissions()) {
                if (info.permission == permission) {
                    permission_view.description = std::string(info.description);
                    permission_view.risky = info.risky;
                    break;
                }
            }
            permission_view.granted = IsAddonPermissionGranted(
                grants, view.id, permission_view.id);
            if (!permission_view.granted) view.all_permissions_granted = false;
            view.permissions.push_back(std::move(permission_view));
        }
        view.runnable = view.valid && !view.entry_point.empty() &&
                        view.all_permissions_granted;
        views.push_back(std::move(view));
    }
    return views;
}

std::string AddonPermissionAction(const std::string& addon_id,
                                  const std::string& permission_id) {
    return addon_id + "|" + permission_id;
}

bool ParseAddonPermissionAction(const std::string& text, std::string* addon_id,
                                std::string* permission_id) {
    if (addon_id == nullptr || permission_id == nullptr) return false;
    const size_t separator = text.find('|');
    if (separator == std::string::npos || separator == 0 || separator + 1 >= text.size()) {
        return false;
    }
    *addon_id = text.substr(0, separator);
    *permission_id = text.substr(separator + 1);
    return true;
}

} // namespace vultra::launcher
