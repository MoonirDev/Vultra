#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace vultra::launcher {

enum class Page { Dashboard = 0, Benchmark = 1, Library = 2, Settings = 3, About = 4 };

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

struct BenchSideView {
    bool executed = false;
    double median_wall_ms = 0.0;
    double gpu_ms = 0.0;
    double transfer_ms = 0.0;
    double compose_ms = 0.0;
    double fps = 0.0;
    std::string checksum;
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

    std::vector<LibraryItemView> library;

    bool multi_gpu_enabled = true;
    bool validation = false;
    bool vsync = true;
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
