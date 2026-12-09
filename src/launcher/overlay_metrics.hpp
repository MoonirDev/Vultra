#pragma once

#include "launcher/model.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace vultra::launcher {

struct SystemMetrics {
    double cpu_percent = 0.0;
    bool cpu_valid = false;
    uint64_t system_total_bytes = 0;
    uint64_t system_available_bytes = 0;
    bool memory_valid = false;
};

struct FrameStats {
    size_t sample_count = 0;
    double average_ms = 0.0;
    double fps = 0.0;
    double low_1pct_ms = 0.0;
    double low_0_1pct_ms = 0.0;
    std::vector<double> samples;
};

FrameStats ComputeFrameStats(const BenchSideView& side);
double CpuPercentFromDeltas(uint64_t busy_ticks, uint64_t total_ticks);

struct OverlayGpuMetric {
    uint32_t index = 0;
    std::string name;
    bool discrete = false;
    double busy_percent = 0.0;
    bool busy_available = false;
    uint64_t memory_bytes = 0;
    double weight = 0.0;
    bool temperature_available = false;
    bool power_available = false;
};

struct OverlayMetrics {
    bool report_available = false;
    bool report_legacy = false;
    std::string report_timestamp;
    std::string report_status;
    std::string result_kind;
    std::string mode;
    bool distributed = false;
    bool validated = false;
    double gpu_ms = 0.0;
    double transfer_ms = 0.0;
    double compose_ms = 0.0;
    double speedup = 0.0;
    uint64_t mismatched_pixels = 0;
    FrameStats frames;
    std::vector<OverlayGpuMetric> gpus;
    SystemMetrics system;
};

// Composes the overlay from the last parsed benchmark. `prefer_multi` selects
// the distributed side when it executed; otherwise the single side is used.
OverlayMetrics BuildOverlayMetrics(const BenchmarkSummaryView& report,
                                   const SystemMetrics& system,
                                   bool prefer_multi = true);

std::string FormatOverlayBytes(uint64_t bytes);
std::string FormatOverlayPercent(double percent);

} // namespace vultra::launcher
