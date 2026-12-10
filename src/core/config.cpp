#include "vultra/core/config.hpp"
#include "vultra/core/json.hpp"
#include "vultra/core/logging.hpp"
#include "vultra/core/paths.hpp"
#include "vultra/core/platform.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

#ifdef _WIN32
#include <windows.h>
#endif

namespace vultra::config {
namespace {

json::Value StringArray(const std::vector<std::string>& values) {
    json::Value array = json::Value::Array{};
    for (const auto& value : values) array.Push(value);
    return array;
}

std::vector<std::string> ReadStringArray(const json::Value* value) {
    std::vector<std::string> result;
    if (!value) return result;
    for (const auto& item : value->AsArray()) {
        if (item.IsString()) result.push_back(item.AsString());
    }
    return result;
}

json::Value IntArray(const std::vector<int>& values) {
    json::Value array = json::Value::Array{};
    for (const int value : values) array.Push(value);
    return array;
}

// Device indices are untrusted input from a hand-editable JSON file. Ignore
// out-of-range/non-numeric entries instead of letting a bad config disable the
// launcher or pass nonsense to the child process.
std::vector<int> ReadIntArray(const json::Value* value) {
    std::vector<int> result;
    if (!value) return result;
    for (const auto& item : value->AsArray()) {
        if (!item.IsNumber()) continue;
        const double number = item.AsDouble(-1.0);
        if (!std::isfinite(number) || number < 0.0 || number > 1023.0) continue;
        if (std::floor(number) != number) continue;
        const int index = static_cast<int>(number);
        if (std::find(result.begin(), result.end(), index) != result.end()) continue;
        result.push_back(index);
        if (result.size() >= 32) break;
    }
    return result;
}

bool ReplaceFile(const std::filesystem::path& source, const std::filesystem::path& destination) {
    std::error_code ec;
#ifdef _WIN32
    if (MoveFileExW(source.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        return true;
    }
    ec = std::error_code(static_cast<int>(GetLastError()), std::system_category());
#else
    std::filesystem::rename(source, destination, ec);
#endif
    if (ec) {
        log::Write(log::Level::Warn, "config",
                   "atomic replace failed: " + platform::FormatWindowsError(static_cast<uint32_t>(ec.value())));
        std::filesystem::remove(source, ec);
        return false;
    }
    return true;
}

bool WriteJsonAtomically(const std::filesystem::path& path, const std::string& content, std::string* error) {
    const auto temp = path.parent_path() / (path.filename().wstring() + L".tmp");
    if (!platform::WriteTextFile(temp, content)) {
        if (error) *error = "failed to write " + temp.string();
        return false;
    }
    if (!ReplaceFile(temp, path)) {
        if (error) *error = "failed to replace " + path.string();
        return false;
    }
    return true;
}

bool IsReservedProfileStem(std::string_view stem) {
    std::string upper;
    upper.reserve(stem.size());
    for (const char c : stem) {
        upper += (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c;
    }
    if (upper == "CON" || upper == "PRN" || upper == "AUX" || upper == "NUL") return true;
    if (upper.size() == 4 && (upper.rfind("COM", 0) == 0 || upper.rfind("LPT", 0) == 0) && upper[3] >= '1' &&
        upper[3] <= '9') {
        return true;
    }
    return false;
}

// Profile IDs become file names. Use one canonical mapping for save and delete
// so a hand-edited id such as "../../x" can never escape the profiles folder.
// Unsafe ids get a stable hash suffix so two different ids cannot silently
// overwrite the same file; Windows device names are prefixed.
std::string SafeProfileFilename(std::string_view id) {
    bool already_safe = !id.empty();
    bool has_upper = false;
    std::string stem;
    stem.reserve(id.size() + 5);
    for (const char c : id) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_') {
            if (c >= 'A' && c <= 'Z') has_upper = true;
            stem += c;
        } else {
            already_safe = false;
            stem += '_';
        }
    }
    // NTFS is case-insensitive. A case-only difference must not map two
    // profiles onto the same file, so uppercase stems get the stable hash too.
    if (has_upper) already_safe = false;
    if (stem.empty()) {
        stem = "profile";
        already_safe = false;
    }
    if (!already_safe) {
        uint64_t hash = 1469598103934665603ull;
        for (const unsigned char c : id) {
            hash ^= c;
            hash *= 1099511628211ull;
        }
        char suffix[24];
        std::snprintf(suffix, sizeof(suffix), "-%016llx", static_cast<unsigned long long>(hash));
        stem += suffix;
    }
    if (IsReservedProfileStem(stem)) stem = "_" + stem;
    stem += ".json";
    return stem;
}

bool IsInsideDirectory(const std::filesystem::path& file, const std::filesystem::path& directory) {
    std::error_code ec;
    const auto canonical_dir = std::filesystem::weakly_canonical(directory, ec);
    if (ec) return false;
    const auto canonical_file = std::filesystem::weakly_canonical(file, ec);
    if (ec) return false;
    return canonical_file.parent_path() == canonical_dir;
}

} // namespace

std::string ToJson(const AppConfig& c) {
    json::Value root = json::Value::Object{};
    root.Set("version", c.version);
    root.Set("theme", c.theme);
    root.Set("telemetry", c.telemetry);
    root.Set("safe_mode", c.safe_mode);
    root.Set("overlay_enabled", c.overlay_enabled);
    root.Set("developer_mode", c.developer_mode);

    json::Value addon_permissions = json::Value::Object{};
    for (const auto& [id, permissions] : c.addon_permissions) {
        json::Value list = json::Value::Array{};
        for (const auto& permission : permissions) list.Push(permission);
        addon_permissions.Set(id, std::move(list));
    }
    root.Set("addon_permissions", std::move(addon_permissions));

    json::Value rendering = json::Value::Object{};
    rendering.Set("mode", c.rendering.mode);
    rendering.Set("strategy", c.rendering.strategy);
    rendering.Set("optimization_policy", c.rendering.optimization_policy);
    rendering.Set("multi_gpu", c.rendering.multi_gpu);
    rendering.Set("shader_optimization", c.rendering.shader_optimization);
    rendering.Set("transfer_compression", c.rendering.transfer_compression);
    rendering.Set("vsync", c.rendering.vsync);
    rendering.Set("primary_gpu", c.rendering.primary_gpu);
    rendering.Set("selected_gpus", IntArray(c.rendering.selected_gpus));
    rendering.Set("target_fps", c.rendering.target_fps);
    root.Set("rendering", std::move(rendering));

    json::Value benchmark = json::Value::Object{};
    benchmark.Set("width", c.benchmark.width);
    benchmark.Set("height", c.benchmark.height);
    benchmark.Set("iterations", c.benchmark.iterations);
    benchmark.Set("compute_passes", c.benchmark.compute_passes);
    benchmark.Set("render_passes", c.benchmark.render_passes);
    benchmark.Set("render_layers", c.benchmark.render_layers);
    benchmark.Set("validation", c.benchmark.validation);
    root.Set("benchmark", std::move(benchmark));

    return json::Serialize(root, true);
}

bool FromJson(const std::string& text, AppConfig* config, std::string* error) {
    if (!config) return false;
    const auto parsed = json::Parse(text, error);
    if (!parsed || !parsed->IsObject()) {
        if (error && error->empty()) *error = "configuration root must be an object";
        return false;
    }
    AppConfig c;
    if (const auto* v = parsed->Find("version")) c.version = v->AsInt(1);
    if (const auto* v = parsed->Find("theme")) c.theme = v->AsString("dark");
    if (c.theme != "dark" && c.theme != "light") c.theme = "dark";
    if (const auto* v = parsed->Find("telemetry")) c.telemetry = v->AsBool(false);
    if (const auto* v = parsed->Find("safe_mode")) c.safe_mode = v->AsBool(false);
    if (const auto* v = parsed->Find("overlay_enabled")) c.overlay_enabled = v->AsBool(false);
    if (const auto* v = parsed->Find("developer_mode")) c.developer_mode = v->AsBool(false);
    if (const auto* addons = parsed->Find("addon_permissions");
        addons && addons->IsObject()) {
        for (const auto& [id, value] : addons->AsObject()) {
            if (id.empty() || id.size() > 64 || !value.IsArray()) continue;
            std::vector<std::string> permissions;
            for (const auto& item : value.AsArray()) {
                if (!item.IsString()) continue;
                const std::string permission = item.AsString();
                if (permission.empty() || permission.size() > 64) continue;
                if (permissions.size() >= 32) break;
                if (std::find(permissions.begin(), permissions.end(), permission) ==
                    permissions.end()) {
                    permissions.push_back(permission);
                }
            }
            if (!permissions.empty()) {
                c.addon_permissions[id] = std::move(permissions);
            }
        }
    }

    if (const auto* r = parsed->Find("rendering"); r && r->IsObject()) {
        if (const auto* v = r->Find("mode")) c.rendering.mode = v->AsString("auto");
        if (const auto* v = r->Find("strategy")) c.rendering.strategy = v->AsString("auto");
        if (const auto* v = r->Find("optimization_policy")) c.rendering.optimization_policy = v->AsString("balanced");
        if (const auto* v = r->Find("multi_gpu")) c.rendering.multi_gpu = v->AsBool(true);
        if (const auto* v = r->Find("shader_optimization")) c.rendering.shader_optimization = v->AsBool(true);
        if (const auto* v = r->Find("transfer_compression")) c.rendering.transfer_compression = v->AsBool(true);
        if (const auto* v = r->Find("vsync")) c.rendering.vsync = v->AsBool(true);
        if (const auto* v = r->Find("primary_gpu")) c.rendering.primary_gpu = v->AsInt(-1);
        if (const auto* v = r->Find("selected_gpus")) c.rendering.selected_gpus = ReadIntArray(v);
        if (const auto* v = r->Find("target_fps")) c.rendering.target_fps = v->AsInt(0);
    }
    if (const auto* b = parsed->Find("benchmark"); b && b->IsObject()) {
        if (const auto* v = b->Find("width")) c.benchmark.width = std::clamp(v->AsUInt32(3840), 1u, 8192u);
        if (const auto* v = b->Find("height")) c.benchmark.height = std::clamp(v->AsUInt32(2160), 1u, 8192u);
        if (const auto* v = b->Find("iterations")) c.benchmark.iterations = std::clamp(v->AsUInt32(5), 1u, 100u);
        if (const auto* v = b->Find("compute_passes")) c.benchmark.compute_passes = std::clamp(v->AsUInt32(128), 1u, 100000u);
        if (const auto* v = b->Find("render_passes")) c.benchmark.render_passes = std::clamp(v->AsUInt32(32), 1u, 100000u);
        if (const auto* v = b->Find("render_layers")) c.benchmark.render_layers = std::clamp(v->AsUInt32(48), 1u, 4096u);
        if (const auto* v = b->Find("validation")) c.benchmark.validation = v->AsBool(false);
    }
    *config = std::move(c);
    return true;
}

std::string ToJson(const GameProfile& p) {
    json::Value root = json::Value::Object{};
    root.Set("version", 1);
    root.Set("id", p.id);
    root.Set("name", p.name);
    root.Set("executable", p.executable);
    root.Set("api", p.api);
    root.Set("strategy", p.strategy);
    root.Set("optimization_policy", p.optimization_policy);
    root.Set("notes", p.notes);
    root.Set("launch_arguments", StringArray(p.launch_arguments));
    root.Set("environment", StringArray(p.environment));
    root.Set("primary_gpu", p.primary_gpu);
    root.Set("multi_gpu", p.multi_gpu);
    root.Set("shader_optimization", p.shader_optimization);
    root.Set("enabled", p.enabled);
    return json::Serialize(root, true);
}

bool FromJson(const std::string& text, GameProfile* profile, std::string* error) {
    if (!profile) return false;
    const auto parsed = json::Parse(text, error);
    if (!parsed || !parsed->IsObject()) {
        if (error && error->empty()) *error = "profile root must be an object";
        return false;
    }
    GameProfile p;
    if (const auto* v = parsed->Find("id")) p.id = v->AsString();
    if (const auto* v = parsed->Find("name")) p.name = v->AsString();
    if (const auto* v = parsed->Find("executable")) p.executable = v->AsString();
    if (const auto* v = parsed->Find("api")) p.api = v->AsString("auto");
    if (const auto* v = parsed->Find("strategy")) p.strategy = v->AsString("auto");
    if (const auto* v = parsed->Find("optimization_policy")) p.optimization_policy = v->AsString("balanced");
    if (const auto* v = parsed->Find("notes")) p.notes = v->AsString();
    if (const auto* v = parsed->Find("launch_arguments")) p.launch_arguments = ReadStringArray(v);
    if (const auto* v = parsed->Find("environment")) p.environment = ReadStringArray(v);
    if (const auto* v = parsed->Find("primary_gpu")) p.primary_gpu = v->AsInt(-1);
    if (const auto* v = parsed->Find("multi_gpu")) p.multi_gpu = v->AsBool(true);
    if (const auto* v = parsed->Find("shader_optimization")) p.shader_optimization = v->AsBool(true);
    if (const auto* v = parsed->Find("enabled")) p.enabled = v->AsBool(true);
    if (p.id.empty()) {
        if (error) *error = "profile id is required";
        return false;
    }
    *profile = std::move(p);
    return true;
}

ConfigStore::ConfigStore(std::filesystem::path config_path, std::filesystem::path profiles_dir)
    : path_(config_path.empty() ? paths::ConfigFile() : std::move(config_path)),
      profiles_dir_(profiles_dir.empty() ? paths::ProfilesDir() : std::move(profiles_dir)) {}

bool ConfigStore::Load(std::string* error) {
    paths::EnsureLayout();
    if (!platform::FileExists(path_)) {
        config_ = AppConfig{};
        return true;
    }
    const auto content = platform::ReadTextFile(path_);
    if (!content) {
        if (error) *error = "unable to read " + path_.string();
        return false;
    }
    std::string parse_error;
    if (!FromJson(*content, &config_, &parse_error)) {
        if (error) *error = "invalid configuration: " + parse_error;
        return false;
    }
    log::Write(log::Level::Info, "config", "loaded " + path_.string());
    return true;
}

bool ConfigStore::Save(std::string* error) const {
    paths::EnsureLayout();
    return WriteJsonAtomically(path_, ToJson(config_), error);
}

bool ConfigStore::LoadProfiles(std::string* error) {
    profiles_.clear();
    std::error_code ec;
    std::filesystem::create_directories(profiles_dir_, ec);
    if (ec) {
        if (error) *error = "failed to create the profiles directory: " + ec.message();
        return false;
    }
    std::filesystem::directory_iterator iterator(profiles_dir_, ec);
    if (ec) {
        if (error) *error = "failed to enumerate profiles: " + ec.message();
        return false;
    }
    const std::filesystem::directory_iterator end;
    while (iterator != end) {
        const auto& entry = *iterator;
        std::error_code entry_error;
        if (entry.is_regular_file(entry_error) && !entry_error && entry.path().extension() == ".json") {
            const auto content = platform::ReadTextFile(entry.path());
            if (!content) {
                log::Write(log::Level::Warn, "config", "cannot read profile " + entry.path().string());
            } else {
                GameProfile profile;
                std::string parse_error;
                if (FromJson(*content, &profile, &parse_error)) {
                    profiles_.push_back(std::move(profile));
                } else {
                    log::Write(log::Level::Warn, "config",
                               "invalid profile " + entry.path().filename().string() + ": " + parse_error);
                }
            }
        }
        iterator.increment(ec);
        if (ec) {
            if (error) *error = "failed to enumerate profiles: " + ec.message();
            return false;
        }
    }
    std::sort(profiles_.begin(), profiles_.end(),
              [](const GameProfile& a, const GameProfile& b) { return a.name < b.name; });
    return true;
}

bool ConfigStore::SaveProfile(const GameProfile& profile, std::string* error) {
    if (profile.id.empty()) {
        if (error) *error = "profile id is required";
        return false;
    }
    std::error_code ec;
    std::filesystem::create_directories(profiles_dir_, ec);
    if (ec) {
        if (error) *error = "failed to create the profiles directory: " + ec.message();
        return false;
    }
    const auto file = profiles_dir_ / SafeProfileFilename(profile.id);
    if (!WriteJsonAtomically(file, ToJson(profile), error)) return false;

    const auto it = std::find_if(profiles_.begin(), profiles_.end(),
                                 [&](const GameProfile& p) { return p.id == profile.id; });
    if (it == profiles_.end()) {
        profiles_.push_back(profile);
    } else {
        *it = profile;
    }
    std::sort(profiles_.begin(), profiles_.end(),
              [](const GameProfile& a, const GameProfile& b) { return a.name < b.name; });
    return true;
}

bool ConfigStore::DeleteProfile(std::string_view id, std::string* error) {
    const auto it = std::find_if(profiles_.begin(), profiles_.end(),
                                 [&](const GameProfile& p) { return p.id == id; });
    if (it == profiles_.end()) {
        if (error) *error = "profile not found";
        return false;
    }
    const auto file = profiles_dir_ / SafeProfileFilename(it->id);
    if (!IsInsideDirectory(file, profiles_dir_)) {
        if (error) *error = "profile path is outside the profiles directory";
        return false;
    }
    std::error_code ec;
    std::filesystem::remove(file, ec);
    if (ec) {
        if (error) *error = "failed to delete profile file: " + ec.message();
        return false;
    }
    profiles_.erase(it);
    return true;
}

const GameProfile* ConfigStore::FindProfile(std::string_view id) const {
    for (const auto& profile : profiles_) {
        if (profile.id == id) return &profile;
    }
    return nullptr;
}

} // namespace vultra::config
