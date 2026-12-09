#include "launcher/overlay_metrics.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>

namespace vultra::launcher {
namespace {

double Average(const std::vector<double>& values, size_t count) {
    if (values.empty() || count == 0) return 0.0;
    count = std::min(count, values.size());
    double sum = 0.0;
    for (size_t i = 0; i < count; ++i) sum += values[i];
    return sum / static_cast<double>(count);
}

} // namespace

FrameStats ComputeFrameStats(const BenchSideView& side) {
    FrameStats stats;
    for (const auto& sample : side.samples) {
        if (!std::isfinite(sample.wall_ms) || sample.wall_ms <= 0.0) continue;
        stats.samples.push_back(sample.wall_ms);
    }
    if (stats.samples.empty()) return stats;
    stats.sample_count = stats.samples.size();
    stats.average_ms = Average(stats.samples, stats.samples.size());
    if (stats.average_ms > 0.0) stats.fps = 1000.0 / stats.average_ms;

    std::vector<double> sorted = stats.samples;
    std::sort(sorted.begin(), sorted.end(), std::greater<>());
    const size_t count_1pct = std::max<size_t>(
        1, static_cast<size_t>(std::ceil(static_cast<double>(sorted.size()) * 0.01)));
    const size_t count_01pct = std::max<size_t>(
        1, static_cast<size_t>(std::ceil(static_cast<double>(sorted.size()) * 0.001)));
    stats.low_1pct_ms = Average(sorted, count_1pct);
    stats.low_0_1pct_ms = Average(sorted, count_01pct);
    return stats;
}

double CpuPercentFromDeltas(uint64_t busy_ticks, uint64_t total_ticks) {
    if (total_ticks == 0) return 0.0;
    const uint64_t busy = std::min(busy_ticks, total_ticks);
    return std::clamp(100.0 * static_cast<double>(busy) / static_cast<double>(total_ticks),
                      0.0, 100.0);
}

OverlayMetrics BuildOverlayMetrics(const BenchmarkSummaryView& report,
                                   const SystemMetrics& system, bool prefer_multi) {
    OverlayMetrics metrics;
    metrics.system = system;
    metrics.report_available = report.available;
    metrics.report_legacy = report.legacy_report;
    metrics.report_timestamp = report.timestamp;
    if (!report.available || report.results.empty()) return metrics;

    const BenchView* result = nullptr;
    for (const auto& candidate : report.results) {
        if (candidate.kind == "render") {
            result = &candidate;
            break;
        }
        if (result == nullptr) result = &candidate;
    }
    if (result == nullptr) return metrics;

    const bool prefer_multi_side = prefer_multi && result->multi.executed;
    const BenchSideView& side =
        prefer_multi_side ? result->multi
                          : (result->single.executed ? result->single : result->multi);
    const bool multi_side =
        prefer_multi_side || (!result->single.executed && result->multi.executed);
    metrics.result_kind = result->kind;
    metrics.report_status = side.executed ? result->status : "not executed";
    metrics.mode = multi_side ? "distributed" : "single GPU";
    metrics.distributed = multi_side;
    metrics.validated = result->success && report.all_valid &&
                        (!multi_side || result->distributed_validated);
    metrics.gpu_ms = side.gpu_ms;
    metrics.transfer_ms = side.transfer_ms;
    metrics.compose_ms = side.compose_ms;
    metrics.speedup = result->speedup;
    metrics.mismatched_pixels = result->mismatched_pixels;
    metrics.frames = ComputeFrameStats(side);

    std::vector<const GpuView*> participating;
    for (const auto& gpu : report.gpus) {
        if (gpu.participated) participating.push_back(&gpu);
    }

    for (size_t slot = 0; slot < participating.size(); ++slot) {
        const GpuView& gpu = *participating[slot];
        OverlayGpuMetric row;
        row.index = gpu.index;
        row.name = gpu.name;
        row.discrete = gpu.discrete;
        row.memory_bytes = gpu.memory_bytes;
        row.temperature_available = false;
        row.power_available = false;
        if (!metrics.frames.samples.empty()) {
            double busy_sum = 0.0;
            size_t busy_count = 0;
            for (const auto& sample : side.samples) {
                if (!std::isfinite(sample.wall_ms) || sample.wall_ms <= 0.0) continue;
                if (slot >= sample.per_gpu_ms.size()) continue;
                const double busy = std::clamp(sample.per_gpu_ms[slot] / sample.wall_ms, 0.0, 1.0);
                busy_sum += busy;
                ++busy_count;
            }
            if (busy_count > 0) {
                row.busy_percent = 100.0 * busy_sum / static_cast<double>(busy_count);
                row.busy_available = true;
            }
        }
        if (multi_side && slot < result->weights.size()) {
            row.weight = result->weights[slot];
        } else if (!multi_side && slot == 0) {
            row.weight = 1.0;
        }
        metrics.gpus.push_back(std::move(row));
    }
    return metrics;
}

std::string FormatOverlayBytes(uint64_t bytes) {
    const double value = static_cast<double>(bytes);
    char buffer[64] = {};
    if (bytes >= 1024ull * 1024ull * 1024ull) {
        std::snprintf(buffer, sizeof(buffer), "%.1f GiB", value / (1024.0 * 1024.0 * 1024.0));
    } else if (bytes >= 1024ull * 1024ull) {
        std::snprintf(buffer, sizeof(buffer), "%.1f MiB", value / (1024.0 * 1024.0));
    } else if (bytes >= 1024ull) {
        std::snprintf(buffer, sizeof(buffer), "%.1f KiB", value / 1024.0);
    } else {
        std::snprintf(buffer, sizeof(buffer), "%llu B", static_cast<unsigned long long>(bytes));
    }
    return buffer;
}

std::string FormatOverlayPercent(double percent) {
    char buffer[32] = {};
    std::snprintf(buffer, sizeof(buffer), "%.1f%%", percent);
    return buffer;
}

} // namespace vultra::launcher
