#pragma once

#include <algorithm>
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
    // Launcher selection for child-process work (benchmarks/bridges).
    bool selected = false;
    std::string queue_summary;
    std::vector<std::string> features;
};

// Selection helpers are shared by the UI, the persisted config and the child
// process argument builder so the three cannot disagree about what "selected"
// means. Selection only ever contains usable devices.
inline std::vector<uint32_t> UsableGpuIndices(const std::vector<GpuView>& gpus) {
    std::vector<uint32_t> result;
    for (const auto& gpu : gpus) {
        if (gpu.usable_known && gpu.usable) result.push_back(gpu.index);
    }
    return result;
}

inline std::vector<uint32_t> SelectedGpuIndices(const std::vector<GpuView>& gpus) {
    std::vector<uint32_t> result;
    for (const auto& gpu : gpus) {
        if (gpu.usable_known && gpu.usable && gpu.selected) result.push_back(gpu.index);
    }
    return result;
}

// Empty requested list means automatic: every usable GPU. A list that matches
// no current usable device selects nothing rather than silently routing work
// to devices the user excluded; the UI then asks the user to select again.
inline void ApplyGpuSelection(const std::vector<int>& requested, std::vector<GpuView>* gpus) {
    if (gpus == nullptr) return;
    const bool automatic = requested.empty();
    for (auto& gpu : *gpus) {
        const bool listed =
            !automatic &&
            std::find(requested.begin(), requested.end(), static_cast<int>(gpu.index)) !=
                requested.end();
        gpu.selected = gpu.usable_known && gpu.usable && (automatic || listed);
    }
}

inline size_t SelectAllGpus(std::vector<GpuView>* gpus) {
    if (gpus == nullptr) return 0;
    size_t count = 0;
    for (auto& gpu : *gpus) {
        gpu.selected = gpu.usable_known && gpu.usable;
        if (gpu.selected) ++count;
    }
    return count;
}

// Selects only discrete GPUs. Returns false and leaves the previous selection
// intact when the machine exposes no usable discrete device.
inline bool SelectDiscreteGpus(std::vector<GpuView>* gpus) {
    if (gpus == nullptr) return false;
    const bool any_discrete = std::any_of(gpus->begin(), gpus->end(), [](const GpuView& gpu) {
        return gpu.usable_known && gpu.usable && gpu.discrete;
    });
    if (!any_discrete) return false;
    for (auto& gpu : *gpus) gpu.selected = gpu.usable_known && gpu.usable && gpu.discrete;
    return true;
}

// Refuses to deselect the last usable selected GPU so the launcher always has
// a valid child-process target. Returns false for unknown/unusable devices.
inline bool ToggleGpuSelection(uint32_t index, std::vector<GpuView>* gpus) {
    if (gpus == nullptr) return false;
    GpuView* target = nullptr;
    size_t selected_count = 0;
    for (auto& gpu : *gpus) {
        if (gpu.index == index) target = &gpu;
        if (gpu.usable_known && gpu.usable && gpu.selected) ++selected_count;
    }
    if (target == nullptr || !target->usable_known || !target->usable) return false;
    if (target->selected && selected_count <= 1) return false;
    target->selected = !target->selected;
    return true;
}

// Writes the live selection into the persisted config. Returns false and leaves
// the list untouched for legacy report data (usability unknown) or when no
// usable device is selected, so a stale report cannot clear real settings.
inline bool PersistGpuSelection(const std::vector<GpuView>& gpus, std::vector<int>* configured) {
    if (configured == nullptr) return false;
    const bool has_live_usability =
        std::any_of(gpus.begin(), gpus.end(), [](const GpuView& gpu) {
            return gpu.usable_known;
        });
    if (!has_live_usability) return false;
    const auto usable = UsableGpuIndices(gpus);
    const auto selected = SelectedGpuIndices(gpus);
    if (usable.empty() || selected.empty()) return false;
    // Keep "empty = every usable GPU" automatic behavior when nothing is
    // excluded, so a newly installed GPU is not silently left out.
    const bool all_usable =
        selected.size() == usable.size() &&
        std::equal(selected.begin(), selected.end(), usable.begin());
    configured->clear();
    if (!all_usable) {
        for (const uint32_t index : selected) {
            configured->push_back(static_cast<int>(index));
        }
    }
    return true;
}

struct GpuRunSelection {
    bool valid = true;
    std::string error;
    std::vector<uint32_t> gpus; // empty means "let the CLI auto-select"
    bool single_only = false;   // pass --single-only
};

inline std::vector<uint32_t> ConfiguredGpuList(const std::vector<int>& configured) {
    std::vector<uint32_t> result;
    for (const int index : configured) {
        if (index < 0 || index > 1023) continue;
        const auto value = static_cast<uint32_t>(index);
        if (std::find(result.begin(), result.end(), value) != result.end()) continue;
        result.push_back(value);
        if (result.size() >= 32) break;
    }
    return result;
}

// Child-process arguments must agree with the visible selection. With a live
// scan, only usable selected devices can run; without one, the persisted list
// is the fallback and an empty list keeps the CLI's automatic behavior.
inline GpuRunSelection BuildBenchmarkGpuSelection(const std::vector<GpuView>& gpus,
                                                  const std::vector<int>& configured,
                                                  bool multi_gpu_enabled) {
    GpuRunSelection result;
    const bool has_live_usability =
        std::any_of(gpus.begin(), gpus.end(), [](const GpuView& gpu) {
            return gpu.usable_known;
        });
    if (gpus.empty() || !has_live_usability) {
        // A legacy report fallback has no live selection state; use the
        // persisted list or let the CLI auto-select instead of blocking.
        result.gpus = ConfiguredGpuList(configured);
        result.single_only = !multi_gpu_enabled || result.gpus.size() == 1;
        return result;
    }
    result.gpus = SelectedGpuIndices(gpus);
    if (result.gpus.empty()) {
        result.valid = false;
        result.error = "Select at least one usable GPU before running a benchmark.";
        return result;
    }
    result.single_only = !multi_gpu_enabled || result.gpus.size() == 1;
    return result;
}

// The bridge probes operate on exactly two devices. More than two selected
// devices means the first two are used; fewer than two is an error.
inline GpuRunSelection BuildBridgeGpuSelection(const std::vector<GpuView>& gpus,
                                               const std::vector<int>& configured) {
    GpuRunSelection result;
    const bool has_live_usability =
        std::any_of(gpus.begin(), gpus.end(), [](const GpuView& gpu) {
            return gpu.usable_known;
        });
    if (has_live_usability) {
        // With live data, an empty/one-device selection must fail instead of
        // letting the CLI auto-select devices the user excluded.
        result.gpus = SelectedGpuIndices(gpus);
        if (result.gpus.size() < 2) {
            result.valid = false;
            result.error = "Select at least two usable GPUs for a bridge probe.";
            return result;
        }
        if (result.gpus.size() > 2) result.gpus.resize(2);
        return result;
    }
    result.gpus = ConfiguredGpuList(configured);
    if (!result.gpus.empty() && result.gpus.size() < 2) {
        result.valid = false;
        result.error = "Select at least two usable GPUs for a bridge probe.";
        return result;
    }
    if (result.gpus.size() > 2) result.gpus.resize(2);
    return result;
}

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
