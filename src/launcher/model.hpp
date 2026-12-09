#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace vultra::launcher {

enum class Page {
    Dashboard = 0,
    Benchmark = 1,
    Library = 2,
    Settings = 3,
    About = 4,
    Addons = 5,
};

struct GpuView {
    uint32_t index = 0;
    std::string name;
    std::string vendor;
    std::string driver;
    std::string api_version;
    std::string pci;
    std::string group;
    std::string uuid;
    uint64_t memory_bytes = 0;
    bool usable = false;
    bool usable_known = false;
    bool participated = false;
    bool discrete = false;
    std::string queue_summary;
    std::vector<std::string> features;
};

struct WorkloadView {
    bool recorded = false;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t iterations = 0;
    uint32_t compute_passes = 0;
    uint32_t render_passes = 0;
    uint32_t render_layers = 0;
    uint32_t seed = 0;
};

struct FrameSampleView {
    double wall_ms = 0.0;
    double gpu_busy_ms = 0.0;
    double transfer_ms = 0.0;
    std::vector<double> per_gpu_ms;
};

struct BenchSideView {
    bool executed = false;
    double median_wall_ms = 0.0;
    double gpu_ms = 0.0;
    double transfer_ms = 0.0;
    double compose_ms = 0.0;
    double fps = 0.0;
    std::string checksum;
    std::vector<FrameSampleView> samples;
};

struct BenchView {
    std::string kind;
    std::string status;
    std::string message;
    bool success = false;
    bool distributed = false;
    bool distributed_validated = false;
    bool multi_gpu_requested = false;
    bool legacy_report = false;
    double speedup = 0.0;
    uint64_t mismatched_pixels = 0;
    BenchSideView single;
    BenchSideView multi;
    std::vector<double> weights;
    std::vector<std::string> tiles;
};

struct HostBridgeView {
    bool available = false;
    std::string timestamp;
    std::string source_name;
    std::string destination_name;
    uint32_t source_index = 0;
    uint32_t destination_index = 0;
    uint64_t bytes = 0;
    uint32_t iterations = 0;
    bool content_match = false;
    bool validation_enabled = false;
    double readback_ms = 0.0;
    double upload_ms = 0.0;
    double host_copy_ms = 0.0;
    double total_ms = 0.0;
    double mib_per_s = 0.0;
    std::string outcome;
    std::string error;
    std::string json_path;
};

struct HostMemoryBridgeView {
    bool available = false;
    std::string timestamp;
    std::string source_name;
    std::string destination_name;
    uint32_t source_index = 0;
    uint32_t destination_index = 0;
    uint64_t bytes = 0;
    uint32_t iterations = 0;
    uint32_t completed_iterations = 0;
    bool success = false;
    bool content_match = false;
    bool host_content_match = false;
    bool destination_content_match = false;
    bool validation_enabled = false;
    uint64_t host_alignment = 0;
    uint32_t source_memory_type = 0;
    uint32_t destination_memory_type = 0;
    double write_ms = 0.0;
    double read_ms = 0.0;
    double total_ms = 0.0;
    double mib_per_s = 0.0;
    std::string outcome;
    std::string error;
    std::string json_path;
};

struct BenchmarkSummaryView {
    bool available = false;
    std::string timestamp;
    std::string host;
    std::string cpu;
    std::string os;
    std::string json_path;
    std::string validation_note;
    std::string build;
    uint32_t schema = 0;
    bool all_valid = false;
    bool distributed_validated = false;
    bool multi_gpu_requested = false;
    bool legacy_report = false;
    WorkloadView workload;
    std::vector<GpuView> gpus;
    std::vector<BenchView> results;
};

struct ReportHistoryEntry {
    std::string path;
    std::string file_name;
    std::string timestamp;
    std::string host;
    std::string workload;
    std::string error;
    bool parse_ok = false;
    bool legacy = false;
    bool all_valid = false;
    bool selected = false;
};

struct AddonPermissionView {
    std::string id;
    std::string description;
    bool risky = false;
    bool granted = false;
};

struct AddonView {
    bool valid = false;
    std::string error;
    std::string directory;
    std::string id;
    std::string name;
    std::string version;
    std::string kind;
    std::string entry_point;
    std::string description;
    std::string compatibility;
    std::vector<AddonPermissionView> permissions;
    std::vector<std::string> capabilities;
    std::vector<std::string> warnings;
    bool all_permissions_granted = true;
    bool host_available = false;
    bool runnable = false;
};

struct AddonRunView {
    bool available = false;
    std::string addon_id;
    std::string addon_name;
    std::string response_json;
    std::string error;
    bool passed = false;
    bool loaded = false;
    bool timed_out = false;
    bool kill_on_close = false;
    int exit_code = 0;
    double duration_ms = 0.0;
};

struct LibraryItemView {
    std::string id;
    std::string name;
    std::string executable;
    std::string api;
    std::string strategy;
    bool multi_gpu = true;
    bool enabled = true;
};

struct ViewModel {
    Page page = Page::Dashboard;
    std::string status_message;
    bool status_is_error = false;

    bool busy = false;
    std::string busy_label;

    std::vector<GpuView> gpus;
    std::string gpu_note;

    std::vector<std::string> activity;
    BenchmarkSummaryView last_benchmark;
    std::vector<ReportHistoryEntry> report_history;
    HostBridgeView last_host_bridge;
    HostMemoryBridgeView last_host_memory_bridge;

    std::vector<LibraryItemView> library;

    std::vector<AddonView> addons;
    std::string addons_note;
    AddonRunView addon_run;
    bool addon_running = false;
    std::string addon_run_label;

    bool multi_gpu_enabled = true;
    bool validation = false;
    bool vsync = true;
    bool overlay_enabled = false;
    std::string rendering_mode = "auto";
    std::string data_directory;
    std::string config_path;
    std::string benchmark_note;
    std::string version;
    std::string build_info;

    void AddActivity(std::string line, size_t maximum = 12);
    void SetStatus(std::string text, bool is_error = false);
};

} // namespace vultra::launcher
