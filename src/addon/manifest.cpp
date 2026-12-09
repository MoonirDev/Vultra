#include "vultra/addon/manifest.hpp"

#include "vultra/core/json.hpp"
#include "vultra/core/platform.hpp"
#include "vultra/core/version.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <set>

#ifdef _WIN32
#include <windows.h>
#endif

namespace vultra::addon {
namespace {

constexpr size_t kMaxIdLength = 64;
constexpr size_t kMaxNameLength = 128;
constexpr size_t kMaxVersionLength = 32;
constexpr size_t kMaxEntryPointLength = 240;
constexpr size_t kMaxDescriptionLength = 1024;
constexpr size_t kMaxCapabilityLength = 64;
constexpr size_t kMaxCapabilities = 64;
constexpr size_t kMaxPermissions = 32;

bool IsReparsePoint(const std::filesystem::path& path) {
#ifdef _WIN32
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES &&
           (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
    std::error_code ec;
    return std::filesystem::is_symlink(std::filesystem::symlink_status(path, ec));
#endif
}

bool IsLowerAlnum(char c) {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

bool HasControlCharacter(std::string_view text) {
    for (const char c : text) {
        const auto value = static_cast<unsigned char>(c);
        if (value < 0x20 || value == 0x7f) return true;
    }
    return false;
}

bool ValidId(std::string_view id) {
    if (id.size() < 3 || id.size() > kMaxIdLength) return false;
    if (!IsLowerAlnum(id.front()) || !IsLowerAlnum(id.back())) return false;
    for (const char c : id) {
        if (!IsLowerAlnum(c) && c != '.' && c != '_' && c != '-') return false;
    }
    return true;
}

bool ValidEntryPoint(std::string_view entry) {
    if (entry.empty() || entry.size() > kMaxEntryPointLength) return false;
    if (entry.front() == '/' || entry.front() == '\\') return false;
    if (entry.find(':') != std::string_view::npos) return false;
    size_t start = 0;
    for (size_t i = 0; i <= entry.size(); ++i) {
        if (i != entry.size() && entry[i] != '/' && entry[i] != '\\') continue;
        const std::string_view segment = entry.substr(start, i - start);
        if (segment.empty() || segment == "." || segment == "..") return false;
        start = i + 1;
    }
    return true;
}

bool ReadUInt32(const json::Value* value, uint32_t* out) {
    if (value == nullptr || out == nullptr || !value->IsNumber()) return false;
    const double number = value->AsDouble();
    if (!std::isfinite(number) || number < 0.0 ||
        number > static_cast<double>(std::numeric_limits<uint32_t>::max()) ||
        std::floor(number) != number) {
        return false;
    }
    *out = static_cast<uint32_t>(number);
    return true;
}

bool ReadString(const json::Value* value, std::string* out, size_t maximum) {
    if (value == nullptr || out == nullptr || !value->IsString()) return false;
    std::string text = value->AsString();
    if (text.empty() || text.size() > maximum || HasControlCharacter(text)) return false;
    *out = std::move(text);
    return true;
}

bool ReadStringArray(const json::Value* value, std::vector<std::string>* out,
                     size_t maximum_count, size_t maximum_length) {
    if (value == nullptr || out == nullptr || !value->IsArray()) return false;
    if (value->AsArray().size() > maximum_count) return false;
    std::vector<std::string> values;
    for (const auto& item : value->AsArray()) {
        if (!item.IsString()) return false;
        std::string text = item.AsString();
        if (text.empty() || text.size() > maximum_length || HasControlCharacter(text)) {
            return false;
        }
        values.push_back(std::move(text));
    }
    *out = std::move(values);
    return true;
}

} // namespace

const std::vector<PermissionInfo>& Permissions() {
    static const std::vector<PermissionInfo> permissions = {
        {Permission::TelemetryRead, "telemetry.read", "Read benchmark and overlay telemetry.", false},
        {Permission::ProfilesRead, "profiles.read", "Read local game profiles.", false},
        {Permission::SettingsWrite, "settings.write", "Write launcher preferences.", false},
        {Permission::FileSystemRead, "filesystem.read", "Read arbitrary local files.", true},
        {Permission::FileSystemWrite, "filesystem.write", "Write arbitrary local files.", true},
        {Permission::ProcessSpawn, "process.spawn", "Start external processes.", true},
        {Permission::NetworkAccess, "network.access", "Open network connections.", true},
        {Permission::GraphicsRuntime, "graphics.runtime", "Access the graphics runtime or captured resources.", true},
        {Permission::FrameCapture, "frame.capture", "Read rendered frames or swapchain contents.", true},
    };
    return permissions;
}

std::string_view PermissionId(Permission permission) {
    for (const auto& info : Permissions()) {
        if (info.permission == permission) return info.id;
    }
    return {};
}

std::optional<Permission> ParsePermission(std::string_view id) {
    for (const auto& info : Permissions()) {
        if (info.id == id) return info.permission;
    }
    return std::nullopt;
}

std::string_view AddonKindId(AddonKind kind) {
    switch (kind) {
    case AddonKind::RenderingBackend:
        return "rendering-backend";
    case AddonKind::Scheduler:
        return "scheduler";
    case AddonKind::ShaderPass:
        return "shader-pass";
    case AddonKind::Compression:
        return "compression";
    case AddonKind::Upscaler:
        return "upscaler";
    case AddonKind::FrameGeneration:
        return "frame-generation";
    case AddonKind::NeuralRendering:
        return "neural-rendering";
    case AddonKind::PerformanceMonitor:
        return "performance-monitor";
    case AddonKind::CompatibilityProfiles:
        return "compatibility-profiles";
    case AddonKind::LauncherIntegration:
        return "launcher-integration";
    case AddonKind::PostProcess:
        return "post-process";
    case AddonKind::Unknown:
        break;
    }
    return "unknown";
}

std::optional<AddonKind> ParseAddonKind(std::string_view id) {
    static const AddonKind kinds[] = {
        AddonKind::RenderingBackend,      AddonKind::Scheduler,
        AddonKind::ShaderPass,            AddonKind::Compression,
        AddonKind::Upscaler,              AddonKind::FrameGeneration,
        AddonKind::NeuralRendering,       AddonKind::PerformanceMonitor,
        AddonKind::CompatibilityProfiles, AddonKind::LauncherIntegration,
        AddonKind::PostProcess,
    };
    for (const auto kind : kinds) {
        if (AddonKindId(kind) == id) return kind;
    }
    return std::nullopt;
}

bool ParseVersion(std::string_view text, std::vector<uint32_t>* components) {
    if (components == nullptr || text.empty() || text.size() > kMaxVersionLength) {
        return false;
    }
    std::vector<uint32_t> result;
    size_t start = 0;
    while (start <= text.size()) {
        const size_t dot = text.find('.', start);
        const size_t end = dot == std::string_view::npos ? text.size() : dot;
        if (end == start) return false;
        uint64_t value = 0;
        for (size_t i = start; i < end; ++i) {
            const char c = text[i];
            if (c < '0' || c > '9') return false;
            value = value * 10 + static_cast<uint64_t>(c - '0');
            if (value > 999999) return false;
        }
        result.push_back(static_cast<uint32_t>(value));
        if (result.size() > 4) return false;
        if (dot == std::string_view::npos) break;
        start = dot + 1;
    }
    if (result.empty()) return false;
    *components = std::move(result);
    return true;
}

std::optional<int> CompareVersions(std::string_view left, std::string_view right) {
    std::vector<uint32_t> left_parts;
    std::vector<uint32_t> right_parts;
    if (!ParseVersion(left, &left_parts) || !ParseVersion(right, &right_parts)) {
        return std::nullopt;
    }
    const size_t count = std::max(left_parts.size(), right_parts.size());
    for (size_t i = 0; i < count; ++i) {
        const uint32_t a = i < left_parts.size() ? left_parts[i] : 0;
        const uint32_t b = i < right_parts.size() ? right_parts[i] : 0;
        if (a < b) return -1;
        if (a > b) return 1;
    }
    return 0;
}

LoadResult LoadManifest(std::string_view json_text, const LoadOptions& options) {
    LoadResult result;
    if (json_text.empty()) {
        result.error = "manifest is empty";
        return result;
    }
    if (json_text.size() > kMaxManifestBytes) {
        result.error = "manifest is larger than 256 KiB";
        return result;
    }

    std::string parse_error;
    const auto parsed = json::Parse(json_text, &parse_error);
    if (!parsed || !parsed->IsObject()) {
        result.error = "invalid manifest JSON: " + parse_error;
        return result;
    }

    Manifest manifest;
    if (!ReadUInt32(parsed->Find("schema_version"), &manifest.schema_version)) {
        result.error = "manifest is missing a numeric schema_version";
        return result;
    }
    if (manifest.schema_version != kManifestSchemaVersion) {
        result.error = "unsupported manifest schema_version " +
                       std::to_string(manifest.schema_version) + " (expected " +
                       std::to_string(kManifestSchemaVersion) + ")";
        return result;
    }
    if (!ReadUInt32(parsed->Find("sdk_api_version"), &manifest.sdk_api_version)) {
        result.error = "manifest is missing a numeric sdk_api_version";
        return result;
    }
    if (manifest.sdk_api_version != kSdkApiVersion) {
        result.error = "unsupported sdk_api_version " +
                       std::to_string(manifest.sdk_api_version) + " (host API " +
                       std::to_string(kSdkApiVersion) + ")";
        return result;
    }

    if (!ReadString(parsed->Find("id"), &manifest.id, kMaxIdLength) ||
        !ValidId(manifest.id)) {
        result.error = "manifest id is missing or invalid";
        return result;
    }
    if (!ReadString(parsed->Find("name"), &manifest.name, kMaxNameLength)) {
        result.error = "manifest name is missing or invalid";
        return result;
    }
    if (!ReadString(parsed->Find("version"), &manifest.version, kMaxVersionLength)) {
        result.error = "manifest version is missing or invalid";
        return result;
    }
    std::vector<uint32_t> addon_version;
    if (!ParseVersion(manifest.version, &addon_version)) {
        result.error = "manifest version must be dotted numeric";
        return result;
    }

    std::string kind_id;
    if (!ReadString(parsed->Find("kind"), &kind_id, 64)) {
        result.error = "manifest kind is missing or invalid";
        return result;
    }
    const auto kind = ParseAddonKind(kind_id);
    if (!kind || *kind == AddonKind::Unknown) {
        result.error = "unknown addon kind: " + kind_id;
        return result;
    }
    manifest.kind = *kind;

    const std::string host_version =
        options.host_version.empty() ? std::string(vultra::VersionString())
                                     : options.host_version;
    std::vector<uint32_t> host_parts;
    if (!ParseVersion(host_version, &host_parts)) {
        result.error = "host version is not dotted numeric: " + host_version;
        return result;
    }

    if (const auto* value = parsed->Find("min_host_version")) {
        if (!ReadString(value, &manifest.min_host_version, kMaxVersionLength)) {
            result.error = "min_host_version is invalid";
            return result;
        }
        std::vector<uint32_t> minimum;
        if (!ParseVersion(manifest.min_host_version, &minimum)) {
            result.error = "min_host_version must be dotted numeric";
            return result;
        }
    }
    if (const auto* value = parsed->Find("max_host_version")) {
        if (!ReadString(value, &manifest.max_host_version, kMaxVersionLength)) {
            result.error = "max_host_version is invalid";
            return result;
        }
        std::vector<uint32_t> maximum;
        if (!ParseVersion(manifest.max_host_version, &maximum)) {
            result.error = "max_host_version must be dotted numeric";
            return result;
        }
    }
    if (!manifest.min_host_version.empty() && !manifest.max_host_version.empty() &&
        *CompareVersions(manifest.min_host_version, manifest.max_host_version) > 0) {
        result.error = "min_host_version is newer than max_host_version";
        return result;
    }
    if (!manifest.min_host_version.empty()) {
        const int comparison = *CompareVersions(host_version, manifest.min_host_version);
        if (comparison < 0) {
            result.error = "host version " + host_version + " is older than min_host_version " +
                           manifest.min_host_version;
            return result;
        }
    }
    if (!manifest.max_host_version.empty()) {
        const int comparison = *CompareVersions(host_version, manifest.max_host_version);
        if (comparison > 0) {
            result.error = "host version " + host_version + " is newer than max_host_version " +
                           manifest.max_host_version;
            return result;
        }
    }

    if (const auto* value = parsed->Find("entry_point")) {
        if (!ReadString(value, &manifest.entry_point, kMaxEntryPointLength) ||
            !ValidEntryPoint(manifest.entry_point)) {
            result.error = "entry_point must be a relative path inside the addon directory";
            return result;
        }
        result.warnings.push_back(
            "entry_point is metadata only; native code is not loaded by this build");
    }
    if (const auto* value = parsed->Find("description")) {
        if (!ReadString(value, &manifest.description, kMaxDescriptionLength)) {
            result.error = "description is invalid";
            return result;
        }
    }
    if (const auto* value = parsed->Find("compatibility")) {
        if (!ReadString(value, &manifest.compatibility, kMaxNameLength)) {
            result.error = "compatibility is invalid";
            return result;
        }
    }
    if (const auto* value = parsed->Find("capabilities")) {
        if (!ReadStringArray(value, &manifest.capabilities, kMaxCapabilities,
                             kMaxCapabilityLength)) {
            result.error = "capabilities must be an array of short non-empty strings";
            return result;
        }
    }

    std::vector<std::string> permission_ids;
    if (const auto* value = parsed->Find("permissions")) {
        if (!ReadStringArray(value, &permission_ids, kMaxPermissions, 64)) {
            result.error = "permissions must be an array of permission ids";
            return result;
        }
    }
    std::set<Permission> seen_permissions;
    for (const auto& id : permission_ids) {
        const auto permission = ParsePermission(id);
        if (!permission) {
            result.error = "unknown permission: " + id;
            return result;
        }
        if (!seen_permissions.insert(*permission).second) {
            result.warnings.push_back("duplicate permission ignored: " + id);
            continue;
        }
        manifest.permissions.push_back(*permission);
    }

    if (options.enforce_permissions) {
        for (const auto permission : manifest.permissions) {
            const auto granted = std::find(options.granted_permissions.begin(),
                                           options.granted_permissions.end(), permission);
            if (granted == options.granted_permissions.end()) {
                result.error = "permission not granted: " +
                               std::string(PermissionId(permission));
                return result;
            }
            for (const auto& info : Permissions()) {
                if (info.permission == permission && info.risky) {
                    result.warnings.push_back("risky permission granted: " +
                                              std::string(info.id));
                }
            }
        }
    } else {
        result.warnings.push_back("permission enforcement disabled for metadata inspection");
        for (const auto permission : manifest.permissions) {
            for (const auto& info : Permissions()) {
                if (info.permission == permission && info.risky) {
                    result.warnings.push_back("manifest requests risky permission: " +
                                              std::string(info.id));
                }
            }
        }
    }

    result.ok = true;
    result.manifest = std::move(manifest);
    return result;
}

LoadResult LoadManifestFile(const std::filesystem::path& path,
                            const LoadOptions& options) {
    LoadResult result;
    std::error_code ec;
    if (IsReparsePoint(path)) {
        result.error = "addon manifest symlinks/reparse points are not accepted: " +
                       path.string();
        return result;
    }
    const auto status = std::filesystem::symlink_status(path, ec);
    if (ec || !std::filesystem::is_regular_file(status)) {
        result.error = "addon manifest is not a regular file: " + path.string();
        return result;
    }
    const uintmax_t size = std::filesystem::file_size(path, ec);
    if (ec) {
        result.error = "cannot read addon manifest size: " + path.string();
        return result;
    }
    if (size == 0 || size > kMaxManifestBytes) {
        result.error = "addon manifest size is invalid (must be 1..262144 bytes)";
        return result;
    }
    const auto text = platform::ReadTextFile(path);
    if (!text) {
        result.error = "cannot read addon manifest: " + path.string();
        return result;
    }
    return LoadManifest(*text, options);
}

std::vector<ScanEntry> ScanAddonDirectory(const std::filesystem::path& directory,
                                          const LoadOptions& options) {
    std::vector<ScanEntry> entries;
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(directory, ec);
    if (ec || !std::filesystem::is_directory(status) || std::filesystem::is_symlink(status)) {
        return entries;
    }

    std::vector<std::filesystem::path> addon_directories;
    for (std::filesystem::directory_iterator it(directory, ec), end; !ec && it != end;
         it.increment(ec)) {
        const auto entry_status = it->symlink_status(ec);
        if (ec) break;
        if (IsReparsePoint(it->path()) ||
            !std::filesystem::is_directory(entry_status)) {
            continue;
        }
        addon_directories.push_back(it->path());
    }
    std::sort(addon_directories.begin(), addon_directories.end());

    std::set<std::string> ids;
    for (const auto& addon_directory : addon_directories) {
        const auto manifest_path = addon_directory / "addon.json";
        const auto manifest_status = std::filesystem::symlink_status(manifest_path, ec);
        if (ec) {
            ec.clear();
            continue;
        }
        if (IsReparsePoint(manifest_path) ||
            !std::filesystem::is_regular_file(manifest_status)) {
            continue;
        }
        ScanEntry entry;
        entry.directory = addon_directory;
        LoadResult loaded = LoadManifestFile(manifest_path, options);
        entry.ok = loaded.ok;
        entry.error = loaded.error;
        entry.manifest = std::move(loaded.manifest);
        entry.warnings = std::move(loaded.warnings);
        if (entry.ok) {
            if (!ids.insert(entry.manifest.id).second) {
                entry.ok = false;
                entry.error = "duplicate addon id: " + entry.manifest.id;
            }
        }
        entries.push_back(std::move(entry));
    }
    return entries;
}

} // namespace vultra::addon
