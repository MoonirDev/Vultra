#pragma once

#include "vultra/scheduler/partition.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace vultra::sched {

// Scheduling targets from Goal.md section 9. The target changes how strongly
// transfer and synchronization costs are penalized and how much predicted gain
// is required before distributed execution is selected.
enum class Target {
    Balanced,
    MaxFps,
    LowestLatency,
    LowPower,
    MaxUtilization,
};

const char* TargetName(Target target);
bool ParseTarget(const std::string& text, Target* target);

// Measured device and link calibration. Throughput is expressed in workload
// units per millisecond; link_mib_per_s is the measured host-staged transfer
// rate for this device. A zero link rate means "unknown" and disables the
// transfer term rather than inventing a number.
struct GpuCalibration {
    uint32_t gpu_index = 0;
    double compute_units_per_ms = 0.0;
    double link_mib_per_s = 0.0;
    double link_latency_ms = 0.0;
};

struct FrameWorkload {
    uint32_t total_rows = 0;
    uint32_t minimum_rows = 16;
    double work_units_per_row = 1.0;
    double output_mib_per_row = 0.0;
    double sync_ms = 0.0;
    double compose_ms = 0.0;
};

inline constexpr uint32_t kAutoPrimaryGpu = 0xFFFFFFFFu;

struct CostModelConfig {
    Target target = Target::Balanced;
    // Device label to use for the single-GPU plan and as the distributed
    // primary. kAutoPrimaryGpu selects the first calibration entry.
    uint32_t primary_gpu = kAutoPrimaryGpu;
};

struct GpuFrameCost {
    uint32_t gpu_index = 0;        // device label
    uint32_t calibration_slot = 0; // position in the calibration span
    uint32_t row_count = 0;
    double compute_ms = 0.0;
    double transfer_ms = 0.0;
    double sync_ms = 0.0;
    double total_ms = 0.0;
};

// Unambiguous device binding. `PartitionPlan::Tile::gpu_index` is a slot into
// the calibration span; `ScheduledTile::gpu_index` is the actual device label.
struct ScheduledTile {
    uint32_t gpu_index = 0;
    uint32_t calibration_slot = 0;
    uint32_t row_start = 0;
    uint32_t row_count = 0;
};

struct ScheduleEvaluation {
    bool valid = false;
    std::string error;
    Target target = Target::Balanced;
    uint32_t primary_gpu = 0;
    uint32_t primary_slot = 0;
    bool distributed = false;
    PartitionPlan plan; // tile gpu_index values are calibration slots
    std::vector<ScheduledTile> assignments; // device-label bindings
    std::vector<GpuFrameCost> costs;
    double single_gpu_ms = 0.0;
    double distributed_ms = 0.0;
    double selected_ms = 0.0;
    // 1 - distributed/single. Positive means distribution is predicted faster.
    double improvement = 0.0;
    std::string reason;
};

// Normalized weights for PlanWeightedRows. Each device's weight is the inverse
// of its per-row compute plus measured transfer cost, so a fast GPU on a slow
// link receives less work than its raw throughput alone would justify.
std::vector<double> TransferAwareWeights(std::span<const GpuCalibration> gpus,
                                         const FrameWorkload& workload);

ScheduleEvaluation EvaluateSchedule(std::span<const GpuCalibration> gpus,
                                    const FrameWorkload& workload,
                                    const CostModelConfig& config);

enum class Strategy {
    SingleGpu,
    Distributed,
};

const char* StrategyName(Strategy strategy);

struct AdaptiveConfig {
    uint32_t confirm_frames = 3;
    uint32_t cooldown_frames = 30;
    double switch_margin = 0.08;
};

struct AdaptiveState {
    Strategy strategy = Strategy::SingleGpu;
    uint32_t confirm_streak = 0;
    uint32_t cooldown_remaining = 0;
};

struct AdaptiveDecision {
    Strategy strategy = Strategy::SingleGpu;
    bool switched = false;
    bool held = false;
    std::string reason;
    double predicted_ms = 0.0;
};

// Hysteresis state machine. A strategy change requires a predicted improvement
// of at least switch_margin for confirm_frames consecutive evaluations, and a
// cooldown after each switch prevents oscillation on noisy measurements.
AdaptiveDecision UpdateAdaptiveSchedule(AdaptiveState* state,
                                        const ScheduleEvaluation& evaluation,
                                        const AdaptiveConfig& config);

} // namespace vultra::sched
