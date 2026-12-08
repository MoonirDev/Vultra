#include "vultra/scheduler/cost_model.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

namespace vultra::sched {
namespace {

struct TargetPolicy {
    double transfer_scale = 1.0;
    double sync_scale = 1.0;
    double minimum_gain = 0.03;
};

TargetPolicy PolicyFor(Target target) {
    switch (target) {
        case Target::MaxFps:
            return {0.75, 1.0, 0.01};
        case Target::LowestLatency:
            return {2.0, 1.5, 0.10};
        case Target::LowPower:
            return {1.0, 1.0, 0.25};
        case Target::MaxUtilization:
            return {0.5, 0.5, 0.0};
        case Target::Balanced:
        default:
            return {1.0, 1.0, 0.03};
    }
}

double PerRowLinkMs(const GpuCalibration& gpu, double output_mib_per_row) {
    if (gpu.link_mib_per_s <= 0.0) return 0.0;
    if (output_mib_per_row <= 0.0) return 0.0;
    return output_mib_per_row / gpu.link_mib_per_s * 1000.0;
}

double LinkMs(const GpuCalibration& gpu, double output_mib_per_row,
              double rows) {
    if (gpu.link_mib_per_s <= 0.0) return 0.0;
    if (output_mib_per_row <= 0.0) return gpu.link_latency_ms;
    return rows * PerRowLinkMs(gpu, output_mib_per_row) +
           gpu.link_latency_ms;
}

double SyncMs(const FrameWorkload& workload, double scale) {
    return std::max(0.0, workload.sync_ms) * scale;
}

std::string Percent(double fraction) {
    char text[64] = {};
    std::snprintf(text, sizeof(text), "%.1f%%", fraction * 100.0);
    return text;
}

std::string Millis(double value) {
    char text[64] = {};
    std::snprintf(text, sizeof(text), "%.3f ms", value);
    return text;
}

} // namespace

const char* TargetName(Target target) {
    switch (target) {
        case Target::MaxFps:
            return "max-fps";
        case Target::LowestLatency:
            return "lowest-latency";
        case Target::LowPower:
            return "low-power";
        case Target::MaxUtilization:
            return "max-utilization";
        case Target::Balanced:
        default:
            return "balanced";
    }
}

bool ParseTarget(const std::string& text, Target* target) {
    if (target == nullptr) return false;
    if (text == "balanced") {
        *target = Target::Balanced;
        return true;
    }
    if (text == "max-fps") {
        *target = Target::MaxFps;
        return true;
    }
    if (text == "lowest-latency") {
        *target = Target::LowestLatency;
        return true;
    }
    if (text == "low-power") {
        *target = Target::LowPower;
        return true;
    }
    if (text == "max-utilization") {
        *target = Target::MaxUtilization;
        return true;
    }
    return false;
}

std::vector<double> TransferAwareWeights(std::span<const GpuCalibration> gpus,
                                         const FrameWorkload& workload) {
    std::vector<double> weights(gpus.size(), 0.0);
    if (gpus.empty() || workload.work_units_per_row <= 0.0) return {};

    double sum = 0.0;
    for (size_t i = 0; i < gpus.size(); ++i) {
        const GpuCalibration& gpu = gpus[i];
        if (!std::isfinite(gpu.compute_units_per_ms) ||
            gpu.compute_units_per_ms <= 0.0) {
            continue;
        }
        const double compute_ms =
            workload.work_units_per_row / gpu.compute_units_per_ms;
        const double transfer_ms =
            PerRowLinkMs(gpu, workload.output_mib_per_row);
        const double cost = compute_ms + transfer_ms;
        if (!std::isfinite(cost) || cost <= 0.0) continue;
        weights[i] = 1.0 / cost;
        sum += weights[i];
    }
    if (sum <= 0.0) return {};
    for (double& weight : weights) weight /= sum;
    return weights;
}

ScheduleEvaluation EvaluateSchedule(std::span<const GpuCalibration> gpus,
                                    const FrameWorkload& workload,
                                    const CostModelConfig& config) {
    ScheduleEvaluation result;
    result.target = config.target;
    const TargetPolicy policy = PolicyFor(config.target);

    if (gpus.empty()) {
        result.error = "no GPU calibration supplied";
        return result;
    }
    if (workload.total_rows == 0) {
        result.error = "total_rows must be greater than zero";
        return result;
    }
    if (!(workload.work_units_per_row > 0.0) ||
        !std::isfinite(workload.work_units_per_row)) {
        result.error = "work_units_per_row must be positive";
        return result;
    }
    if (!std::isfinite(workload.output_mib_per_row) ||
        workload.output_mib_per_row < 0.0) {
        result.error = "output_mib_per_row must be finite and non-negative";
        return result;
    }
    if (!std::isfinite(workload.sync_ms) || workload.sync_ms < 0.0 ||
        !std::isfinite(workload.compose_ms) || workload.compose_ms < 0.0) {
        result.error = "sync/compose costs must be finite and non-negative";
        return result;
    }
    for (size_t i = 0; i < gpus.size(); ++i) {
        const GpuCalibration& gpu = gpus[i];
        if (!std::isfinite(gpu.compute_units_per_ms) ||
            gpu.compute_units_per_ms <= 0.0) {
            result.error =
                "every GPU requires a positive measured compute throughput";
            return result;
        }
        if (!std::isfinite(gpu.link_mib_per_s) || gpu.link_mib_per_s < 0.0 ||
            !std::isfinite(gpu.link_latency_ms) || gpu.link_latency_ms < 0.0) {
            result.error = "invalid link calibration";
            return result;
        }
        for (size_t j = 0; j < i; ++j) {
            if (gpus[j].gpu_index == gpu.gpu_index) {
                result.error = "duplicate GPU label in calibration";
                return result;
            }
        }
    }

    result.primary_slot = 0;
    if (config.primary_gpu != kAutoPrimaryGpu) {
        const auto match = std::find_if(
            gpus.begin(), gpus.end(), [&](const GpuCalibration& gpu) {
                return gpu.gpu_index == config.primary_gpu;
            });
        if (match == gpus.end()) {
            result.error = "configured primary GPU is not in the calibration";
            return result;
        }
        result.primary_slot =
            static_cast<uint32_t>(std::distance(gpus.begin(), match));
    }
    result.primary_gpu = gpus[result.primary_slot].gpu_index;

    const std::vector<double> weights =
        TransferAwareWeights(gpus, workload);
    if (weights.empty()) {
        result.error = "transfer-aware weights could not be computed";
        return result;
    }
    result.plan = PlanWeightedRows(weights, workload.total_rows,
                                   workload.minimum_rows);
    if (!result.plan.valid) {
        result.error = "partition planning failed: " + result.plan.error;
        return result;
    }

    const GpuCalibration& primary = gpus[result.primary_slot];
    result.single_gpu_ms =
        static_cast<double>(workload.total_rows) *
            workload.work_units_per_row / primary.compute_units_per_ms +
        LinkMs(primary, workload.output_mib_per_row,
               static_cast<double>(workload.total_rows)) *
            policy.transfer_scale +
        SyncMs(workload, policy.sync_scale);
    if (!std::isfinite(result.single_gpu_ms) || result.single_gpu_ms <= 0.0) {
        result.error = "single-GPU cost is invalid";
        return result;
    }

    result.costs.reserve(result.plan.tiles.size());
    result.assignments.reserve(result.plan.tiles.size());
    double slowest_ms = 0.0;
    for (const Tile& tile : result.plan.tiles) {
        if (tile.gpu_index >= gpus.size()) {
            result.error = "partition referenced an unknown GPU";
            return result;
        }
        const GpuCalibration& gpu = gpus[tile.gpu_index];
        GpuFrameCost cost;
        cost.gpu_index = gpu.gpu_index;
        cost.calibration_slot = static_cast<uint32_t>(tile.gpu_index);
        cost.row_count = tile.row_count;
        cost.compute_ms =
            static_cast<double>(tile.row_count) *
            workload.work_units_per_row / gpu.compute_units_per_ms;
        cost.transfer_ms =
            LinkMs(gpu, workload.output_mib_per_row,
                   static_cast<double>(tile.row_count)) *
            policy.transfer_scale;
        cost.sync_ms = SyncMs(workload, policy.sync_scale);
        cost.total_ms = cost.compute_ms + cost.transfer_ms + cost.sync_ms;
        slowest_ms = std::max(slowest_ms, cost.total_ms);
        result.costs.push_back(cost);

        ScheduledTile assignment;
        assignment.gpu_index = gpu.gpu_index;
        assignment.calibration_slot = static_cast<uint32_t>(tile.gpu_index);
        assignment.row_start = tile.row_start;
        assignment.row_count = tile.row_count;
        result.assignments.push_back(assignment);
    }

    if (result.costs.size() >= 2) {
        result.distributed_ms =
            slowest_ms + std::max(0.0, workload.compose_ms);
        result.improvement =
            1.0 - result.distributed_ms / result.single_gpu_ms;
    } else {
        // No second tile: distribution is not available. Report the single-GPU
        // prediction so callers can display a consistent number.
        result.distributed_ms = result.single_gpu_ms;
        result.improvement = 0.0;
    }

    const bool can_distribute = result.costs.size() >= 2;
    result.distributed =
        can_distribute && result.improvement >= policy.minimum_gain;
    result.selected_ms =
        result.distributed ? result.distributed_ms : result.single_gpu_ms;

    if (!can_distribute) {
        result.reason =
            "single GPU: the partition produced fewer than two tiles";
    } else if (result.distributed) {
        result.reason = "distributed: " + Millis(result.distributed_ms) +
                        " predicted vs " + Millis(result.single_gpu_ms) +
                        " single (saves " + Percent(result.improvement) + ")";
    } else if (result.improvement < 0.0) {
        result.reason = "single GPU: distributed " +
                        Millis(result.distributed_ms) + " is slower than " +
                        Millis(result.single_gpu_ms) + " single";
    } else {
        result.reason = "single GPU: distributed saves " +
                        Percent(result.improvement) + ", below the " +
                        Percent(policy.minimum_gain) + " minimum for " +
                        TargetName(config.target);
    }

    result.valid = true;
    return result;
}

const char* StrategyName(Strategy strategy) {
    return strategy == Strategy::Distributed ? "distributed" : "single-gpu";
}

AdaptiveDecision UpdateAdaptiveSchedule(AdaptiveState* state,
                                        const ScheduleEvaluation& evaluation,
                                        const AdaptiveConfig& config) {
    AdaptiveDecision decision;
    if (state == nullptr) return decision;

    const uint32_t cooldown_before = state->cooldown_remaining;
    const bool cooling = cooldown_before > 0;
    if (cooling) {
        --state->cooldown_remaining;
    }

    const auto predicted_for = [&](Strategy strategy) {
        if (!evaluation.valid) return 0.0;
        if (strategy == Strategy::Distributed) {
            return evaluation.costs.size() >= 2 ? evaluation.distributed_ms
                                                : evaluation.single_gpu_ms;
        }
        return evaluation.single_gpu_ms;
    };

    decision.strategy = state->strategy;
    decision.predicted_ms = predicted_for(state->strategy);

    if (!evaluation.valid) {
        state->confirm_streak = 0;
        decision.held = true;
        decision.reason = "invalid evaluation";
        return decision;
    }

    const Strategy candidate =
        evaluation.distributed ? Strategy::Distributed : Strategy::SingleGpu;
    if (cooling) {
        state->confirm_streak = 0;
        decision.held = true;
        decision.reason = "cooldown " + std::to_string(cooldown_before) +
                          " frame(s) remaining";
        return decision;
    }
    if (candidate == state->strategy) {
        state->confirm_streak = 0;
        decision.held = true;
        decision.reason = "hold-current";
        return decision;
    }

    const double margin = std::max(0.0, config.switch_margin);
    const bool candidate_better =
        candidate == Strategy::Distributed
            ? evaluation.improvement >= margin
            : evaluation.improvement <= -margin;
    if (!candidate_better) {
        state->confirm_streak = 0;
        decision.held = true;
        decision.reason = "candidate improvement is below the switch margin";
        return decision;
    }

    ++state->confirm_streak;
    const uint32_t confirm_frames = std::max(1u, config.confirm_frames);
    if (state->confirm_streak < confirm_frames) {
        decision.held = true;
        decision.reason = "confirming " +
                          std::to_string(state->confirm_streak) + "/" +
                          std::to_string(confirm_frames);
        return decision;
    }

    state->strategy = candidate;
    state->confirm_streak = 0;
    state->cooldown_remaining = config.cooldown_frames;
    decision.strategy = candidate;
    decision.switched = true;
    decision.held = false;
    decision.predicted_ms = predicted_for(candidate);
    decision.reason = std::string("switched to ") + StrategyName(candidate);
    return decision;
}

} // namespace vultra::sched
