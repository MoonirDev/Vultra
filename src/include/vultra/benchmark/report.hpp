#pragma once

#include "vultra/core/json.hpp"
#include "vultra/gpu/gpu_info.hpp"
#include "vultra/scheduler/partition.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace vultra::bench {

struct GpuRunInfo {
    uint32_t index = 0;
    std::string name;
    std::string vendor;
    std::string driver;
    std::string api_version;
    std::string uuid;
    std::string pci;
    std::string device_group;
    uint64_t memory_bytes = 0;
    bool selected = false;     // matched the CLI --gpus filter (or all usable by default)
    bool usable = false;       // graphics+compute queue and timestamp requirements
    bool participated = false; // a logical device was created and work was submitted (not necessarily validated)
    bool discrete = false;
    std::string queue_summary;
    std::vector<std::string> features;
};

struct IterationSample {
    double wall_ms = 0.0;
    double gpu_busy_ms = 0.0;
    double transfer_ms = 0.0;
    std::vector<double> per_gpu_ms;
    uint64_t checksum = 0;
};

struct RunSide {
    std::string label;
    bool executed = false;
    std::vector<IterationSample> samples;
    double median_wall_ms = 0.0;
    double median_gpu_ms = 0.0;
    double median_transfer_ms = 0.0;
    double compose_ms = 0.0;
    uint64_t checksum = 0;

    double Fps() const { return median_wall_ms > 0.0 ? 1000.0 / median_wall_ms : 0.0; }
};

struct BenchmarkResult {
    std::string kind; // "compute" or "render"
    bool success = false;
    // validated | single-gpu-only | distributed-skipped | mismatch | failed | skipped
    std::string status = "not-run";
    std::string message;
    uint32_t width = 0;
    uint32_t height = 0;
    bool distributed = false;
    bool distributed_validated = false;
    RunSide single;
    RunSide multi;
    uint64_t mismatched_pixels = 0;
    double speedup = 0.0;
    std::vector<double> weights;
    std::vector<sched::Tile> tiles;
    std::vector<uint32_t> participating_gpus;
    std::string reference_gpu;

    // Opt-in render-benchmark scheduler integration (T-016a). The model runs
    // before distribution; `scheduler_skipped` means enforce mode selected the
    // single-GPU plan instead of the distributed one.
    bool scheduler_used = false;
    bool scheduler_selected_distributed = false;
    bool scheduler_skipped = false;
    double scheduler_single_ms = 0.0;
    double scheduler_distributed_ms = 0.0;
    double scheduler_improvement = 0.0;
    std::string scheduler_target;
    std::string scheduler_reason;
    uint32_t scheduler_primary_gpu = 0;
    std::vector<uint32_t> scheduler_gpu_indices;
    std::vector<double> scheduler_link_mib_s;
    std::vector<double> scheduler_latency_ms;

    json::Value ToJson() const;
    const RunSide& BestSide() const { return distributed ? multi : single; }
};

struct SuiteResult {
    std::string tool_version;
    std::string build;
    std::string timestamp_utc;
    std::string host_name;
    std::string cpu;
    std::string os;
    std::vector<GpuRunInfo> gpus;
    std::vector<BenchmarkResult> benchmarks;
    bool validation_requested = false; // CLI request
    bool validation_enabled = false;   // effective layer state
    std::string validation_note;

    // Workload identity. Recorded so a report can be reproduced without relying
    // on external notes; zero means "not applicable/unknown" for old reports.
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t iterations = 0;
    uint32_t compute_passes = 0;
    uint32_t render_passes = 0;
    uint32_t render_layers = 0;
    uint32_t seed = 0;
    bool multi_gpu_requested = false;

    // True only when every executed workload succeeded AND, when multi-GPU was
    // requested, distributed validation actually ran. A skipped distributed
    // path is not a validation success.
    bool distributed_validated() const;
    bool all_valid() const;
    const BenchmarkResult* Find(std::string_view kind) const;
    json::Value ToJson() const;
};

GpuRunInfo MakeGpuRunInfo(const gpu::GpuInfo& info, bool usable, bool selected);

// A distributed run is only a distributed validation when every calibrated GPU
// actually receives work and at least two GPUs participate. The scheduler
// deliberately returns one tile per row when rows < GPUs; callers must reject
// that case instead of marking a one-GPU run as distributed.
bool DistributedCoverageComplete(size_t calibrated_gpus, size_t participating_gpus);
std::string HostName();
std::string HostCpu();
std::string HostOs();
std::string UtcTimestamp();

} // namespace vultra::bench
