#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace vultra::config {

struct BenchmarkPreferences {
    uint32_t width = 3840;
    uint32_t height = 2160;
    uint32_t iterations = 5;
    uint32_t compute_passes = 128;
    uint32_t render_passes = 32;
    uint32_t render_layers = 48;
    bool validation = false;
};

struct RenderingPreferences {
    std::string mode = "auto";            // native | auto | single | sfr | afr | rpd | safe
    std::string strategy = "auto";        // scheduler strategy
    std::string optimization_policy = "balanced"; // strict | balanced | aggressive | custom
    bool multi_gpu = true;
    bool shader_optimization = true;
    bool transfer_compression = true;
    bool vsync = true;
    int primary_gpu = -1;
    // Explicit device indices used by benchmark/bridge child processes.
    // Empty means "every usable GPU" so old configs keep their behavior.
    std::vector<int> selected_gpus;
    int target_fps = 0;
};

struct AppConfig {
    int version = 1;
    std::string theme = "dark"; // dark | light
    bool telemetry = false;
    bool safe_mode = false;
    bool overlay_enabled = false;
    bool developer_mode = false;
    // Addon id -> explicitly granted permission ids. The launcher only writes
    // strings here; addon code is not executed by this build.
    std::map<std::string, std::vector<std::string>> addon_permissions;
    RenderingPreferences rendering;
    BenchmarkPreferences benchmark;
};

struct GameProfile {
    std::string id;
    std::string name;
    std::string executable;
    std::string api = "auto";
    std::string strategy = "auto";
    std::string optimization_policy = "balanced";
    std::string notes;
    std::vector<std::string> launch_arguments;
    std::vector<std::string> environment;
    int primary_gpu = -1;
    bool multi_gpu = true;
    bool shader_optimization = true;
    bool enabled = true;
};

class ConfigStore {
public:
    explicit ConfigStore(std::filesystem::path config_path = {}, std::filesystem::path profiles_dir = {});

    bool Load(std::string* error = nullptr);
    bool Save(std::string* error = nullptr) const;
    bool LoadProfiles(std::string* error = nullptr);
    bool SaveProfile(const GameProfile& profile, std::string* error = nullptr);
    bool DeleteProfile(std::string_view id, std::string* error = nullptr);

    AppConfig& config() { return config_; }
    const AppConfig& config() const { return config_; }
    const std::vector<GameProfile>& profiles() const { return profiles_; }
    const GameProfile* FindProfile(std::string_view id) const;
    const std::filesystem::path& path() const { return path_; }

private:
    std::filesystem::path path_;
    std::filesystem::path profiles_dir_;
    AppConfig config_;
    std::vector<GameProfile> profiles_;
};

std::string ToJson(const AppConfig& config);
bool FromJson(const std::string& text, AppConfig* config, std::string* error = nullptr);
std::string ToJson(const GameProfile& profile);
bool FromJson(const std::string& text, GameProfile* profile, std::string* error = nullptr);

} // namespace vultra::config
