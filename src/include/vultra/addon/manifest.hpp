#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Addon metadata only. This module never loads a DLL, starts a process,
// attaches to a game or writes files. Native addon code is untrusted and is not
// executed by this milestone.
namespace vultra::addon {

constexpr uint32_t kManifestSchemaVersion = 1;
constexpr uint32_t kSdkApiVersion = 1;
constexpr size_t kMaxManifestBytes = 256 * 1024;

enum class Permission {
    TelemetryRead,
    ProfilesRead,
    SettingsWrite,
    FileSystemRead,
    FileSystemWrite,
    ProcessSpawn,
    NetworkAccess,
    GraphicsRuntime,
    FrameCapture,
};

struct PermissionInfo {
    Permission permission;
    std::string_view id;
    std::string_view description;
    bool risky;
};

const std::vector<PermissionInfo>& Permissions();
std::string_view PermissionId(Permission permission);
std::optional<Permission> ParsePermission(std::string_view id);

enum class AddonKind {
    Unknown,
    RenderingBackend,
    Scheduler,
    ShaderPass,
    Compression,
    Upscaler,
    FrameGeneration,
    NeuralRendering,
    PerformanceMonitor,
    CompatibilityProfiles,
    LauncherIntegration,
    PostProcess,
};

std::string_view AddonKindId(AddonKind kind);
std::optional<AddonKind> ParseAddonKind(std::string_view id);

// Dotted numeric versions (for example 1, 1.2 or 1.2.3.4). Prerelease labels
// are deliberately rejected so comparisons stay deterministic.
bool ParseVersion(std::string_view text, std::vector<uint32_t>* components);
std::optional<int> CompareVersions(std::string_view left, std::string_view right);

struct Manifest {
    uint32_t schema_version = 0;
    std::string id;
    std::string name;
    std::string version;
    uint32_t sdk_api_version = 0;
    AddonKind kind = AddonKind::Unknown;
    std::string entry_point; // metadata only; never loaded by this module
    std::string min_host_version;
    std::string max_host_version;
    std::string description;
    std::string compatibility;
    std::vector<Permission> permissions;
    std::vector<std::string> capabilities;
};

struct LoadOptions {
    // Fail closed: no permission is granted unless the host explicitly lists
    // it here. The launcher will eventually present these to the user.
    std::vector<Permission> granted_permissions;
    // Empty means the current Vultra version (0.1.0 in this build).
    std::string host_version;
    // Metadata-only UI scans set this false to display requested permissions
    // without treating ungranted permissions as a malformed manifest. Execute
    // paths must keep the default (true).
    bool enforce_permissions = true;
};

struct LoadResult {
    bool ok = false;
    Manifest manifest;
    std::string error;
    std::vector<std::string> warnings;
};

LoadResult LoadManifest(std::string_view json_text, const LoadOptions& options = {});
LoadResult LoadManifestFile(const std::filesystem::path& path,
                            const LoadOptions& options = {});

struct ScanEntry {
    std::filesystem::path directory;
    bool ok = false;
    Manifest manifest;
    std::string error;
    std::vector<std::string> warnings;
};

// Scans immediate subdirectories of `directory`, expecting `<addon>/addon.json`.
// Symlinks/reparse points and directories without a manifest are skipped.
// Nothing is executed.
std::vector<ScanEntry> ScanAddonDirectory(const std::filesystem::path& directory,
                                          const LoadOptions& options = {});

} // namespace vultra::addon
