// Vultra unit tests. A deliberately small custom harness keeps the build
// dependency-free; failures abort the current case and are reported by name.
#include "benchmark/common.hpp"
#include "benchmark/internal.hpp"
#include "vultra/benchmark/captured_afr.hpp"
#include "launcher/addon_view.hpp"
#include "launcher/benchmark_client.hpp"
#include "launcher/library_discovery.hpp"
#include "vultra/addon/manifest.hpp"
#include "launcher/overlay_metrics.hpp"
#include "launcher/report_history.hpp"
#include "vultra/benchmark/bridge_probe.hpp"
#include "vultra/benchmark/bridge_transfer.hpp"
#include "vultra/benchmark/d3d11_texture_share.hpp"
#include "vultra/benchmark/texture_share_helpers.hpp"
#include "vultra/benchmark/live_shared_harness.hpp"
#include "vultra/benchmark/host_bridge.hpp"
#include "vultra/benchmark/d3d12_peer.hpp"
#include "vultra/benchmark/host_memory_bridge.hpp"
#include "vultra/benchmark/peer_vram.hpp"
#include "vultra/benchmark/report.hpp"
#include "vultra/benchmark/translation_probe.hpp"
#include "vultra/translate/passthrough.hpp"
#include "vultra/translate/present_probe.hpp"
#include "vultra/translate/dxgi_probe.hpp"
#include "vultra/translate/feature_probe.hpp"
#include "vultra/translate/sample_probe.hpp"
#include "vultra/translate/swapchain_probe.hpp"
#include "vultra/translate/app_capture.hpp"
#include "vultra/translate/game_capture.hpp"
#include "vultra/translate/shader_manifest.hpp"
#include "vultra/translate/shader_probe.hpp"
#include "vultra/translate/d3d9_shader.hpp"
#include "vultra/translate/dxbc_spirv.hpp"
#include "vultra/translate/glsl_spirv.hpp"
#include "vultra/translate/vgir.hpp"
#include "vultra/translate/frame_capture.hpp"
#include "vultra/translate/frame_sequence.hpp"
#include "vultra/translate/image_export.hpp"
#include "vultra/present/presenter.hpp"
#include "vultra/present/present_loop.hpp"
#include "translate/proxy_staging.hpp"
#include "translate/device_wrapper.hpp"
#include "vultra/core/checksum.hpp"
#include "vultra/core/config.hpp"
#include "vultra/core/json.hpp"
#include "vultra/core/paths.hpp"
#include "vultra/core/platform.hpp"
#include "vultra/core/report_names.hpp"
#include "vultra/core/version.hpp"
#include "vultra/sdk/vultra_sdk.h"
#include "vultra/scheduler/cost_model.hpp"
#include "vultra/scheduler/partition.hpp"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace {

struct ScopedEnv {
    std::string name;
    std::optional<std::string> previous;
    ScopedEnv(std::string env_name, std::string value)
        : name(std::move(env_name)), previous(vultra::platform::GetEnv(name)) {
        vultra::platform::SetEnv(name, value);
    }
    ~ScopedEnv() {
        if (previous) {
            vultra::platform::SetEnv(name, *previous);
        } else {
            SetEnvironmentVariableW(
                vultra::platform::WideFromUtf8(name).c_str(), nullptr);
        }
    }
};

struct TestCase {
    std::string name;
    std::function<void()> function;
};

std::vector<TestCase>& Registry() {
    static std::vector<TestCase> registry;
    return registry;
}

[[noreturn]] void Fail(const char* file, int line, const std::string& message) {
    throw std::runtime_error(std::string(file) + ":" + std::to_string(line) + ": " + message);
}

bool Register(const char* name, std::function<void()> function) {
    Registry().push_back(TestCase{name, std::move(function)});
    return true;
}

#define VULTRA_TEST(name)                                                                          \
    static void name();                                                                            \
    [[maybe_unused]] static const bool name##_registered = Register(#name, name);                  \
    static void name()

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        if (!(condition)) Fail(__FILE__, __LINE__, "CHECK failed: " #condition);                   \
    } while (false)

#define CHECK_EQ(left, right)                                                                      \
    do {                                                                                           \
        if (!((left) == (right))) {                                                                \
            Fail(__FILE__, __LINE__, "CHECK_EQ failed: " #left " == " #right);                    \
        }                                                                                          \
    } while (false)

#define CHECK_NEAR(left, right, tolerance)                                                         \
    do {                                                                                           \
        if (std::fabs((left) - (right)) > (tolerance)) {                                           \
            Fail(__FILE__, __LINE__, "CHECK_NEAR failed: " #left " ~= " #right);                  \
        }                                                                                          \
    } while (false)

VULTRA_TEST(checksum_known_fnv1a_vectors) {
    CHECK_EQ(vultra::checksum::Fnv1a64(nullptr, 0), 0xcbf29ce484222325ull);
    const char* a = "a";
    CHECK_EQ(vultra::checksum::Fnv1a64(a, 1), 0xaf63dc4c8601ec8cull);
    const char* fox = "foobar";
    CHECK_EQ(vultra::checksum::Fnv1a64(fox, 6), 0x85944171f73967e8ull);
}

VULTRA_TEST(json_roundtrip_and_helpers) {
    const std::string source =
        R"({"name":"Vultra","version":1,"devices":[{"id":0,"ok":true},{"id":1,"ok":false}],)"
        R"("ratio":0.25,"note":"line\nbreak \u2713","empty":null})";
    std::string error;
    const auto parsed = vultra::json::Parse(source, &error);
    CHECK(parsed.has_value());
    CHECK(parsed->IsObject());
    const auto* devices = parsed->Find("devices");
    CHECK(devices && devices->IsArray());
    CHECK_EQ(devices->AsArray().size(), static_cast<size_t>(2));
    CHECK(devices->At(0)->Find("ok")->AsBool());
    CHECK_EQ(parsed->Find("name")->AsString(), std::string("Vultra"));
    CHECK_NEAR(parsed->Find("ratio")->AsDouble(), 0.25, 1e-12);

    const std::string serialized = vultra::json::Serialize(*parsed, false);
    const auto reparsed = vultra::json::Parse(serialized, &error);
    CHECK(reparsed.has_value());
    CHECK(*reparsed == *parsed);

    CHECK_EQ(vultra::json::HexU64(0x0123456789abcdefull), std::string("0x0123456789abcdef"));
    uint64_t value = 0;
    CHECK(vultra::json::ParseHexU64("0x0123456789abcdef", &value));
    CHECK_EQ(value, 0x0123456789abcdefull);
    CHECK(!vultra::json::ParseHexU64("not hex", &value));
}

VULTRA_TEST(json_rejects_trailing_content_and_bad_syntax) {
    std::string error;
    CHECK(!vultra::json::Parse("{\"a\":1} extra", &error).has_value());
    error.clear();
    CHECK(!vultra::json::Parse("{\"a\": }", &error).has_value());
    error.clear();
    CHECK(!vultra::json::Parse("[1,2,3", &error).has_value());
}

VULTRA_TEST(json_numeric_range_guards) {
    std::string error;
    const auto parsed = vultra::json::Parse(
        R"({"huge":1e300,"negative":-1e300,"int64":1e30,"uint64":1.9e19})", &error);
    CHECK(parsed.has_value());
    CHECK_EQ(parsed->Find("huge")->AsInt(7), 7);
    CHECK_EQ(parsed->Find("huge")->AsUInt32(7u), 7u);
    CHECK_EQ(parsed->Find("negative")->AsUInt64(7ull), 7ull);
    CHECK_EQ(parsed->Find("int64")->AsInt64(7), 7);
    CHECK_EQ(parsed->Find("uint64")->AsUInt64(7ull), 7ull);
    CHECK_EQ(parsed->Find("huge")->AsDouble(), 1e300);
}

VULTRA_TEST(partition_weighted_coverage) {
    const double weights[] = {0.75, 0.25};
    const auto plan = vultra::sched::PlanWeightedRows(weights, 100, 16);
    CHECK(plan.valid);
    CHECK(vultra::sched::ValidatePlan(plan));
    CHECK_EQ(plan.tiles.size(), static_cast<size_t>(2));
    CHECK_EQ(plan.tiles[0].gpu_index, 0u);
    CHECK_EQ(plan.tiles[1].gpu_index, 1u);
    CHECK(plan.tiles[0].row_count > plan.tiles[1].row_count);
    CHECK_EQ(plan.tiles[0].row_count + plan.tiles[1].row_count, 100u);
    CHECK_EQ(plan.tiles[0].row_start, 0u);
    CHECK_EQ(plan.tiles[1].row_start, plan.tiles[0].row_count);
}

VULTRA_TEST(partition_minimum_rows_and_extremes) {
    const double skewed[] = {0.99, 0.01};
    const auto plan = vultra::sched::PlanWeightedRows(skewed, 100, 16);
    CHECK(plan.valid);
    for (const auto& tile : plan.tiles) CHECK(tile.row_count >= 16);

    const double equal[] = {1.0, 1.0, 1.0};
    const auto split = vultra::sched::PlanWeightedRows(equal, 100, 16);
    CHECK(split.valid);
    CHECK_EQ(split.tiles.size(), static_cast<size_t>(3));
    CHECK_EQ(split.tiles[0].row_count + split.tiles[1].row_count + split.tiles[2].row_count, 100u);
    CHECK(split.tiles[0].row_count - split.tiles[2].row_count <= 1);

    const double fewer_rows[] = {0.6, 0.3, 0.1};
    const auto tiny = vultra::sched::PlanWeightedRows(fewer_rows, 2, 16);
    CHECK(tiny.valid);
    CHECK_EQ(tiny.tiles.size(), static_cast<size_t>(2));
    CHECK_EQ(tiny.tiles[0].gpu_index, 0u);
    CHECK_EQ(tiny.tiles[1].gpu_index, 1u);

    CHECK(!vultra::sched::PlanWeightedRows(std::span<const double>{}, 100, 16).valid);
    CHECK(!vultra::sched::PlanWeightedRows(equal, 0, 16).valid);
}

VULTRA_TEST(weights_from_throughput) {
    const double throughput[] = {100.0, 50.0};
    const auto weights = vultra::sched::WeightsFromThroughput(throughput);
    CHECK_EQ(weights.size(), static_cast<size_t>(2));
    CHECK_NEAR(weights[0] + weights[1], 1.0, 1e-9);
    CHECK(weights[0] > weights[1]);

    const double invalid[] = {0.0, -5.0, std::nan("")};
    CHECK(vultra::sched::WeightsFromThroughput(invalid).empty());

    const double one_slow[] = {1000.0, 0.001};
    const auto floored = vultra::sched::WeightsFromThroughput(one_slow, 0.10);
    CHECK_EQ(floored.size(), static_cast<size_t>(2));
    CHECK(floored[1] > 0.0);
    CHECK_NEAR(floored[0] + floored[1], 1.0, 1e-9);
}

VULTRA_TEST(scheduler_transfer_aware_weights) {
    vultra::sched::GpuCalibration gpus[2];
    gpus[0] = {0, 1000.0, 10000.0, 0.1};
    gpus[1] = {1, 1000.0, 100.0, 0.1};
    vultra::sched::FrameWorkload workload;
    workload.total_rows = 100;
    workload.work_units_per_row = 1000.0;
    workload.output_mib_per_row = 1.0;

    const auto weights =
        vultra::sched::TransferAwareWeights(gpus, workload);
    CHECK_EQ(weights.size(), static_cast<size_t>(2));
    CHECK_NEAR(weights[0] + weights[1], 1.0, 1e-9);
    CHECK(weights[0] > weights[1] * 5.0);

    // Unknown links disable the transfer term instead of inventing one.
    gpus[0].link_mib_per_s = 0.0;
    gpus[1].link_mib_per_s = 0.0;
    const auto equal_links =
        vultra::sched::TransferAwareWeights(gpus, workload);
    CHECK_NEAR(equal_links[0], equal_links[1], 1e-9);
}

VULTRA_TEST(scheduler_cost_model_distributes_compute_bound) {
    vultra::sched::GpuCalibration gpus[2];
    gpus[0] = {0, 1000.0, 10000.0, 0.1};
    gpus[1] = {1, 1000.0, 10000.0, 0.1};
    vultra::sched::FrameWorkload workload;
    workload.total_rows = 1000;
    workload.work_units_per_row = 1000.0;
    workload.output_mib_per_row = 0.01;
    workload.sync_ms = 0.1;
    workload.compose_ms = 0.3;

    vultra::sched::CostModelConfig config;
    const auto evaluation =
        vultra::sched::EvaluateSchedule(gpus, workload, config);
    CHECK(evaluation.valid);
    CHECK(evaluation.distributed);
    CHECK(evaluation.plan.valid);
    CHECK_EQ(evaluation.costs.size(), static_cast<size_t>(2));
    CHECK(evaluation.distributed_ms < evaluation.single_gpu_ms);
    CHECK(evaluation.improvement > 0.4);
    CHECK_NEAR(evaluation.selected_ms, evaluation.distributed_ms, 1e-9);
}

VULTRA_TEST(scheduler_cost_model_transfer_bound_single_gpu) {
    vultra::sched::GpuCalibration gpus[2];
    gpus[0] = {0, 1000.0, 10000.0, 0.1};
    gpus[1] = {1, 1000.0, 10.0, 0.1};
    vultra::sched::FrameWorkload workload;
    workload.total_rows = 100;
    workload.work_units_per_row = 1000.0;
    workload.output_mib_per_row = 10.0;
    workload.sync_ms = 0.1;
    workload.compose_ms = 0.3;

    vultra::sched::CostModelConfig config;
    const auto evaluation =
        vultra::sched::EvaluateSchedule(gpus, workload, config);
    CHECK(evaluation.valid);
    CHECK(!evaluation.distributed);
    CHECK(evaluation.improvement < 0.0);
    CHECK_NEAR(evaluation.selected_ms, evaluation.single_gpu_ms, 1e-9);
    CHECK(evaluation.reason.find("slower") != std::string::npos);
}

VULTRA_TEST(scheduler_targets_change_threshold) {
    vultra::sched::GpuCalibration gpus[2];
    gpus[0] = {0, 1000.0, 10000.0, 0.0};
    gpus[1] = {1, 1000.0, 10000.0, 0.0};
    vultra::sched::FrameWorkload workload;
    workload.total_rows = 100;
    workload.work_units_per_row = 1000.0;
    workload.compose_ms = 45.0;

    vultra::sched::CostModelConfig config;
    config.target = vultra::sched::Target::Balanced;
    const auto balanced =
        vultra::sched::EvaluateSchedule(gpus, workload, config);
    CHECK(balanced.valid);
    CHECK(balanced.distributed);
    CHECK_NEAR(balanced.improvement, 0.05, 1e-9);

    config.target = vultra::sched::Target::MaxFps;
    CHECK(vultra::sched::EvaluateSchedule(gpus, workload, config).distributed);

    config.target = vultra::sched::Target::MaxUtilization;
    CHECK(vultra::sched::EvaluateSchedule(gpus, workload, config).distributed);

    config.target = vultra::sched::Target::LowestLatency;
    CHECK(!vultra::sched::EvaluateSchedule(gpus, workload, config).distributed);

    config.target = vultra::sched::Target::LowPower;
    CHECK(!vultra::sched::EvaluateSchedule(gpus, workload, config).distributed);
}

VULTRA_TEST(scheduler_adaptive_hysteresis_and_cooldown) {
    vultra::sched::AdaptiveConfig config;
    config.confirm_frames = 3;
    config.cooldown_frames = 2;
    config.switch_margin = 0.08;
    vultra::sched::AdaptiveState state;

    vultra::sched::ScheduleEvaluation evaluation;
    evaluation.valid = true;
    evaluation.distributed = true;
    evaluation.single_gpu_ms = 100.0;
    evaluation.distributed_ms = 92.0;
    evaluation.improvement = 0.08;

    auto decision =
        vultra::sched::UpdateAdaptiveSchedule(&state, evaluation, config);
    CHECK(decision.held);
    CHECK(!decision.switched);
    CHECK(decision.strategy == vultra::sched::Strategy::SingleGpu);
    CHECK(decision.reason.find("confirming") != std::string::npos);

    decision = vultra::sched::UpdateAdaptiveSchedule(&state, evaluation, config);
    CHECK(decision.held);
    CHECK(!decision.switched);

    decision = vultra::sched::UpdateAdaptiveSchedule(&state, evaluation, config);
    CHECK(decision.switched);
    CHECK(decision.strategy == vultra::sched::Strategy::Distributed);
    CHECK_EQ(state.cooldown_remaining, 2u);

    evaluation.distributed = false;
    evaluation.single_gpu_ms = 100.0;
    evaluation.distributed_ms = 120.0;
    evaluation.improvement = -0.20;

    decision = vultra::sched::UpdateAdaptiveSchedule(&state, evaluation, config);
    CHECK(decision.held);
    CHECK(decision.strategy == vultra::sched::Strategy::Distributed);
    CHECK(decision.reason.find("cooldown") != std::string::npos);
    CHECK(decision.reason.find("2") != std::string::npos);

    decision = vultra::sched::UpdateAdaptiveSchedule(&state, evaluation, config);
    CHECK(decision.held);
    CHECK(decision.reason.find("cooldown") != std::string::npos);
    CHECK(decision.reason.find("1") != std::string::npos);
    CHECK_EQ(state.cooldown_remaining, 0u);
    CHECK_EQ(state.confirm_streak, 0u);

    uint32_t switches = 0;
    for (int i = 0; i < 8 && state.strategy != vultra::sched::Strategy::SingleGpu;
         ++i) {
        decision =
            vultra::sched::UpdateAdaptiveSchedule(&state, evaluation, config);
        if (decision.switched) ++switches;
    }
    CHECK_EQ(switches, 1u);
    CHECK(state.strategy == vultra::sched::Strategy::SingleGpu);

    // A candidate below the switch margin must not accumulate confirmations.
    state.cooldown_remaining = 0;
    state.confirm_streak = 0;
    evaluation.distributed = true;
    evaluation.distributed_ms = 95.0;
    evaluation.improvement = 0.05;
    decision = vultra::sched::UpdateAdaptiveSchedule(&state, evaluation, config);
    CHECK(decision.held);
    CHECK(!decision.switched);
    CHECK_EQ(state.confirm_streak, 0u);
}

VULTRA_TEST(scheduler_explicit_primary) {
    // Deliberately slow device first: the explicit primary must override the
    // calibration order for the single-GPU plan.
    vultra::sched::GpuCalibration gpus[2];
    gpus[0] = {0, 300.0, 5419.0, 0.15};
    gpus[1] = {1, 1065.0, 15031.0, 0.25};
    vultra::sched::FrameWorkload workload;
    workload.total_rows = 2160;
    workload.work_units_per_row = 2.0;
    workload.output_mib_per_row = 0.014648;
    workload.sync_ms = 0.05;
    workload.compose_ms = 0.33;

    vultra::sched::CostModelConfig config;
    config.target = vultra::sched::Target::LowPower;
    config.primary_gpu = 1;
    const auto fast_primary =
        vultra::sched::EvaluateSchedule(gpus, workload, config);
    CHECK(fast_primary.valid);
    CHECK_EQ(fast_primary.primary_gpu, 1u);
    CHECK_EQ(fast_primary.primary_slot, 1u);
    CHECK(!fast_primary.distributed);

    config.primary_gpu = 0;
    const auto slow_primary =
        vultra::sched::EvaluateSchedule(gpus, workload, config);
    CHECK(slow_primary.valid);
    CHECK_EQ(slow_primary.primary_gpu, 0u);
    CHECK_EQ(slow_primary.primary_slot, 0u);
    CHECK(slow_primary.distributed);
    CHECK(slow_primary.single_gpu_ms > fast_primary.single_gpu_ms * 2.0);

    config.primary_gpu = 99;
    CHECK(!vultra::sched::EvaluateSchedule(gpus, workload, config).valid);

    vultra::sched::GpuCalibration duplicate[2];
    duplicate[0] = {0, 1000.0, 10000.0, 0.0};
    duplicate[1] = {0, 900.0, 9000.0, 0.0};
    config.primary_gpu = vultra::sched::kAutoPrimaryGpu;
    CHECK(!vultra::sched::EvaluateSchedule(duplicate, workload, config).valid);
}

VULTRA_TEST(scheduler_assignments_use_device_labels) {
    vultra::sched::GpuCalibration gpus[2];
    gpus[0] = {0, 1000.0, 10000.0, 0.0};
    gpus[1] = {2, 1000.0, 10000.0, 0.0};
    vultra::sched::FrameWorkload workload;
    workload.total_rows = 1000;
    workload.work_units_per_row = 1000.0;
    workload.output_mib_per_row = 0.01;
    workload.compose_ms = 0.3;
    vultra::sched::CostModelConfig config;
    const auto evaluation =
        vultra::sched::EvaluateSchedule(gpus, workload, config);
    CHECK(evaluation.valid);
    CHECK(evaluation.distributed);
    CHECK_EQ(evaluation.assignments.size(), static_cast<size_t>(2));
    CHECK_EQ(evaluation.assignments[0].gpu_index, 0u);
    CHECK_EQ(evaluation.assignments[0].calibration_slot, 0u);
    CHECK_EQ(evaluation.assignments[1].gpu_index, 2u);
    CHECK_EQ(evaluation.assignments[1].calibration_slot, 1u);
    CHECK_EQ(evaluation.assignments[0].row_start, 0u);
    CHECK_EQ(evaluation.assignments[1].row_start,
             evaluation.assignments[0].row_count);
    CHECK_EQ(evaluation.assignments[0].row_count +
                 evaluation.assignments[1].row_count,
             1000u);
    CHECK_EQ(evaluation.costs[0].calibration_slot, 0u);
    CHECK_EQ(evaluation.costs[1].calibration_slot, 1u);
}

VULTRA_TEST(scheduler_target_scales) {
    vultra::sched::GpuCalibration gpus[2];
    gpus[0] = {0, 1000.0, 10000.0, 0.0};
    gpus[1] = {1, 1000.0, 10000.0, 0.0};
    vultra::sched::FrameWorkload workload;
    workload.total_rows = 100;
    workload.work_units_per_row = 1000.0;
    workload.output_mib_per_row = 1.0;
    workload.sync_ms = 2.0;
    workload.compose_ms = 0.3;

    vultra::sched::CostModelConfig config;
    config.target = vultra::sched::Target::Balanced;
    const auto balanced =
        vultra::sched::EvaluateSchedule(gpus, workload, config);
    config.target = vultra::sched::Target::LowestLatency;
    const auto latency =
        vultra::sched::EvaluateSchedule(gpus, workload, config);
    config.target = vultra::sched::Target::MaxUtilization;
    const auto utilization =
        vultra::sched::EvaluateSchedule(gpus, workload, config);
    config.target = vultra::sched::Target::MaxFps;
    const auto max_fps =
        vultra::sched::EvaluateSchedule(gpus, workload, config);
    CHECK(balanced.valid);
    CHECK(latency.valid);
    CHECK(utilization.valid);
    CHECK(max_fps.valid);
    CHECK(balanced.costs.size() == latency.costs.size());
    CHECK(balanced.costs.size() == utilization.costs.size());
    CHECK(balanced.costs.size() == max_fps.costs.size());
    for (size_t i = 0; i < balanced.costs.size(); ++i) {
        CHECK_NEAR(latency.costs[i].transfer_ms,
                   balanced.costs[i].transfer_ms * 2.0, 1e-9);
        CHECK_NEAR(latency.costs[i].sync_ms,
                   balanced.costs[i].sync_ms * 1.5, 1e-9);
        CHECK_NEAR(utilization.costs[i].transfer_ms,
                   balanced.costs[i].transfer_ms * 0.5, 1e-9);
        CHECK_NEAR(utilization.costs[i].sync_ms,
                   balanced.costs[i].sync_ms * 0.5, 1e-9);
        CHECK_NEAR(max_fps.costs[i].transfer_ms,
                   balanced.costs[i].transfer_ms * 0.75, 1e-9);
    }
}

VULTRA_TEST(scheduler_zero_output_charges_latency) {
    vultra::sched::GpuCalibration gpus[2];
    gpus[0] = {0, 1000.0, 10000.0, 0.5};
    gpus[1] = {1, 1000.0, 10000.0, 0.7};
    vultra::sched::FrameWorkload workload;
    workload.total_rows = 100;
    workload.work_units_per_row = 1000.0;
    workload.output_mib_per_row = 0.0;
    workload.compose_ms = 0.0;
    vultra::sched::CostModelConfig config;
    const auto known_link =
        vultra::sched::EvaluateSchedule(gpus, workload, config);
    CHECK(known_link.valid);
    CHECK_NEAR(known_link.costs[0].transfer_ms, 0.5, 1e-9);
    CHECK_NEAR(known_link.costs[1].transfer_ms, 0.7, 1e-9);
    CHECK_NEAR(known_link.single_gpu_ms, 100.5, 1e-9);

    gpus[0].link_mib_per_s = 0.0;
    const auto unknown_link =
        vultra::sched::EvaluateSchedule(gpus, workload, config);
    CHECK(unknown_link.valid);
    CHECK_NEAR(unknown_link.costs[0].transfer_ms, 0.0, 1e-9);
}

VULTRA_TEST(scheduler_cost_model_rejects_invalid) {
    vultra::sched::FrameWorkload workload;
    workload.total_rows = 100;
    workload.work_units_per_row = 1000.0;
    vultra::sched::CostModelConfig config;

    CHECK(!vultra::sched::EvaluateSchedule(
               std::span<const vultra::sched::GpuCalibration>{}, workload,
               config)
               .valid);

    vultra::sched::GpuCalibration gpus[1];
    gpus[0] = {0, 1000.0, 10000.0, 0.0};
    workload.total_rows = 0;
    CHECK(!vultra::sched::EvaluateSchedule(gpus, workload, config).valid);
    workload.total_rows = 100;

    gpus[0].compute_units_per_ms = 0.0;
    CHECK(!vultra::sched::EvaluateSchedule(gpus, workload, config).valid);
    gpus[0].compute_units_per_ms = 1000.0;

    gpus[0].link_mib_per_s = -1.0;
    CHECK(!vultra::sched::EvaluateSchedule(gpus, workload, config).valid);
    gpus[0].link_mib_per_s = 10000.0;

    gpus[0].link_latency_ms = std::nan("");
    CHECK(!vultra::sched::EvaluateSchedule(gpus, workload, config).valid);
    gpus[0].link_latency_ms = 0.0;

    workload.output_mib_per_row = std::nan("");
    CHECK(!vultra::sched::EvaluateSchedule(gpus, workload, config).valid);
    workload.output_mib_per_row = -1.0;
    CHECK(!vultra::sched::EvaluateSchedule(gpus, workload, config).valid);
    workload.output_mib_per_row = 0.0;

    workload.sync_ms = -1.0;
    CHECK(!vultra::sched::EvaluateSchedule(gpus, workload, config).valid);
    workload.sync_ms = 0.0;

    workload.compose_ms = std::nan("");
    CHECK(!vultra::sched::EvaluateSchedule(gpus, workload, config).valid);
    workload.compose_ms = -1.0;
    CHECK(!vultra::sched::EvaluateSchedule(gpus, workload, config).valid);
}

VULTRA_TEST(scheduler_plan_is_deterministic) {
    vultra::sched::GpuCalibration gpus[3];
    gpus[0] = {0, 1200.0, 15000.0, 0.1};
    gpus[1] = {1, 700.0, 5400.0, 0.2};
    gpus[2] = {2, 300.0, 5400.0, 0.3};
    vultra::sched::FrameWorkload workload;
    workload.total_rows = 1080;
    workload.work_units_per_row = 100000.0;
    workload.output_mib_per_row = 0.007;
    workload.sync_ms = 0.05;
    workload.compose_ms = 0.3;
    vultra::sched::CostModelConfig config;
    config.target = vultra::sched::Target::Balanced;

    const auto first = vultra::sched::EvaluateSchedule(gpus, workload, config);
    const auto second = vultra::sched::EvaluateSchedule(gpus, workload, config);
    CHECK(first.valid);
    CHECK(second.valid);
    CHECK_EQ(first.plan.tiles.size(), second.plan.tiles.size());
    CHECK_EQ(first.costs.size(), second.costs.size());
    CHECK_EQ(first.assignments.size(), second.assignments.size());
    CHECK_NEAR(first.selected_ms, second.selected_ms, 1e-12);
    for (size_t i = 0; i < first.plan.tiles.size(); ++i) {
        CHECK_EQ(first.plan.tiles[i].gpu_index,
                 second.plan.tiles[i].gpu_index);
        CHECK_EQ(first.plan.tiles[i].row_count,
                 second.plan.tiles[i].row_count);
    }
    for (size_t i = 0; i < first.assignments.size(); ++i) {
        CHECK_EQ(first.assignments[i].gpu_index,
                 second.assignments[i].gpu_index);
        CHECK_EQ(first.assignments[i].row_start,
                 second.assignments[i].row_start);
        CHECK_EQ(first.assignments[i].row_count,
                 second.assignments[i].row_count);
    }
}

VULTRA_TEST(scheduler_target_names) {
    using vultra::sched::Target;
    const Target targets[] = {Target::Balanced, Target::MaxFps,
                              Target::LowestLatency, Target::LowPower,
                              Target::MaxUtilization};
    for (const Target target : targets) {
        Target parsed = Target::MaxFps;
        CHECK(vultra::sched::ParseTarget(vultra::sched::TargetName(target),
                                         &parsed));
        CHECK(parsed == target);
    }
    Target invalid = Target::Balanced;
    CHECK(!vultra::sched::ParseTarget("fastest", &invalid));
}

VULTRA_TEST(config_roundtrip) {
    vultra::config::AppConfig config;
    config.theme = "light";
    config.telemetry = false;
    config.overlay_enabled = true;
    config.addon_permissions["com.example.telemetry"] = {"telemetry.read"};
    config.rendering.mode = "sfr";
    config.rendering.strategy = "balanced";
    config.rendering.multi_gpu = false;
    config.rendering.vsync = false;
    config.rendering.primary_gpu = 1;
    config.rendering.selected_gpus = {0, 2};
    config.benchmark.width = 1920;
    config.benchmark.height = 1080;
    config.benchmark.iterations = 7;
    config.benchmark.compute_passes = 64;
    config.benchmark.render_passes = 12;
    config.benchmark.render_layers = 24;
    config.benchmark.validation = true;

    vultra::config::AppConfig parsed;
    std::string error;
    CHECK(vultra::config::FromJson(vultra::config::ToJson(config), &parsed, &error));
    CHECK_EQ(parsed.theme, config.theme);
    CHECK_EQ(parsed.overlay_enabled, config.overlay_enabled);
    CHECK_EQ(parsed.addon_permissions.size(), static_cast<size_t>(1));
    CHECK_EQ(parsed.addon_permissions["com.example.telemetry"].size(), static_cast<size_t>(1));
    CHECK_EQ(parsed.addon_permissions["com.example.telemetry"][0],
             std::string("telemetry.read"));
    CHECK_EQ(parsed.rendering.mode, config.rendering.mode);
    CHECK_EQ(parsed.rendering.strategy, config.rendering.strategy);
    CHECK_EQ(parsed.rendering.multi_gpu, config.rendering.multi_gpu);
    CHECK_EQ(parsed.rendering.vsync, config.rendering.vsync);
    CHECK_EQ(parsed.rendering.primary_gpu, config.rendering.primary_gpu);
    CHECK_EQ(parsed.rendering.selected_gpus.size(), static_cast<size_t>(2));
    CHECK_EQ(parsed.rendering.selected_gpus[0], 0);
    CHECK_EQ(parsed.rendering.selected_gpus[1], 2);
    CHECK_EQ(parsed.benchmark.width, config.benchmark.width);
    CHECK_EQ(parsed.benchmark.height, config.benchmark.height);
    CHECK_EQ(parsed.benchmark.iterations, config.benchmark.iterations);
    CHECK_EQ(parsed.benchmark.compute_passes, config.benchmark.compute_passes);
    CHECK_EQ(parsed.benchmark.render_passes, config.benchmark.render_passes);
    CHECK_EQ(parsed.benchmark.render_layers, config.benchmark.render_layers);

    vultra::config::AppConfig clamped;
    CHECK(vultra::config::FromJson(R"({"benchmark":{"width":10000,"height":10000}})", &clamped, &error));
    CHECK_EQ(clamped.benchmark.width, 8192u);
    CHECK_EQ(clamped.benchmark.height, 8192u);
    CHECK_EQ(parsed.benchmark.validation, config.benchmark.validation);

    vultra::config::AppConfig sanitized;
    CHECK(vultra::config::FromJson(
        R"({"rendering":{"selected_gpus":[2,2,-1,1024,0,"one",3,1.9]}})", &sanitized, &error));
    CHECK_EQ(sanitized.rendering.selected_gpus.size(), static_cast<size_t>(3));
    CHECK_EQ(sanitized.rendering.selected_gpus[0], 2);
    CHECK_EQ(sanitized.rendering.selected_gpus[1], 0);
    CHECK_EQ(sanitized.rendering.selected_gpus[2], 3);

    vultra::config::AppConfig missing_selection;
    CHECK(vultra::config::FromJson("{}", &missing_selection, &error));
    CHECK(missing_selection.rendering.selected_gpus.empty());
    vultra::config::AppConfig non_array_selection;
    CHECK(vultra::config::FromJson(R"({"rendering":{"selected_gpus":42}})",
                                   &non_array_selection, &error));
    CHECK(non_array_selection.rendering.selected_gpus.empty());
}

VULTRA_TEST(profile_roundtrip_and_validation) {
    vultra::config::GameProfile profile;
    profile.id = "test-game";
    profile.name = "Test Game";
    profile.executable = R"(C:\Games\Test Game\game.exe)";
    profile.api = "vulkan";
    profile.strategy = "auto";
    profile.launch_arguments = {"-windowed", "-novsync"};
    profile.environment = {"VULTRA_TEST=1"};
    profile.multi_gpu = false;
    profile.enabled = true;

    vultra::config::GameProfile parsed;
    std::string error;
    CHECK(vultra::config::FromJson(vultra::config::ToJson(profile), &parsed, &error));
    CHECK_EQ(parsed.id, profile.id);
    CHECK_EQ(parsed.name, profile.name);
    CHECK_EQ(parsed.executable, profile.executable);
    CHECK_EQ(parsed.launch_arguments.size(), profile.launch_arguments.size());
    CHECK_EQ(parsed.launch_arguments[1], profile.launch_arguments[1]);
    CHECK_EQ(parsed.multi_gpu, profile.multi_gpu);

    vultra::config::GameProfile invalid;
    CHECK(!vultra::config::FromJson(R"({"name":"no id"})", &invalid, &error));
}

VULTRA_TEST(profile_delete_uses_sanitized_filename) {
    const auto unique = std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const auto temp_config = std::filesystem::temp_directory_path() /
                             ("vultra-test-config-" + unique + ".json");
    const auto temp_profiles = std::filesystem::temp_directory_path() /
                               ("vultra-test-profiles-" + unique);
    std::error_code ec;
    std::filesystem::remove_all(temp_profiles, ec);
    vultra::config::ConfigStore store(temp_config, temp_profiles);

    const auto count_files = [&]() {
        size_t count = 0;
        for (const auto& entry : std::filesystem::directory_iterator(temp_profiles, ec)) {
            if (entry.is_regular_file()) ++count;
        }
        return count;
    };

    vultra::config::GameProfile profile;
    profile.id = "..\\..\\vultra-delete-probe";
    profile.name = "Delete Probe";
    profile.executable = R"(C:\Games\Probe\probe.exe)";
    std::string error;
    CHECK(store.SaveProfile(profile, &error));
    CHECK_EQ(count_files(), static_cast<size_t>(1));

    // Distinct unsafe ids must not collapse onto the same sanitized filename.
    vultra::config::GameProfile collision_a;
    collision_a.id = "a/b";
    collision_a.name = "Collision A";
    collision_a.executable = R"(C:\Games\A\a.exe)";
    vultra::config::GameProfile collision_b;
    collision_b.id = "a?b";
    collision_b.name = "Collision B";
    collision_b.executable = R"(C:\Games\B\b.exe)";
    CHECK(store.SaveProfile(collision_a, &error));
    CHECK(store.SaveProfile(collision_b, &error));
    CHECK_EQ(count_files(), static_cast<size_t>(3));

    // NTFS is case-insensitive; case-only ids must not share a backing file.
    vultra::config::GameProfile case_a;
    case_a.id = "CaseProbe";
    case_a.name = "Case A";
    case_a.executable = R"(C:\Games\CaseA\case.exe)";
    vultra::config::GameProfile case_b;
    case_b.id = "caseprobe";
    case_b.name = "Case B";
    case_b.executable = R"(C:\Games\CaseB\case.exe)";
    CHECK(store.SaveProfile(case_a, &error));
    CHECK(store.SaveProfile(case_b, &error));
    CHECK_EQ(count_files(), static_cast<size_t>(5));

    // Windows device names must not be used verbatim as profile filenames.
    vultra::config::GameProfile reserved;
    reserved.id = "CON";
    reserved.name = "Reserved";
    reserved.executable = R"(C:\Games\Reserved\reserved.exe)";
    CHECK(store.SaveProfile(reserved, &error));
    CHECK_EQ(count_files(), static_cast<size_t>(6));
    CHECK(!std::filesystem::exists(temp_profiles / "CON.json", ec));

    CHECK(store.DeleteProfile(profile.id, &error));
    CHECK(store.DeleteProfile(collision_a.id, &error));
    CHECK(store.DeleteProfile(collision_b.id, &error));
    CHECK(store.DeleteProfile(case_a.id, &error));
    CHECK(store.DeleteProfile(case_b.id, &error));
    CHECK(store.DeleteProfile(reserved.id, &error));
    CHECK_EQ(count_files(), static_cast<size_t>(0));
    std::filesystem::remove_all(temp_profiles, ec);
    std::filesystem::remove(temp_config, ec);
}

VULTRA_TEST(steam_library_discovery_and_import) {
    namespace fs = std::filesystem;
    const auto unique = std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const fs::path root =
        fs::temp_directory_path() / ("vultra-steam-" + unique);
    const fs::path steam = root / "steam";
    const fs::path second_library = root / "library2";
    std::error_code ec;
    fs::remove_all(root, ec);

    const auto write = [](const fs::path& path, const std::string& text) {
        std::error_code error;
        std::filesystem::create_directories(path.parent_path(), error);
        std::ofstream out(path, std::ios::binary);
        out << text;
        return out.good();
    };
    const auto vdf_path = [](const fs::path& path) {
        std::string text = path.string();
        std::string escaped;
        for (const char c : text) {
            if (c == '\\') escaped += "\\\\";
            else escaped += c;
        }
        return escaped;
    };

    const std::string folders =
        "\"libraryfolders\"\n{\n  \"0\"\n  {\n    \"path\" \"" +
        vdf_path(steam) +
        "\"\n  }\n  \"1\"\n  {\n    \"path\" \"" +
        vdf_path(second_library) + "\"\n  }\n}\n";
    CHECK(write(steam / "steamapps" / "libraryfolders.vdf", folders));

    CHECK(write(steam / "steamapps" / "common" / "TestGame" / "TestGame.exe",
                ""));
    CHECK(write(steam / "steamapps" / "appmanifest_100.acf",
                "\"AppState\"\n{\n \"appid\" \"100\"\n \"name\" \"Test Game\"\n"
                " \"StateFlags\" \"4\"\n \"installdir\" \"TestGame\"\n}\n"));
    CHECK(write(steam / "steamapps" / "common" / "Uninstalled" /
                    "Uninstalled.exe",
                ""));
    CHECK(write(steam / "steamapps" / "appmanifest_300.acf",
                "\"AppState\"\n{\n \"appid\" \"300\"\n \"name\" \"Uninstalled\"\n"
                " \"StateFlags\" \"2\"\n \"installdir\" \"Uninstalled\"\n}\n"));

    CHECK(write(second_library / "steamapps" / "common" / "SecondGame" / "bin" /
                    "win64" / "SecondGame.exe",
                ""));
    CHECK(write(second_library / "steamapps" / "appmanifest_200.acf",
                "\"AppState\"\n{\n \"appid\" \"200\"\n \"name\" \"Second Game\"\n"
                " \"StateFlags\" \"4\"\n \"installdir\" \"SecondGame\"\n}\n"));

    // Missing executable, unsafe/empty installdir, invalid StateFlags and a
    // shared executable must be warned about, never imported silently.
    CHECK(write(steam / "steamapps" / "common" / "NoExe" / "keep.txt", ""));
    CHECK(write(steam / "steamapps" / "appmanifest_400.acf",
                "\"AppState\"\n{\n \"appid\" \"400\"\n \"name\" \"No Exe\"\n"
                " \"StateFlags\" \"4\"\n \"installdir\" \"NoExe\"\n}\n"));
    CHECK(write(steam / "steamapps" / "appmanifest_500.acf",
                "\"AppState\"\n{\n \"appid\" \"500\"\n \"name\" \"Traversal\"\n"
                " \"StateFlags\" \"4\"\n \"installdir\" \"..\\\\Outside\"\n}\n"));
    CHECK(write(steam / "steamapps" / "appmanifest_600.acf",
                "\"AppState\"\n{\n \"appid\" \"600\"\n \"name\" \"Empty\"\n"
                " \"StateFlags\" \"4\"\n \"installdir\" \"\"\n}\n"));
    CHECK(write(steam / "steamapps" / "common" / "InvalidFlags" /
                    "InvalidFlags.exe",
                ""));
    CHECK(write(steam / "steamapps" / "appmanifest_700.acf",
                "\"AppState\"\n{\n \"appid\" \"700\"\n \"name\" \"Invalid Flags\"\n"
                " \"StateFlags\" \"nope\"\n \"installdir\" \"InvalidFlags\"\n}\n"));
    CHECK(write(steam / "steamapps" / "appmanifest_800.acf",
                "\"AppState\"\n{\n \"appid\" \"800\"\n \"name\" \"Shared Game\"\n"
                " \"StateFlags\" \"4\"\n \"installdir\" \"TestGame\"\n}\n"));

    const std::string pokemon_utf8 = "Pok\xC3\xA9mon";
    const std::wstring pokemon_wide = L"Pok\u00e9mon";
    CHECK(write(second_library / "steamapps" / "common" /
                    std::filesystem::path(pokemon_wide) /
                    std::filesystem::path(pokemon_wide + L".exe"),
                ""));
    CHECK(write(second_library / "steamapps" / "appmanifest_900.acf",
                "\"AppState\"\n{\n \"appid\" \"900\"\n \"name\" \"" +
                    pokemon_utf8 +
                    " Test\"\n \"StateFlags\" \"4\"\n \"installdir\" \"" +
                    pokemon_utf8 + "\"\n}\n"));

    // Satisfactory-style fixture: a large crash reporter must not beat the
    // actual shipping executable.
    const fs::path factory = steam / "steamapps" / "common" / "Factory";
    CHECK(write(factory / "FactoryGameSteam.exe", ""));
    const fs::path crash_report =
        factory / "Engine" / "Binaries" / "Win64" / "CrashReportClient.exe";
    CHECK(write(crash_report, ""));
    fs::resize_file(crash_report, 28ull * 1024 * 1024, ec);
    CHECK(!ec);
    CHECK(write(steam / "steamapps" / "appmanifest_1000.acf",
                "\"AppState\"\n{\n \"appid\" \"1000\"\n \"name\" \"Satisfactory\"\n"
                " \"StateFlags\" \"4\"\n \"installdir\" \"Factory\"\n}\n"));
    CHECK(write(steam / "steamapps" / "appmanifest_1100.acf",
                "\"AppState\"\n{\n \"appid\" \"1100\"\n \"name\" \"No Flags\"\n"
                " \"installdir\" \"TestGame\"\n}\n"));

    const auto discovery = vultra::launcher::DiscoverSteamLibrary(steam);
    CHECK(discovery.steam_found);
    CHECK_EQ(discovery.library_roots.size(), static_cast<size_t>(2));
    CHECK_EQ(discovery.games.size(), static_cast<size_t>(4));
    CHECK_EQ(discovery.manifest_count, 11u);
    CHECK_EQ(discovery.apps_with_executable, 5u);
    CHECK_EQ(discovery.shared_executable_count, 1u);
    CHECK(discovery.warnings.size() >= 5);

    const auto find_game = [&](const std::string& name)
        -> const vultra::launcher::DiscoveredGame* {
        for (const auto& game : discovery.games) {
            if (game.name == name) return &game;
        }
        return nullptr;
    };
    const auto* test_game = find_game("Test Game");
    const auto* second_game = find_game("Second Game");
    const auto* pokemon_game = find_game(pokemon_utf8 + " Test");
    const auto* satisfactory = find_game("Satisfactory");
    CHECK(test_game != nullptr);
    CHECK(second_game != nullptr);
    CHECK(pokemon_game != nullptr);
    CHECK(satisfactory != nullptr);
    CHECK_EQ(test_game->app_id, "100");
    CHECK_EQ(test_game->executable.filename().string(), "TestGame.exe");
    CHECK_EQ(second_game->app_id, "200");
    CHECK_EQ(second_game->executable.filename().string(), "SecondGame.exe");
    CHECK_EQ(pokemon_game->app_id, "900");
    CHECK_EQ(pokemon_game->executable.filename().wstring(),
             pokemon_wide + L".exe");
    CHECK_EQ(satisfactory->app_id, "1000");
    CHECK_EQ(satisfactory->executable.filename().string(),
             "FactoryGameSteam.exe");

    vultra::config::ConfigStore store(root / "config.json", root / "profiles");
    const auto first = vultra::launcher::ImportDiscoveredGames(store, discovery);
    CHECK_EQ(first.imported, 4u);
    CHECK_EQ(first.skipped, 0u);
    CHECK(first.errors.empty());
    CHECK_EQ(store.profiles().size(), static_cast<size_t>(4));
    for (const auto& profile : store.profiles()) {
        CHECK(profile.notes.find("Steam app") != std::string::npos);
    }

    // A stored profile with forward slashes and a different case must still be
    // recognized as the same executable.
    vultra::config::GameProfile duplicate;
    duplicate.id = "duplicate-slash";
    duplicate.name = "Duplicate Slash";
    std::string slash_path = vultra::platform::Utf8FromWide(
        test_game->executable.wstring());
    std::replace(slash_path.begin(), slash_path.end(), '\\', '/');
    duplicate.executable = slash_path;
    std::string error;
    CHECK(store.SaveProfile(duplicate, &error));

    const auto second = vultra::launcher::ImportDiscoveredGames(store, discovery);
    CHECK_EQ(second.imported, 0u);
    CHECK_EQ(second.skipped, 4u);
    CHECK_EQ(store.profiles().size(), static_cast<size_t>(5));

    const fs::path malformed = root / "malformed";
    CHECK(write(malformed / "steamapps" / "libraryfolders.vdf",
                "\"libraryfolders\"\n{\n  \"0\"\n  {\n    \"path\" \"" +
                    vdf_path(malformed) + "\"\n  }\n}\n"));
    CHECK(write(malformed / "steamapps" / "appmanifest_999.acf",
                "\"AppState\" { \"appid\" \"999\""));
    const auto bad = vultra::launcher::DiscoverSteamLibrary(malformed);
    CHECK(bad.steam_found);
    CHECK(bad.games.empty());
    CHECK(!bad.warnings.empty());

    fs::remove_all(root, ec);
}

VULTRA_TEST(platform_utf8_roundtrip_and_files) {
    const std::string original = "Vultra test \xE2\x9C\x93 \xC3\xA9";
    const std::wstring wide = vultra::platform::WideFromUtf8(original);
    CHECK(!wide.empty());
    CHECK_EQ(vultra::platform::Utf8FromWide(wide), original);

    const auto unique = std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const auto path = std::filesystem::temp_directory_path() /
                      ("vultra-test-file-" + unique + ".txt");
    const std::string content = "line one\nline two \xE2\x9C\x93\n";
    CHECK(vultra::platform::WriteTextFile(path, content));
    const auto read = vultra::platform::ReadTextFile(path);
    CHECK(read.has_value());
    CHECK_EQ(*read, content);
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

VULTRA_TEST(version_is_populated) {
    CHECK(!vultra::VersionString().empty());
    CHECK(vultra::BuildInfoSummary().find("Vultra") != std::string::npos);
}

VULTRA_TEST(report_json_shape) {
    vultra::bench::SuiteResult suite;
    suite.tool_version = std::string(vultra::VersionString());
    suite.timestamp_utc = "2026-01-01T00:00:00Z";
    suite.host_name = "test";
    suite.cpu = "test cpu";
    suite.os = "test os";
    suite.gpus.push_back(vultra::bench::GpuRunInfo{});
    suite.gpus[0].name = "Test GPU";
    suite.gpus[0].selected = true;
    suite.gpus[0].usable = true;
    suite.gpus[0].participated = true;
    suite.gpus[0].queue_summary = "graphics family 0 (1 queues)";
    suite.gpus[0].features = {"external-memory-win32"};

    vultra::bench::BenchmarkResult compute;
    compute.kind = "compute";
    compute.success = true;
    compute.status = "validated";
    compute.message = "byte-exact";
    compute.width = 1280;
    compute.height = 720;
    compute.distributed = true;
    compute.distributed_validated = true;
    compute.single.executed = true;
    compute.single.median_wall_ms = 10.0;
    compute.single.checksum = 0x1234;
    compute.multi.executed = true;
    compute.multi.median_wall_ms = 5.0;
    compute.multi.checksum = 0x1234;
    compute.speedup = 2.0;
    compute.weights = {0.6, 0.4};
    compute.tiles = {{0, 0, 432}, {1, 432, 288}};
    compute.participating_gpus = {0, 1};
    compute.mismatched_pixels = 0;
    suite.benchmarks.push_back(compute);
    suite.multi_gpu_requested = true;
    suite.width = 1280;
    suite.height = 720;
    suite.iterations = 5;
    suite.compute_passes = 64;
    suite.render_passes = 16;
    suite.render_layers = 8;
    suite.seed = 0x1337;
    CHECK(suite.all_valid());
    CHECK(suite.distributed_validated());

    const std::string text = vultra::json::Serialize(suite.ToJson(), true);
    std::string error;
    const auto parsed = vultra::json::Parse(text, &error);
    CHECK(parsed.has_value());
    CHECK(parsed->Find("summary") != nullptr);
    CHECK_EQ(parsed->Find("schema")->AsUInt32(), 2u);
    CHECK(parsed->Find("summary")->Find("all_valid")->AsBool());
    CHECK(parsed->Find("summary")->Find("distributed_validated")->AsBool());
    CHECK(parsed->Find("workload") != nullptr);
    CHECK_EQ(parsed->Find("workload")->Find("compute_passes")->AsUInt32(), 64u);
    CHECK_EQ(parsed->Find("workload")->Find("render_passes")->AsUInt32(), 16u);
    CHECK(parsed->Find("summary")->Find("compute_speedup")->AsDouble() == 2.0);
    CHECK_EQ(parsed->Find("benchmarks")->AsArray().size(), static_cast<size_t>(1));
    const auto* gpu_json = parsed->Find("gpus")->AsArray().front().Find("usable");
    CHECK(gpu_json && gpu_json->AsBool());
    CHECK(parsed->Find("gpus")->AsArray().front().Find("participated")->AsBool());
    CHECK_EQ(parsed->Find("benchmarks")->AsArray().front().Find("participating_gpus")->AsArray().size(),
             static_cast<size_t>(2));

    vultra::bench::BenchmarkResult mismatch = compute;
    mismatch.success = false;
    mismatch.status = "mismatch";
    vultra::bench::SuiteResult failed;
    failed.multi_gpu_requested = true;
    failed.benchmarks.push_back(mismatch);
    CHECK(!failed.all_valid());

    // A requested-but-skipped distributed run must not validate.
    vultra::bench::BenchmarkResult skipped = compute;
    skipped.success = false;
    skipped.status = "distributed-skipped";
    skipped.distributed = false;
    skipped.distributed_validated = false;
    vultra::bench::SuiteResult incomplete;
    incomplete.multi_gpu_requested = true;
    incomplete.benchmarks.push_back(skipped);
    CHECK(!incomplete.all_valid());
    CHECK(!incomplete.distributed_validated());

    // With multi-GPU explicitly disabled, a completed single-GPU run is valid.
    vultra::bench::BenchmarkResult single = compute;
    single.status = "single-gpu-only";
    single.distributed = false;
    single.distributed_validated = false;
    vultra::bench::SuiteResult single_suite;
    single_suite.multi_gpu_requested = false;
    single_suite.benchmarks.push_back(single);
    CHECK(single_suite.all_valid());
    CHECK(!single_suite.distributed_validated());
}

VULTRA_TEST(report_scheduler_json_and_enforced_skip) {
    vultra::bench::BenchmarkResult result;
    result.kind = "render";
    result.success = true;
    result.status = "distributed-skipped-scheduler";
    result.message = "scheduler selected the single-GPU plan";
    result.single.executed = true;
    result.single.median_wall_ms = 5.0;
    result.single.checksum = 0x42;
    result.distributed = false;
    result.distributed_validated = false;
    result.scheduler_used = true;
    result.scheduler_target = "balanced";
    result.scheduler_selected_distributed = false;
    result.scheduler_skipped = true;
    result.scheduler_single_ms = 5.5;
    result.scheduler_distributed_ms = 8.0;
    result.scheduler_improvement = -0.3125;
    result.scheduler_reason = "single GPU: distributed is slower";
    result.scheduler_primary_gpu = 0;
    result.scheduler_gpu_indices = {0, 2};
    result.scheduler_link_mib_s = {15031.0, 50.0};
    result.scheduler_latency_ms = {0.15, 0.25};

    vultra::bench::SuiteResult suite;
    suite.multi_gpu_requested = true;
    suite.benchmarks.push_back(result);
    CHECK(suite.all_valid());
    CHECK(!suite.distributed_validated());

    const std::string text = vultra::json::Serialize(suite.ToJson(), true);
    std::string error;
    const auto parsed = vultra::json::Parse(text, &error);
    CHECK(parsed.has_value());
    const auto* scheduler =
        parsed->Find("benchmarks")->AsArray().front().Find("scheduler");
    CHECK(scheduler != nullptr);
    CHECK_EQ(scheduler->Find("target")->AsString(), "balanced");
    CHECK_EQ(scheduler->Find("primary_gpu")->AsUInt32(), 0u);
    CHECK(!scheduler->Find("selected_distributed")->AsBool());
    CHECK(scheduler->Find("skipped")->AsBool());
    CHECK_EQ(scheduler->Find("gpu_indices")->AsArray().size(),
             static_cast<size_t>(2));
    CHECK_EQ(scheduler->Find("link_mib_per_s")->AsArray().size(),
             static_cast<size_t>(2));
    CHECK_EQ(scheduler->Find("latency_ms")->AsArray().size(),
             static_cast<size_t>(2));

    vultra::bench::BenchmarkResult plain = result;
    plain.scheduler_used = false;
    vultra::bench::SuiteResult plain_suite;
    plain_suite.multi_gpu_requested = false;
    plain_suite.benchmarks.push_back(plain);
    const auto plain_json = vultra::json::Parse(
        vultra::json::Serialize(plain_suite.ToJson(), true), &error);
    CHECK(plain_json.has_value());
    CHECK(plain_json->Find("benchmarks")
              ->AsArray()
              .front()
              .Find("scheduler") == nullptr);
}

VULTRA_TEST(benchmark_gpu_index_validation) {
    const uint32_t valid[] = {0, 2};
    const uint32_t invalid[] = {0, 9};
    CHECK(vultra::bench::ValidateGpuIndices(valid, 3, nullptr));
    std::string error;
    CHECK(!vultra::bench::ValidateGpuIndices(invalid, 3, &error));
    CHECK(error.find("9") != std::string::npos);
    CHECK(!vultra::bench::ValidateGpuIndices(valid, 2, &error));
}

VULTRA_TEST(cli_rejects_out_of_range_scheduler_gpu) {
    const auto executable = vultra::paths::BenchmarkExecutable();
    CHECK(vultra::platform::FileExists(executable));
    const auto result = vultra::platform::RunProcess(
        executable,
        {L"--benchmark", L"render", L"--width", L"640", L"--height", L"360",
         L"--gpus", L"9", L"--scheduler-cost-model"},
        120000, vultra::paths::ExecutableDir());
    CHECK(result.launched);
    CHECK(!result.timed_out);
    // Headless machines can fail before argument validation because Vulkan
    // enumeration is empty; accept that as a skip of the crash-path check.
    if (result.exit_code == 2 &&
        result.stderr_text.find("No Vulkan GPUs found") !=
            std::string::npos) {
        return;
    }
    CHECK_EQ(result.exit_code, 2);
    CHECK(result.stderr_text.find("requested GPU index 9 is not usable") !=
          std::string::npos);
}

VULTRA_TEST(instanced_replay_report_shape) {
    vultra::translate::CapturedDrawReplayResult result;
    result.success = true;
    result.outcome = "instanced-replay-validated";
    result.draw_type = "DrawInstanced";
    result.vertex_count = 6;
    result.instance_count = 3;
    result.start_instance = 0;
    result.width = 640;
    result.height = 360;
    result.pixels_match = true;
    result.max_delta = 0;
    result.mismatched_pixels = 0;
    result.reference_checksum = 0xb4475d7c25a9e625ull;
    result.rendered_checksum = result.reference_checksum;

    const auto json = vultra::translate::CapturedDrawReplayToJson(
        result, "test build", "2026-01-01T00:00:00Z");
    const auto text = vultra::json::Serialize(json, true);
    std::string error;
    const auto parsed = vultra::json::Parse(text, &error);
    CHECK(parsed.has_value());
    CHECK_EQ(parsed->Find("draw_type")->AsString(), "DrawInstanced");
    CHECK_EQ(parsed->Find("vertex_count")->AsUInt32(), 6u);
    CHECK_EQ(parsed->Find("instance_count")->AsUInt32(), 3u);
    CHECK_EQ(parsed->Find("start_instance")->AsUInt32(), 0u);
    CHECK_EQ(parsed->Find("outcome")->AsString(),
             "instanced-replay-validated");
    CHECK(parsed->Find("pixels_match")->AsBool());
}

VULTRA_TEST(instanced_replay_indirect_report_shape) {
    vultra::translate::CapturedDrawReplayResult result;
    result.success = true;
    result.outcome = "instanced-replay-validated";
    result.draw_type = "DrawIndexedInstancedIndirect";
    result.index_count = 6;
    result.indirect = true;
    result.indirect_bytes = 20;
    result.instance_count = 3;
    result.width = 640;
    result.height = 360;
    result.pixels_match = true;
    result.reference_checksum = 0xb4475d7c25a9e625ull;
    result.rendered_checksum = result.reference_checksum;

    const auto json = vultra::translate::CapturedDrawReplayToJson(
        result, "test build", "2026-01-01T00:00:00Z");
    const auto text = vultra::json::Serialize(json, true);
    std::string error;
    const auto parsed = vultra::json::Parse(text, &error);
    CHECK(parsed.has_value());
    CHECK_EQ(parsed->Find("draw_type")->AsString(),
             "DrawIndexedInstancedIndirect");
    CHECK(parsed->Find("indirect")->AsBool());
    CHECK_EQ(parsed->Find("indirect_bytes")->AsUInt32(), 20u);
    CHECK_EQ(parsed->Find("index_count")->AsUInt32(), 6u);
}

VULTRA_TEST(instanced_replay_draw_indirect_report_shape) {
    vultra::translate::CapturedDrawReplayResult result;
    result.success = true;
    result.outcome = "instanced-replay-validated";
    result.draw_type = "DrawInstancedIndirect";
    result.vertex_count = 6;
    result.start_vertex = 0;
    result.indirect = true;
    result.indirect_bytes = 16;
    result.instance_count = 3;
    result.width = 640;
    result.height = 360;
    result.pixels_match = true;
    result.reference_checksum = 0xb4475d7c25a9e625ull;
    result.rendered_checksum = result.reference_checksum;

    const auto json = vultra::translate::CapturedDrawReplayToJson(
        result, "test build", "2026-01-01T00:00:00Z");
    const auto text = vultra::json::Serialize(json, true);
    std::string error;
    const auto parsed = vultra::json::Parse(text, &error);
    CHECK(parsed.has_value());
    CHECK_EQ(parsed->Find("draw_type")->AsString(), "DrawInstancedIndirect");
    CHECK(parsed->Find("indirect")->AsBool());
    CHECK_EQ(parsed->Find("indirect_bytes")->AsUInt32(), 16u);
    CHECK_EQ(parsed->Find("vertex_count")->AsUInt32(), 6u);
    CHECK_EQ(parsed->Find("start_vertex")->AsUInt32(), 0u);
}

VULTRA_TEST(instanced_replay_rejects_unsupported_capture) {
    const auto directory =
        std::filesystem::temp_directory_path() /
        ("vultra-instanced-reject-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    CHECK(!ec);

    CHECK(vultra::platform::WriteTextFile(
        directory / "manifest.txt",
        "draw_index=0 type=Draw vertex_count=6 instances=1 start_instance=0 "
        "rtv_format=28 rtv_width=640 rtv_height=360\n"));
    auto result = vultra::translate::RunCapturedInstancedReplay(
        vultra::platform::Utf8FromWide(directory.wstring()), false);
    CHECK_EQ(result.outcome, std::string("unsupported-instanced-capture"));
    CHECK(!result.success);

    const std::string indirect_vertices_prefix =
        "draw_index=0 type=DrawInstancedIndirect vertex_count=6 "
        "start_vertex=0 instances=3 start_instance=0 ";
    const std::string indirect_vertices_state =
        "stride=0 vb_offset=0 vb_bytes=0 ib_format=0 ib_offset=0 ib_bytes=0 "
        "input_elements=0 viewport=0,0,640x360 topology=4 rtv_format=28 "
        "rtv_width=640 rtv_height=360 rtv_samples=1 rtv_ok=1 rtv_count=1 "
        "blend=0 write_mask=15 src_blend=2 dest_blend=1 blend_op=1 "
        "src_blend_alpha=2 dest_blend_alpha=1 blend_op_alpha=1 depth=0 "
        "depth_write=0 depth_func=8 fill=3 cull=1 scissor=0 texture_ok=0 "
        "stencil=0 sample_mask=4294967295 vs=0x0 ps=0x0\n";
    CHECK(vultra::platform::WriteTextFile(
        directory / "manifest.txt",
        indirect_vertices_prefix + indirect_vertices_state));
    result = vultra::translate::RunCapturedInstancedReplay(
        vultra::platform::Utf8FromWide(directory.wstring()), false);
    CHECK_EQ(result.outcome, std::string("unsupported-instanced-capture"));
    CHECK(result.error.find("indirect capture requires") != std::string::npos);

    CHECK(vultra::platform::WriteTextFile(
        directory / "manifest.txt",
        "draw_index=0 type=DrawInstanced vertex_count=6 instances=3 "
        "start_vertex=0 start_instance=0 rtv_format=28 rtv_width=640 "
        "rtv_height=360 indirect_bytes=20\n"));
    result = vultra::translate::RunCapturedInstancedReplay(
        vultra::platform::Utf8FromWide(directory.wstring()), false);
    CHECK_EQ(result.outcome, std::string("unsupported-instanced-capture"));
    CHECK(result.error.find("indirect_bytes is nonzero") !=
          std::string::npos);

    CHECK(vultra::platform::WriteTextFile(
        directory / "manifest.txt",
        "draw_index=0 type=DrawInstanced vertex_count=6x instances=3 "
        "start_vertex=0 start_instance=0 rtv_format=28 rtv_width=640 "
        "rtv_height=360\n"));
    result = vultra::translate::RunCapturedInstancedReplay(
        vultra::platform::Utf8FromWide(directory.wstring()), false);
    CHECK_EQ(result.outcome, std::string("unsupported-instanced-capture"));
    CHECK(result.error.find("missing required fields") != std::string::npos);

    CHECK(vultra::platform::WriteTextFile(
        directory / "manifest.txt",
        "draw_index=0 type=DrawInstanced vertex_count=6 instances=0 "
        "start_vertex=0 start_instance=0 rtv_format=28 rtv_width=640 "
        "rtv_height=360\n"));
    result = vultra::translate::RunCapturedInstancedReplay(
        vultra::platform::Utf8FromWide(directory.wstring()), false);
    CHECK_EQ(result.outcome, std::string("unsupported-instanced-capture"));
    CHECK(result.error.find("invalid extent or count") != std::string::npos);

    CHECK(vultra::platform::WriteTextFile(
        directory / "manifest.txt",
        "draw_index=0 type=DrawInstanced vertex_count=6 instances=3 "
        "start_vertex=0 start_instance=0 rtv_format=28 rtv_width=640 "
        "rtv_height=360\n"));
    result = vultra::translate::RunCapturedInstancedReplay(
        vultra::platform::Utf8FromWide(directory.wstring()), false);
    CHECK_EQ(result.outcome, std::string("unsupported-instanced-capture"));
    CHECK(result.error.find("missing state fields") != std::string::npos);

    CHECK(vultra::platform::WriteTextFile(
        directory / "manifest.txt",
        "draw_index=0 type=DrawIndexedInstanced index_count=6 start_index=0 "
        "base_vertex=0 vertex_count=0 start_vertex=0 instances=3 "
        "start_instance=0 stride=0 vb_offset=0 vb_bytes=0 ib_format=57 "
        "ib_offset=0 ib_bytes=12 input_elements=0 viewport=0,0,640x360 "
        "topology=4 rtv_format=28 rtv_width=640 rtv_height=360 "
        "rtv_samples=1 rtv_ok=1 rtv_count=1 blend=0 write_mask=15 "
        "src_blend=2 dest_blend=1 blend_op=1 src_blend_alpha=2 "
        "dest_blend_alpha=1 blend_op_alpha=1 depth=0 depth_write=0 "
        "depth_func=8 fill=3 cull=1 scissor=0 texture_ok=0 stencil=0 "
        "sample_mask=4294967295 vs=0x0 ps=0x0\n"));
    {
        std::ofstream ib(directory / "ib.bin", std::ios::binary);
        const uint8_t wrong[12] = {6, 0, 7, 0, 8, 0, 9, 0, 10, 0, 11, 0};
        ib.write(reinterpret_cast<const char*>(wrong), sizeof(wrong));
        CHECK(ib.good());
    }
    result = vultra::translate::RunCapturedInstancedReplay(
        vultra::platform::Utf8FromWide(directory.wstring()), false);
    CHECK_EQ(result.outcome, std::string("unsupported-instanced-capture"));
    CHECK(result.error.find("synthetic 0..5 index buffer") != std::string::npos);

    {
        std::ofstream ib(directory / "ib.bin", std::ios::binary);
        const uint8_t correct[12] = {0, 0, 1, 0, 2, 0, 3, 0, 4, 0, 5, 0};
        ib.write(reinterpret_cast<const char*>(correct), sizeof(correct));
        CHECK(ib.good());
    }
    const std::string indirect_prefix =
        "draw_index=0 type=DrawIndexedInstancedIndirect index_count=6 "
        "start_index=0 base_vertex=0 vertex_count=0 start_vertex=0 "
        "instances=3 start_instance=0 ";
    const std::string indirect_state =
        "stride=0 vb_offset=0 vb_bytes=0 ib_format=57 ib_offset=0 ib_bytes=12 "
        "input_elements=0 viewport=0,0,640x360 topology=4 rtv_format=28 "
        "rtv_width=640 rtv_height=360 rtv_samples=1 rtv_ok=1 rtv_count=1 "
        "blend=0 write_mask=15 src_blend=2 dest_blend=1 blend_op=1 "
        "src_blend_alpha=2 dest_blend_alpha=1 blend_op_alpha=1 depth=0 "
        "depth_write=0 depth_func=8 fill=3 cull=1 scissor=0 texture_ok=0 "
        "stencil=0 sample_mask=4294967295 vs=0x0 ps=0x0\n";
    CHECK(vultra::platform::WriteTextFile(
        directory / "manifest.txt", indirect_prefix + indirect_state));
    result = vultra::translate::RunCapturedInstancedReplay(
        vultra::platform::Utf8FromWide(directory.wstring()), false);
    CHECK_EQ(result.outcome, std::string("unsupported-instanced-capture"));
    CHECK(result.error.find("indirect capture requires") != std::string::npos);

    CHECK(vultra::platform::WriteTextFile(
        directory / "manifest.txt",
        indirect_prefix + "indirect=1 indirect_bytes=20 " + indirect_state));
    result = vultra::translate::RunCapturedInstancedReplay(
        vultra::platform::Utf8FromWide(directory.wstring()), false);
    CHECK_EQ(result.outcome, std::string("unsupported-instanced-capture"));
    CHECK(result.error.find("indirect_args.bin is missing") !=
          std::string::npos);

    {
        std::ofstream args(directory / "indirect_args.bin", std::ios::binary);
        const uint32_t wrong[5] = {6, 4, 0, 0, 0};
        args.write(reinterpret_cast<const char*>(wrong), sizeof(wrong));
        CHECK(args.good());
    }
    result = vultra::translate::RunCapturedInstancedReplay(
        vultra::platform::Utf8FromWide(directory.wstring()), false);
    CHECK_EQ(result.outcome, std::string("unsupported-instanced-capture"));
    CHECK(result.error.find("does not match the manifest") !=
          std::string::npos);

    std::filesystem::remove(directory / "indirect_args.bin", ec);
    CHECK(vultra::platform::WriteTextFile(
        directory / "manifest.txt",
        indirect_vertices_prefix + "indirect=1 indirect_bytes=16 " +
            indirect_vertices_state));
    result = vultra::translate::RunCapturedInstancedReplay(
        vultra::platform::Utf8FromWide(directory.wstring()), false);
    CHECK_EQ(result.outcome, std::string("unsupported-instanced-capture"));
    CHECK(result.error.find("indirect_args.bin is missing") !=
          std::string::npos);

    {
        std::ofstream args(directory / "indirect_args.bin", std::ios::binary);
        const uint32_t wrong[4] = {6, 3, 1, 0};
        args.write(reinterpret_cast<const char*>(wrong), sizeof(wrong));
        CHECK(args.good());
    }
    result = vultra::translate::RunCapturedInstancedReplay(
        vultra::platform::Utf8FromWide(directory.wstring()), false);
    CHECK_EQ(result.outcome, std::string("unsupported-instanced-capture"));
    CHECK(result.error.find("does not match the manifest") !=
          std::string::npos);

    {
        std::ofstream args(directory / "indirect_args.bin", std::ios::binary);
        const uint32_t oversized[5] = {6, 3, 0, 0, 0};
        args.write(reinterpret_cast<const char*>(oversized),
                   sizeof(oversized));
        CHECK(args.good());
    }
    result = vultra::translate::RunCapturedInstancedReplay(
        vultra::platform::Utf8FromWide(directory.wstring()), false);
    CHECK_EQ(result.outcome, std::string("unsupported-instanced-capture"));
    CHECK(result.error.find("wrong size") != std::string::npos);

    {
        std::ofstream args(directory / "indirect_args.bin", std::ios::binary);
        const uint32_t correct[4] = {6, 3, 0, 0};
        args.write(reinterpret_cast<const char*>(correct), sizeof(correct));
        CHECK(args.good());
    }
    result = vultra::translate::RunCapturedInstancedReplay(
        vultra::platform::Utf8FromWide(directory.wstring()), false, -1, -1,
        -1, 3);
    CHECK_EQ(result.outcome, std::string("instanced-replay-failed"));
    CHECK(result.error.find("index-count override") != std::string::npos);
    result = vultra::translate::RunCapturedInstancedReplay(
        vultra::platform::Utf8FromWide(directory.wstring()), false, -1, -1,
        -1, -1, 7);
    CHECK_EQ(result.outcome, std::string("instanced-replay-failed"));
    CHECK(result.error.find("vertex-count override") != std::string::npos);
    result = vultra::translate::RunCapturedInstancedReplay(
        vultra::platform::Utf8FromWide(directory.wstring()), false, 0);
    CHECK_EQ(result.outcome, std::string("instanced-replay-failed"));
    CHECK(result.error.find("instance count is out of range") !=
          std::string::npos);

    CHECK(vultra::platform::WriteTextFile(
        directory / "manifest.txt",
        "draw_index=0 type=DrawInstancedIndirect vertex_count=6 "
        "instances=3 start_instance=0 indirect=1 indirect_bytes=16 " +
            indirect_vertices_state));
    result = vultra::translate::RunCapturedInstancedReplay(
        vultra::platform::Utf8FromWide(directory.wstring()), false);
    CHECK_EQ(result.outcome, std::string("unsupported-instanced-capture"));
    CHECK(result.error.find("missing required fields") != std::string::npos);

    CHECK(vultra::platform::WriteTextFile(
        directory / "manifest.txt",
        "draw_index=0 type=DrawInstancedIndirect vertex_count=6 "
        "start_vertex=1 instances=3 start_instance=0 indirect=1 "
        "indirect_bytes=16 " +
            indirect_vertices_state));
    result = vultra::translate::RunCapturedInstancedReplay(
        vultra::platform::Utf8FromWide(directory.wstring()), false);
    CHECK_EQ(result.outcome, std::string("unsupported-instanced-capture"));
    CHECK(result.error.find("start_vertex 0") != std::string::npos);

    CHECK(vultra::platform::WriteTextFile(
        directory / "manifest.txt",
        indirect_vertices_prefix + "indirect=0 indirect_bytes=0 " +
            indirect_vertices_state));
    result = vultra::translate::RunCapturedInstancedReplay(
        vultra::platform::Utf8FromWide(directory.wstring()), false);
    CHECK_EQ(result.outcome, std::string("unsupported-instanced-capture"));
    CHECK(result.error.find("indirect capture requires") != std::string::npos);

    std::string junk_state = indirect_vertices_state;
    const auto vs_pos = junk_state.find("vs=0x0");
    CHECK(vs_pos != std::string::npos);
    if (vs_pos != std::string::npos) {
        junk_state.replace(vs_pos, 6, "vs=0junk");
    }
    CHECK(vultra::platform::WriteTextFile(
        directory / "manifest.txt",
        indirect_vertices_prefix + "indirect=1 indirect_bytes=16 " +
            junk_state));
    result = vultra::translate::RunCapturedInstancedReplay(
        vultra::platform::Utf8FromWide(directory.wstring()), false);
    CHECK_EQ(result.outcome, std::string("unsupported-instanced-capture"));
    CHECK(result.error.find("synthetic shader pair") != std::string::npos);
    std::filesystem::remove_all(directory, ec);
}

VULTRA_TEST(dxbc_spirv_rejects_non_dxbc) {
    vultra::translate::DxbcSpirvRequest request;
    request.dxbc = {'N', 'O', 'P', 'E', 0, 0, 0, 0};
    const auto result = vultra::translate::TranslateDxbcToSpirv(request);
    CHECK_EQ(result.outcome, std::string("invalid-input"));
    CHECK(result.error.find("DXBC") != std::string::npos);
}

VULTRA_TEST(spirv_strip_denorm_flush_32) {
    const auto to_bytes = [](const std::vector<uint32_t>& words) {
        std::vector<uint8_t> bytes(words.size() * sizeof(uint32_t));
        std::memcpy(bytes.data(), words.data(), bytes.size());
        return bytes;
    };
    const auto to_words = [](const std::vector<uint8_t>& bytes) {
        std::vector<uint32_t> words(bytes.size() / sizeof(uint32_t));
        std::memcpy(words.data(), bytes.data(), bytes.size());
        return words;
    };
    const auto has_capability = [](const std::vector<uint32_t>& words,
                                   uint32_t capability) {
        for (size_t i = 5; i < words.size();) {
            const uint32_t instruction = words[i];
            const uint32_t length = instruction >> 16;
            if (length == 0 || i + length > words.size()) return false;
            if ((instruction & 0xFFFFu) == 17u && length >= 2 &&
                words[i + 1] == capability) {
                return true;
            }
            i += length;
        }
        return false;
    };
    const auto has_execution_mode = [](const std::vector<uint32_t>& words,
                                       uint32_t mode, uint32_t width) {
        for (size_t i = 5; i < words.size();) {
            const uint32_t instruction = words[i];
            const uint32_t length = instruction >> 16;
            if (length == 0 || i + length > words.size()) return false;
            if ((instruction & 0xFFFFu) == 16u && length >= 4 &&
                words[i + 2] == mode && words[i + 3] == width) {
                return true;
            }
            i += length;
        }
        return false;
    };

    // A 32-bit flush is the only denorm mode: capability and mode both go.
    std::vector<uint32_t> only32 = {
        0x07230203u, 0x00010600u, 0u, 64u, 0u,
        (2u << 16) | 17u, 1u,              // OpCapability Shader
        (2u << 16) | 17u, 4465u,           // OpCapability DenormFlushToZero
        (4u << 16) | 16u, 7u, 4460u, 32u,  // OpExecutionMode ... 32
    };
    auto bytes = to_bytes(only32);
    bool changed = false;
    CHECK(vultra::translate::StripDenormFlushToZero32(&bytes, &changed));
    CHECK(changed);
    auto words = to_words(bytes);
    CHECK_EQ(words[0], 0x07230203u);
    CHECK(!has_capability(words, 4465u));
    CHECK(!has_execution_mode(words, 4460u, 32u));
    CHECK(has_capability(words, 1u));

    // A 64-bit flush remains: keep the capability, remove only the 32-bit mode.
    std::vector<uint32_t> mixed = {
        0x07230203u, 0x00010600u, 0u, 64u, 0u,
        (2u << 16) | 17u, 1u,
        (2u << 16) | 17u, 4465u,
        (4u << 16) | 16u, 7u, 4460u, 32u,
        (4u << 16) | 16u, 7u, 4460u, 64u,
    };
    bytes = to_bytes(mixed);
    changed = false;
    CHECK(vultra::translate::StripDenormFlushToZero32(&bytes, &changed));
    CHECK(changed);
    words = to_words(bytes);
    CHECK(has_capability(words, 4465u));
    CHECK(!has_execution_mode(words, 4460u, 32u));
    CHECK(has_execution_mode(words, 4460u, 64u));

    std::vector<uint8_t> malformed = {1, 2, 3};
    changed = false;
    CHECK(!vultra::translate::StripDenormFlushToZero32(&malformed, &changed));
    CHECK(!changed);

    std::vector<uint32_t> noop = {
        0x07230203u, 0x00010600u, 0u, 64u, 0u,
        (2u << 16) | 17u, 1u,
    };
    bytes = to_bytes(noop);
    changed = false;
    CHECK(vultra::translate::StripDenormFlushToZero32(&bytes, &changed));
    CHECK(!changed);
    CHECK_EQ(bytes.size(), noop.size() * sizeof(uint32_t));

    std::vector<uint32_t> capability_only = {
        0x07230203u, 0x00010600u, 0u, 64u, 0u,
        (2u << 16) | 17u, 4465u,
    };
    bytes = to_bytes(capability_only);
    changed = false;
    CHECK(vultra::translate::StripDenormFlushToZero32(&bytes, &changed));
    CHECK(!changed);
    words = to_words(bytes);
    CHECK(has_capability(words, 4465u));

    std::vector<uint32_t> truncated = {
        0x07230203u, 0x00010600u, 0u, 64u, 0u,
        (4u << 16) | 16u, 7u,
    };
    bytes = to_bytes(truncated);
    changed = false;
    CHECK(!vultra::translate::StripDenormFlushToZero32(&bytes, &changed));
    CHECK(!changed);

    std::vector<uint32_t> non_magic = only32;
    non_magic[0] = 0u;
    bytes = to_bytes(non_magic);
    changed = false;
    CHECK(!vultra::translate::StripDenormFlushToZero32(&bytes, &changed));
    CHECK(!changed);
}

VULTRA_TEST(spirv_remap_descriptor_set) {
    const auto to_bytes = [](const std::vector<uint32_t>& words) {
        std::vector<uint8_t> bytes(words.size() * sizeof(uint32_t));
        std::memcpy(bytes.data(), words.data(), bytes.size());
        return bytes;
    };
    std::vector<uint32_t> words = {
        0x07230203u, 0x00010600u, 0u, 64u, 0u,
        (4u << 16) | 71u, 1u, 34u, 0u,  // %1 DescriptorSet 0
        (4u << 16) | 71u, 2u, 34u, 1u,  // %2 DescriptorSet 1
        (4u << 16) | 71u, 1u, 33u, 0u,  // %1 Binding 0
    };
    auto bytes = to_bytes(words);
    bool changed = false;
    CHECK(vultra::translate::RemapDescriptorSet(&bytes, 0u, 1u, &changed));
    CHECK(changed);
    std::vector<uint32_t> remapped(words.size());
    std::memcpy(remapped.data(), bytes.data(), bytes.size());
    CHECK_EQ(remapped[8], 1u);
    CHECK_EQ(remapped[12], 1u);
    CHECK_EQ(remapped[16], 0u);

    changed = false;
    CHECK(vultra::translate::RemapDescriptorSet(&bytes, 2u, 3u, &changed));
    CHECK(!changed);

    std::vector<uint8_t> malformed = {1, 2, 3};
    changed = false;
    CHECK(!vultra::translate::RemapDescriptorSet(&malformed, 0u, 1u, &changed));
    CHECK(!changed);

    changed = false;
    CHECK(!vultra::translate::RemapDescriptorSet(nullptr, 0u, 1u, &changed));
    CHECK(!changed);

    bytes = to_bytes(words);
    changed = false;
    CHECK(vultra::translate::RemapDescriptorSet(&bytes, 1u, 1u, &changed));
    CHECK(!changed);

    std::vector<uint32_t> truncated = {
        0x07230203u, 0x00010600u, 0u, 64u, 0u,
        (4u << 16) | 71u, 1u, 34u,
    };
    bytes = to_bytes(truncated);
    changed = false;
    CHECK(!vultra::translate::RemapDescriptorSet(&bytes, 0u, 1u, &changed));
    CHECK(!changed);

    std::vector<uint32_t> non_magic = words;
    non_magic[0] = 0u;
    bytes = to_bytes(non_magic);
    changed = false;
    CHECK(!vultra::translate::RemapDescriptorSet(&bytes, 0u, 1u, &changed));
    CHECK(!changed);
}

VULTRA_TEST(dxbc_spirv_reports_missing_backend_for_captured_dxbc) {
    const auto path = vultra::paths::ExecutableDir().parent_path().parent_path() /
                      "docs/benchmarks/2026-12-08-mrt-synthetic-vs.dxbc";
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    CHECK(input.good());
    const auto size = input.tellg();
    CHECK(size > 0);
    input.seekg(0, std::ios::beg);
    vultra::translate::DxbcSpirvRequest request;
    request.dxbc.resize(static_cast<size_t>(size));
    input.read(reinterpret_cast<char*>(request.dxbc.data()),
               static_cast<std::streamsize>(request.dxbc.size()));
    CHECK(input.good() || input.eof());
    request.profile = "vs_5_0";

    const ScopedEnv backend(
        "VULTRA_DXBC_SPIRV_BACKEND",
        vultra::platform::Utf8FromWide(
            (vultra::paths::ExecutableDir() / "no-such-dxbc-backend.exe")
                .wstring()));
    const auto result = vultra::translate::TranslateDxbcToSpirv(request);
    CHECK_EQ(result.outcome, std::string("unsupported-backend"));
    CHECK(result.error.find("configured backend does not exist") !=
          std::string::npos);
    CHECK_EQ(result.input_bytes, static_cast<uint32_t>(size));
    CHECK_EQ(result.input_checksum, 0xc24cda9fb6e606e2ull);
    CHECK(result.searched.find("vkd3d-compiler") != std::string::npos);
}

VULTRA_TEST(dxbc_spirv_accepts_checked_mock_backend) {
    const auto mock = vultra::paths::ExecutableDir() /
                      "vultra_mock_dxbc_backend.exe";
    CHECK(vultra::platform::FileExists(mock));
    const ScopedEnv backend(
        "VULTRA_DXBC_SPIRV_BACKEND",
        vultra::platform::Utf8FromWide(mock.wstring()));
    const ScopedEnv args("VULTRA_DXBC_SPIRV_ARGS",
                         "valid {input} {output}");
    vultra::translate::DxbcSpirvRequest request;
    request.dxbc = {'D', 'X', 'B', 'C', 0, 0, 0, 0};
    request.profile = "vs_5_0";
    const auto result = vultra::translate::TranslateDxbcToSpirv(request);
    CHECK(result.success);
    CHECK_EQ(result.outcome, std::string("translated"));
    CHECK_EQ(result.output_bytes, 20u);
    CHECK_EQ(result.spirv.size(), 20u);
    CHECK_EQ(result.output_checksum, 0x0806a8c99179cfc2ull);
    CHECK(result.backend_name.find("vultra_mock_dxbc_backend") !=
          std::string::npos);
    CHECK(result.backend_arguments.find("valid") != std::string::npos);
    CHECK(result.duration_ms >= 0.0);
}

VULTRA_TEST(dxbc_spirv_rejects_bad_backend_results) {
    const auto mock = vultra::paths::ExecutableDir() /
                      "vultra_mock_dxbc_backend.exe";
    CHECK(vultra::platform::FileExists(mock));
    vultra::translate::DxbcSpirvRequest request;
    request.dxbc = {'D', 'X', 'B', 'C', 1, 2, 3, 4};
    {
        const ScopedEnv backend(
            "VULTRA_DXBC_SPIRV_BACKEND",
            vultra::platform::Utf8FromWide(mock.wstring()));
        const ScopedEnv args("VULTRA_DXBC_SPIRV_ARGS",
                             "garbage {input} {output}");
        const auto result = vultra::translate::TranslateDxbcToSpirv(request);
        CHECK_EQ(result.outcome, std::string("invalid-output"));
        CHECK(result.error.find("SPIR-V magic") != std::string::npos);
    }
    {
        const ScopedEnv backend(
            "VULTRA_DXBC_SPIRV_BACKEND",
            vultra::platform::Utf8FromWide(mock.wstring()));
        const ScopedEnv args("VULTRA_DXBC_SPIRV_ARGS",
                             "empty {input} {output}");
        const auto result = vultra::translate::TranslateDxbcToSpirv(request);
        CHECK_EQ(result.outcome, std::string("invalid-output"));
        CHECK(result.error.find("no SPIR-V output file") != std::string::npos);
    }
    {
        const ScopedEnv backend(
            "VULTRA_DXBC_SPIRV_BACKEND",
            vultra::platform::Utf8FromWide(mock.wstring()));
        const ScopedEnv args("VULTRA_DXBC_SPIRV_ARGS",
                             "fail {input} {output}");
        const auto result = vultra::translate::TranslateDxbcToSpirv(request);
        CHECK_EQ(result.outcome, std::string("backend-failed"));
        CHECK(result.error.find("code 7") != std::string::npos);
    }
}

VULTRA_TEST(dxbc_spirv_default_backend_arguments) {
    const auto directory =
        std::filesystem::temp_directory_path() /
        ("vultra-dxbc-defaults-" + std::to_string(GetCurrentProcessId()) + "-" +
         vultra::paths::TimestampForFilename());
    std::error_code ec;
    std::filesystem::remove_all(directory, ec);
    std::filesystem::create_directories(directory, ec);
    CHECK(!ec);
    const auto mock = vultra::paths::ExecutableDir() /
                      "vultra_mock_dxbc_backend.exe";
    CHECK(vultra::platform::FileExists(mock));
    vultra::translate::DxbcSpirvRequest request;
    request.dxbc = {'D', 'X', 'B', 'C', 1, 2, 3, 4};

    const auto dxbc = directory / "dxbc_compiler.exe";
    const auto vkd3d = directory / "vkd3d-compiler.exe";
    CHECK(std::filesystem::copy_file(
        mock, dxbc, std::filesystem::copy_options::overwrite_existing, ec));
    CHECK(!ec);
    CHECK(std::filesystem::copy_file(
        mock, vkd3d, std::filesystem::copy_options::overwrite_existing, ec));
    CHECK(!ec);
    {
        const ScopedEnv backend(
            "VULTRA_DXBC_SPIRV_BACKEND",
            vultra::platform::Utf8FromWide(dxbc.wstring()));
        const ScopedEnv args("VULTRA_DXBC_SPIRV_ARGS", "");
        const auto result = vultra::translate::TranslateDxbcToSpirv(request);
        CHECK(result.success);
        const auto spv = result.backend_arguments.find(" --spv ");
        CHECK(spv != std::string::npos);
        const auto input = result.backend_arguments.find("shader.dxbc");
        const auto output = result.backend_arguments.find("shader.spv");
        CHECK(input != std::string::npos);
        CHECK(output != std::string::npos);
        CHECK(input < spv);
        CHECK(spv < output);
        CHECK(result.backend_arguments.rfind("-b ", 0) != 0);
    }
    {
        const ScopedEnv backend(
            "VULTRA_DXBC_SPIRV_BACKEND",
            vultra::platform::Utf8FromWide(vkd3d.wstring()));
        const ScopedEnv args("VULTRA_DXBC_SPIRV_ARGS", "");
        const auto result = vultra::translate::TranslateDxbcToSpirv(request);
        CHECK(result.success);
        CHECK(result.backend_arguments.rfind("-b spirv-binary -o ", 0) == 0);
        const auto output = result.backend_arguments.find("shader.spv");
        const auto input = result.backend_arguments.find("shader.dxbc");
        CHECK(output != std::string::npos);
        CHECK(input != std::string::npos);
        CHECK(output < input);
        CHECK(result.backend_arguments.find("--spv") == std::string::npos);
    }
    const auto run_path_case = [&](const wchar_t* name, const char* expected) {
        const auto path_dir = directory / (std::wstring(name) + L"-only");
        std::error_code path_ec;
        std::filesystem::create_directories(path_dir, path_ec);
        CHECK(!path_ec);
        const auto backend_copy = path_dir / name;
        CHECK(std::filesystem::copy_file(
            mock, backend_copy,
            std::filesystem::copy_options::overwrite_existing, path_ec));
        CHECK(!path_ec);
        const ScopedEnv backend("VULTRA_DXBC_SPIRV_BACKEND", "");
        const ScopedEnv args("VULTRA_DXBC_SPIRV_ARGS", "");
        const ScopedEnv path(
            "PATH", vultra::platform::Utf8FromWide(path_dir.wstring()));
        const auto result = vultra::translate::TranslateDxbcToSpirv(request);
        CHECK(result.success);
        CHECK(result.backend_name == vultra::platform::Utf8FromWide(name));
        CHECK(result.backend_arguments.find(expected) != std::string::npos);
    };
    run_path_case(L"vkd3d-compiler.exe", "spirv-binary");
    run_path_case(L"dxbc_compiler.exe", "--spv");
    run_path_case(L"dxbc-spirv.exe", "--spv");
    std::filesystem::remove_all(directory, ec);
}

VULTRA_TEST(dxbc_spirv_timeout) {
    const auto mock = vultra::paths::ExecutableDir() /
                      "vultra_mock_dxbc_backend.exe";
    CHECK(vultra::platform::FileExists(mock));
    vultra::translate::DxbcSpirvRequest request;
    request.dxbc = {'D', 'X', 'B', 'C', 1, 2, 3, 4};
    request.timeout_ms = 100;
    const ScopedEnv backend(
        "VULTRA_DXBC_SPIRV_BACKEND",
        vultra::platform::Utf8FromWide(mock.wstring()));
    const ScopedEnv args("VULTRA_DXBC_SPIRV_ARGS",
                         "timeout {input} {output}");
    const auto result = vultra::translate::TranslateDxbcToSpirv(request);
    CHECK_EQ(result.outcome, std::string("backend-timeout"));
    CHECK(result.error.find("100 ms") != std::string::npos);
}

VULTRA_TEST(dxbc_spirv_rejects_bad_spirv_headers) {
    const auto mock = vultra::paths::ExecutableDir() /
                      "vultra_mock_dxbc_backend.exe";
    CHECK(vultra::platform::FileExists(mock));
    vultra::translate::DxbcSpirvRequest request;
    request.dxbc = {'D', 'X', 'B', 'C', 1, 2, 3, 4};
    const auto run = [&](const char* mode, const char* expected) {
        const ScopedEnv backend(
            "VULTRA_DXBC_SPIRV_BACKEND",
            vultra::platform::Utf8FromWide(mock.wstring()));
        const ScopedEnv args(
            "VULTRA_DXBC_SPIRV_ARGS",
            std::string(mode) + " {input} {output}");
        const auto result = vultra::translate::TranslateDxbcToSpirv(request);
        CHECK_EQ(result.outcome, std::string("invalid-output"));
        CHECK(result.error.find(expected) != std::string::npos);
    };
    run("short", "shorter than a SPIR-V header");
    run("bad-bound", "zero SPIR-V bound");
    run("bad-schema", "nonzero SPIR-V schema");
}

VULTRA_TEST(dxbc_spirv_canonicalizes_pixel_bindings) {
    constexpr uint32_t kOpDecorate = 71;
    constexpr uint32_t kDecorationBinding = 33;
    constexpr uint32_t kDecorationDescriptorSet = 34;
    std::vector<uint32_t> words = {
        0x07230203u, 0x00010000u, 0u, 32u, 0u,
        (2u << 16) | 17u, 1u,                                  // OpCapability Shader
        (3u << 16) | 14u, 0u, 1u,                              // OpMemoryModel
        (5u << 16) | 15u, 4u, 30u, 0x6e69616du, 0u,          // OpEntryPoint Fragment %30 "main"
        (3u << 16) | 16u, 30u, 7u,                             // OpExecutionMode OriginUpperLeft
        (3u << 16) | 5u, 20u, 0x00306263u,                     // OpName %20 "cb0"
        (3u << 16) | 5u, 21u, 0x00003073u,                     // OpName %21 "s0"
        (3u << 16) | 5u, 22u, 0x00003074u,                     // OpName %22 "t0"
        (3u << 16) | 5u, 23u, 0x00003173u,                     // OpName %23 "s1"
        (3u << 16) | 5u, 24u, 0x00003174u,                     // OpName %24 "t1"
        (3u << 16) | kOpDecorate, 10u, 2u,                     // Block
        (5u << 16) | 72u, 10u, 0u, 35u, 0u,                    // Member 0 Offset 0
        (4u << 16) | kOpDecorate, 20u, kDecorationDescriptorSet, 0u,
        (4u << 16) | kOpDecorate, 20u, kDecorationBinding, 0u,
        (4u << 16) | kOpDecorate, 21u, kDecorationDescriptorSet, 0u,
        (4u << 16) | kOpDecorate, 21u, kDecorationBinding, 1u,
        (4u << 16) | kOpDecorate, 22u, kDecorationDescriptorSet, 0u,
        (4u << 16) | kOpDecorate, 22u, kDecorationBinding, 2u,
        (4u << 16) | kOpDecorate, 23u, kDecorationDescriptorSet, 0u,
        (4u << 16) | kOpDecorate, 23u, kDecorationBinding, 3u,
        (4u << 16) | kOpDecorate, 24u, kDecorationDescriptorSet, 0u,
        (4u << 16) | kOpDecorate, 24u, kDecorationBinding, 4u,
        (2u << 16) | 19u, 2u,                                  // OpTypeVoid
        (3u << 16) | 33u, 3u, 2u,                              // OpTypeFunction
        (3u << 16) | 22u, 4u, 32u,                             // OpTypeFloat
        (4u << 16) | 23u, 5u, 4u, 4u,                          // OpTypeVector v4float
        (9u << 16) | 25u, 6u, 4u, 1u, 0u, 0u, 0u, 1u, 0u,      // OpTypeImage
        (2u << 16) | 26u, 7u,                                  // OpTypeSampler
        (4u << 16) | 32u, 8u, 0u, 6u,                          // ptr UniformConstant image
        (4u << 16) | 32u, 9u, 0u, 7u,                          // ptr UniformConstant sampler
        (3u << 16) | 30u, 10u, 5u,                             // OpTypeStruct
        (4u << 16) | 32u, 11u, 2u, 10u,                        // ptr Uniform struct
        (4u << 16) | 59u, 11u, 20u, 2u,                        // OpVariable cb
        (4u << 16) | 59u, 9u, 21u, 0u,                         // OpVariable s0
        (4u << 16) | 59u, 8u, 22u, 0u,                         // OpVariable t0
        (4u << 16) | 59u, 9u, 23u, 0u,                         // OpVariable s1
        (4u << 16) | 59u, 8u, 24u, 0u,                         // OpVariable t1
        (5u << 16) | 54u, 2u, 30u, 0u, 3u,                     // OpFunction
        (2u << 16) | 248u, 31u,                                // OpLabel
        (1u << 16) | 253u,                                     // OpReturn
        (1u << 16) | 56u,                                      // OpFunctionEnd
    };
    const auto decoration_value = [](const std::vector<uint32_t>& module,
                                     uint32_t id, uint32_t decoration) {
        for (size_t i = 5; i < module.size();) {
            const uint32_t instruction = module[i];
            const uint32_t count = instruction >> 16;
            if (count == 0 || i + count > module.size()) return 0xffffffffu;
            if ((instruction & 0xffffu) == kOpDecorate && count >= 4 &&
                module[i + 1] == id && module[i + 2] == decoration) {
                return module[i + 3];
            }
            i += count;
        }
        return 0xffffffffu;
    };
    std::vector<uint8_t> bytes(words.size() * sizeof(uint32_t));
    std::memcpy(bytes.data(), words.data(), bytes.size());
    vultra::translate::ExternalStageBindingCounts counts;
    bool changed = false;
    CHECK(vultra::translate::CanonicalizeExternalPixelBindings(
        &bytes, &counts, &changed));
    CHECK(changed);
    CHECK_EQ(counts.uniform_buffers, 1u);
    CHECK_EQ(counts.samplers, 2u);
    CHECK_EQ(counts.images, 2u);
    std::vector<uint32_t> remapped(bytes.size() / sizeof(uint32_t));
    std::memcpy(remapped.data(), bytes.data(), bytes.size());
    CHECK_EQ(decoration_value(remapped, 20, kDecorationDescriptorSet), 1u);
    CHECK_EQ(decoration_value(remapped, 20, kDecorationBinding), 0u);
    CHECK_EQ(decoration_value(remapped, 21, kDecorationDescriptorSet), 1u);
    CHECK_EQ(decoration_value(remapped, 21, kDecorationBinding), 4u);
    CHECK_EQ(decoration_value(remapped, 23, kDecorationBinding), 5u);
    CHECK_EQ(decoration_value(remapped, 22, kDecorationBinding), 12u);
    CHECK_EQ(decoration_value(remapped, 24, kDecorationBinding), 13u);

    // A second pass must be idempotent.
    changed = true;
    CHECK(vultra::translate::CanonicalizeExternalPixelBindings(
        &bytes, &counts, &changed));
    CHECK(!changed);

    // A PS constant register beyond cb3 cannot be supplied by the capture
    // and must be rejected. The backend names resources by register, so rename
    // cb0 to cb4 rather than editing the declaration binding.
    std::vector<uint32_t> bad = words;
    for (size_t i = 5; i < bad.size();) {
        const uint32_t instruction = bad[i];
        const uint32_t count = instruction >> 16;
        if ((instruction & 0xffffu) == 5u && count >= 3 &&
            bad[i + 1] == 20u) {
            bad[i + 2] = 0x00346263u;  // "cb4"
            break;
        }
        i += count;
    }
    std::vector<uint8_t> bad_bytes(bad.size() * sizeof(uint32_t));
    std::memcpy(bad_bytes.data(), bad.data(), bad_bytes.size());
    CHECK(!vultra::translate::CanonicalizeExternalPixelBindings(
        &bad_bytes, nullptr, nullptr));

    std::vector<uint8_t> short_module(16, 0);
    CHECK(!vultra::translate::CanonicalizeExternalPixelBindings(
        &short_module, nullptr, nullptr));

    const auto canonicalize = [](std::vector<uint32_t> variant) {
        std::vector<uint8_t> variant_bytes(variant.size() * sizeof(uint32_t));
        std::memcpy(variant_bytes.data(), variant.data(), variant_bytes.size());
        return vultra::translate::CanonicalizeExternalPixelBindings(
            &variant_bytes, nullptr, nullptr);
    };
    // Missing OpName for s0.
    {
        auto variant = words;
        for (size_t i = 5; i < variant.size();) {
            const uint32_t instruction = variant[i];
            const uint32_t count = instruction >> 16;
            if ((instruction & 0xffffu) == 5u && variant[i + 1] == 21u) {
                variant[i + 1] = 99u;
                break;
            }
            i += count;
        }
        CHECK(!canonicalize(std::move(variant)));
    }
    // Uniform variable in StorageBuffer storage (SSBO/UAV).
    {
        auto variant = words;
        for (size_t i = 5; i < variant.size();) {
            const uint32_t instruction = variant[i];
            const uint32_t count = instruction >> 16;
            if ((instruction & 0xffffu) == 59u && count >= 4 &&
                variant[i + 2] == 20u) {
                variant[i + 3] = 12u;
                break;
            }
            i += count;
        }
        CHECK(!canonicalize(std::move(variant)));
    }
    // Storage image (Sampled=2).
    {
        auto variant = words;
        for (size_t i = 5; i < variant.size();) {
            const uint32_t instruction = variant[i];
            const uint32_t count = instruction >> 16;
            if ((instruction & 0xffffu) == 25u && count >= 9 &&
                variant[i + 1] == 6u) {
                variant[i + 7] = 2u;
                break;
            }
            i += count;
        }
        CHECK(!canonicalize(std::move(variant)));
    }
    // Partial set/binding pair: remove s0's Binding decoration.
    {
        auto variant = words;
        for (size_t i = 5; i < variant.size();) {
            const uint32_t instruction = variant[i];
            const uint32_t count = instruction >> 16;
            if ((instruction & 0xffffu) == 71u && count >= 4 &&
                variant[i + 1] == 21u && variant[i + 2] == 33u) {
                variant[i + 2] = 999u;
                break;
            }
            i += count;
        }
        CHECK(!canonicalize(std::move(variant)));
    }
    // Descriptor set above 1.
    {
        auto variant = words;
        for (size_t i = 5; i < variant.size();) {
            const uint32_t instruction = variant[i];
            const uint32_t count = instruction >> 16;
            if ((instruction & 0xffffu) == 71u && count >= 4 &&
                variant[i + 1] == 21u && variant[i + 2] == 34u) {
                variant[i + 3] = 2u;
                break;
            }
            i += count;
        }
        CHECK(!canonicalize(std::move(variant)));
    }
    // The vertex canonicalizer rejects a module with samplers/images.
    {
        std::vector<uint8_t> vertex_bytes(words.size() * sizeof(uint32_t));
        std::memcpy(vertex_bytes.data(), words.data(), vertex_bytes.size());
        CHECK(!vultra::translate::CanonicalizeExternalVertexBindings(
            &vertex_bytes, nullptr, nullptr));
    }
    // A uniform-only vertex module is canonicalized by cb register.
    {
        std::vector<uint32_t> vertex_words(words.begin(), words.begin() + 5);
        for (size_t i = 5; i < words.size();) {
            const uint32_t instruction = words[i];
            const uint32_t count = instruction >> 16;
            const uint32_t opcode = instruction & 0xffffu;
            bool keep = true;
            if (opcode == 71u && count >= 3 && words[i + 1] >= 21u &&
                words[i + 1] <= 24u) {
                keep = false;
            } else if (opcode == 5u && count >= 3 && words[i + 1] >= 21u &&
                       words[i + 1] <= 24u) {
                keep = false;
            } else if (opcode == 59u && count >= 4 && words[i + 2] >= 21u &&
                       words[i + 2] <= 24u) {
                keep = false;
            }
            if (keep) {
                vertex_words.insert(vertex_words.end(), words.begin() + i,
                                    words.begin() + i + count);
            }
            i += count;
        }
        std::vector<uint8_t> vertex_bytes(vertex_words.size() *
                                          sizeof(uint32_t));
        std::memcpy(vertex_bytes.data(), vertex_words.data(),
                    vertex_bytes.size());
        vultra::translate::ExternalStageBindingCounts vertex_counts;
        bool vertex_changed = false;
        CHECK(vultra::translate::CanonicalizeExternalVertexBindings(
            &vertex_bytes, &vertex_counts, &vertex_changed));
        CHECK_EQ(vertex_counts.uniform_buffers, 1u);
        CHECK_EQ(vertex_counts.uniform_mask, 1u);

        // A cb2-only module maps to binding 2 and reports the mask/size.
        auto cb2_words = vertex_words;
        for (size_t i = 5; i < cb2_words.size();) {
            const uint32_t instruction = cb2_words[i];
            const uint32_t count = instruction >> 16;
            if ((instruction & 0xffffu) == 5u && cb2_words[i + 1] == 20u) {
                cb2_words[i + 2] = 0x00326263u;  // "cb2"
                break;
            }
            i += count;
        }
        std::vector<uint8_t> cb2_bytes(cb2_words.size() * sizeof(uint32_t));
        std::memcpy(cb2_bytes.data(), cb2_words.data(), cb2_bytes.size());
        vultra::translate::ExternalStageBindingCounts cb2_counts;
        CHECK(vultra::translate::CanonicalizeExternalVertexBindings(
            &cb2_bytes, &cb2_counts, nullptr));
        CHECK_EQ(cb2_counts.uniform_mask, 4u);
        CHECK_EQ(cb2_counts.required_uniform_bytes[2], 16u);
    }
}

VULTRA_TEST(dxbc_spirv_enumerates_vertex_inputs) {
    std::vector<uint32_t> words = {
        0x07230203u, 0x00010000u, 0u, 41u, 0u,
        (2u << 16) | 17u, 1u,                                  // OpCapability Shader
        (3u << 16) | 14u, 0u, 1u,                              // OpMemoryModel
        (5u << 16) | 15u, 0u, 30u, 0x6e69616du, 0u,          // OpEntryPoint Vertex %30 "main"
        (5u << 16) | 5u, 40u, 0x49534f50u, 0x4e4f4954u, 0u,  // OpName %40 "POSITION"
        (4u << 16) | 71u, 40u, 30u, 0u,                        // OpDecorate %40 Location 0
        (2u << 16) | 19u, 2u,                                  // OpTypeVoid
        (3u << 16) | 33u, 3u, 2u,                              // OpTypeFunction
        (3u << 16) | 22u, 4u, 32u,                             // OpTypeFloat
        (4u << 16) | 23u, 5u, 4u, 4u,                          // OpTypeVector v4float
        (4u << 16) | 32u, 6u, 1u, 5u,                          // ptr Input v4float
        (4u << 16) | 59u, 6u, 40u, 1u,                         // OpVariable %40 Input
        (5u << 16) | 54u, 2u, 30u, 0u, 3u,                     // OpFunction
        (2u << 16) | 248u, 31u,                                // OpLabel
        (1u << 16) | 253u,                                     // OpReturn
        (1u << 16) | 56u,                                      // OpFunctionEnd
    };
    std::vector<uint8_t> bytes(words.size() * sizeof(uint32_t));
    std::memcpy(bytes.data(), words.data(), bytes.size());
    std::vector<vultra::translate::ExternalVertexInput> inputs;
    std::string error;
    CHECK(vultra::translate::EnumerateExternalVertexInputs(bytes, &inputs,
                                                           &error));
    CHECK_EQ(inputs.size(), static_cast<size_t>(1));
    CHECK_EQ(inputs[0].location, 0u);
    CHECK_EQ(inputs[0].name, std::string("POSITION"));

    // An input without an OpName must fail closed.
    std::vector<uint32_t> unnamed = words;
    for (size_t i = 5; i < unnamed.size();) {
        const uint32_t instruction = unnamed[i];
        const uint32_t count = instruction >> 16;
        if ((instruction & 0xffffu) == 5u && unnamed[i + 1] == 40u) {
            unnamed[i + 1] = 99u;
            break;
        }
        i += count;
    }
    std::vector<uint8_t> unnamed_bytes(unnamed.size() * sizeof(uint32_t));
    std::memcpy(unnamed_bytes.data(), unnamed.data(), unnamed_bytes.size());
    CHECK(!vultra::translate::EnumerateExternalVertexInputs(
        unnamed_bytes, nullptr, nullptr));
}

VULTRA_TEST(dxbc_spirv_cli_translates_with_mock_backend) {
    const auto mock = vultra::paths::ExecutableDir() /
                      "vultra_mock_dxbc_backend.exe";
    CHECK(vultra::platform::FileExists(mock));
    const auto input = vultra::paths::ExecutableDir().parent_path().parent_path() /
                       "docs/benchmarks/2026-12-08-mrt-synthetic-vs.dxbc";
    CHECK(vultra::platform::FileExists(input));
    const auto directory =
        std::filesystem::temp_directory_path() /
        ("vultra-dxbc-cli-" + std::to_string(GetCurrentProcessId()) + "-" +
         vultra::paths::TimestampForFilename());
    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    CHECK(!ec);
    const auto output = directory / "shader.spv";
    const auto report = directory / "report.json";
    const ScopedEnv backend(
        "VULTRA_DXBC_SPIRV_BACKEND",
        vultra::platform::Utf8FromWide(mock.wstring()));
    const ScopedEnv args("VULTRA_DXBC_SPIRV_ARGS",
                         "valid {input} {output}");
    const auto process = vultra::platform::RunProcess(
        vultra::paths::ExecutableDir() / "vultra_dxbc_spirv.exe",
        {L"--input", input.wstring(), L"--output", output.wstring(),
         L"--json", report.wstring()},
        30000);
    CHECK(process.launched);
    CHECK(!process.timed_out);
    CHECK_EQ(process.exit_code, 0);
    CHECK(vultra::platform::FileExists(output));
    CHECK(vultra::platform::FileExists(report));
    const auto text = vultra::platform::ReadTextFile(report);
    CHECK(text.has_value());
    CHECK(text->find("\"translated\"") != std::string::npos);
    std::filesystem::remove_all(directory, ec);
}

VULTRA_TEST(dxbc_spirv_cli_rejects_colliding_paths) {
    const auto mock = vultra::paths::ExecutableDir() /
                      "vultra_mock_dxbc_backend.exe";
    CHECK(vultra::platform::FileExists(mock));
    const auto input = vultra::paths::ExecutableDir().parent_path().parent_path() /
                       "docs/benchmarks/2026-12-08-mrt-synthetic-vs.dxbc";
    CHECK(vultra::platform::FileExists(input));
    const auto directory =
        std::filesystem::temp_directory_path() /
        ("vultra-dxbc-collision-" + std::to_string(GetCurrentProcessId()) +
         "-" + vultra::paths::TimestampForFilename());
    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    CHECK(!ec);
    const ScopedEnv backend(
        "VULTRA_DXBC_SPIRV_BACKEND",
        vultra::platform::Utf8FromWide(mock.wstring()));
    const ScopedEnv args("VULTRA_DXBC_SPIRV_ARGS",
                         "valid {input} {output}");
    const auto collision = directory / "collision.bin";
    {
        const auto process = vultra::platform::RunProcess(
            vultra::paths::ExecutableDir() / "vultra_dxbc_spirv.exe",
            {L"--input", input.wstring(), L"--output", collision.wstring(),
             L"--json", collision.wstring()},
            30000);
        CHECK(process.launched);
        CHECK_EQ(process.exit_code, 2);
        CHECK(!vultra::platform::FileExists(collision));
    }
    {
        const auto copy = directory / "shader.dxbc";
        std::filesystem::copy_file(input, copy,
                                   std::filesystem::copy_options::overwrite_existing,
                                   ec);
        CHECK(!ec);
        const auto before = std::filesystem::file_size(copy, ec);
        CHECK(!ec);
        const auto process = vultra::platform::RunProcess(
            vultra::paths::ExecutableDir() / "vultra_dxbc_spirv.exe",
            {L"--input", copy.wstring(), L"--output", copy.wstring()},
            30000);
        CHECK(process.launched);
        CHECK_EQ(process.exit_code, 2);
        const auto after = std::filesystem::file_size(copy, ec);
        CHECK(!ec);
        CHECK_EQ(before, after);
    }
    std::filesystem::remove_all(directory, ec);
}

VULTRA_TEST(gpu_split_compute_family_is_usable) {
    vultra::gpu::GpuInfo info;
    info.physical_device = reinterpret_cast<VkPhysicalDevice>(1);
    info.graphics_family = 0;
    info.compute_family = 1;
    info.timestamp_valid_bits = 64;
    info.api_version = VK_API_VERSION_1_1;
    vultra::gpu::QueueFamilyInfo graphics;
    graphics.index = 0;
    graphics.queue_count = 1;
    graphics.flags = VK_QUEUE_GRAPHICS_BIT;
    graphics.timestamp_valid_bits = 64;
    vultra::gpu::QueueFamilyInfo compute;
    compute.index = 1;
    compute.queue_count = 1;
    compute.flags = VK_QUEUE_COMPUTE_BIT;
    compute.timestamp_valid_bits = 64;
    info.queue_families = {graphics, compute};
    CHECK(info.usable_for_benchmark());

    // A split compute family without timestamps is only usable when the
    // graphics family can execute compute as the fallback.
    compute.timestamp_valid_bits = 0;
    info.queue_families = {graphics, compute};
    CHECK(!info.usable_for_benchmark());
    graphics.flags = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
    info.queue_families = {graphics, compute};
    CHECK(info.usable_for_benchmark());

    // A graphics-only device with no compute-capable family is not usable even
    // though compute_family aliases graphics.
    vultra::gpu::GpuInfo no_compute;
    no_compute.physical_device = reinterpret_cast<VkPhysicalDevice>(1);
    no_compute.graphics_family = 0;
    no_compute.compute_family = 0;
    no_compute.timestamp_valid_bits = 64;
    no_compute.api_version = VK_API_VERSION_1_1;
    vultra::gpu::QueueFamilyInfo graphics_only;
    graphics_only.index = 0;
    graphics_only.queue_count = 1;
    graphics_only.flags = VK_QUEUE_GRAPHICS_BIT;
    graphics_only.timestamp_valid_bits = 64;
    no_compute.queue_families = {graphics_only};
    CHECK(!no_compute.usable_for_benchmark());

    // The production selector prefers a dedicated compute-only family when it
    // has timestamps, otherwise falls back to the first compute family.
    vultra::gpu::QueueFamilyInfo graphics_with_compute;
    graphics_with_compute.index = 0;
    graphics_with_compute.flags = VK_QUEUE_GRAPHICS_BIT |
                                  VK_QUEUE_COMPUTE_BIT;
    graphics_with_compute.timestamp_valid_bits = 64;
    vultra::gpu::QueueFamilyInfo dedicated_compute;
    dedicated_compute.index = 2;
    dedicated_compute.flags = VK_QUEUE_COMPUTE_BIT;
    dedicated_compute.timestamp_valid_bits = 64;
    CHECK_EQ(vultra::gpu::SelectComputeQueueFamily(
                 {graphics_with_compute, dedicated_compute}, 0),
             2u);
    dedicated_compute.timestamp_valid_bits = 0;
    CHECK_EQ(vultra::gpu::SelectComputeQueueFamily(
                 {graphics_with_compute, dedicated_compute}, 0),
             0u);
}

VULTRA_TEST(gpu_sort_prefers_stable_pci_order) {
    std::vector<vultra::gpu::GpuInfo> gpus(2);
    gpus[0].index = 0;
    gpus[0].has_pci_bus_info = true;
    gpus[0].pci_bus = 5;
    gpus[1].index = 1;
    gpus[1].has_pci_bus_info = true;
    gpus[1].pci_bus = 1;
    vultra::bench::SortGpusForBenchmark(gpus);
    CHECK_EQ(gpus[0].index, 1u);
    CHECK_EQ(gpus[1].index, 0u);
}

VULTRA_TEST(bridge_support_json_shape) {
    vultra::bench::BridgeGpuSupport gpu;
    gpu.index = 1;
    gpu.name = "Test GPU";
    gpu.buffer_opaque_win32.queried = true;
    gpu.buffer_opaque_win32.features =
        VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT | VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT;
    gpu.buffer_opaque_win32.compatible_handle_types = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
    gpu.buffer_opaque_win32.export_from_imported_handle_types =
        VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
    gpu.semaphore_opaque_win32.queried = true;
    gpu.semaphore_opaque_win32.features = VK_EXTERNAL_SEMAPHORE_FEATURE_EXPORTABLE_BIT;

    const auto report = vultra::bench::BridgeSupportToJson({gpu}, "test build", "2026-01-01T00:00:00Z");
    CHECK_EQ(report.Find("schema")->AsUInt32(), 1u);
    CHECK_EQ(report.Find("gpus")->AsArray().size(), static_cast<size_t>(1));
    const auto& gpu_json = report.Find("gpus")->AsArray().front();
    CHECK_EQ(gpu_json.Find("index")->AsUInt32(), 1u);
    CHECK(gpu_json.Find("buffer_opaque_win32")->Find("queried")->AsBool());
    CHECK_EQ(gpu_json.Find("buffer_opaque_win32")->Find("features")->AsArray().size(),
             static_cast<size_t>(2));
    CHECK_EQ(gpu_json.Find("buffer_opaque_win32")->Find("compatible_handle_types")->AsArray().size(),
             static_cast<size_t>(1));
    CHECK(gpu_json.Find("semaphore_opaque_win32")->Find("queried")->AsBool());
}

VULTRA_TEST(bridge_transfer_json_shape) {
    vultra::bench::BridgeTransferResult result;
    result.attempted = true;
    result.setup_complete = true;
    result.success = true;
    result.handle_exported = true;
    result.handle_valid = true;
    result.handle_imported = true;
    result.content_match = true;
    result.source_index = 2;
    result.destination_index = 2;
    result.source_name = "Source";
    result.destination_name = "Destination";
    result.bytes = 4096;
    result.iterations = 3;
    result.validation_enabled = true;
    result.outcome = "external-validated";
    result.external_median_ms = 1.5;
    result.external_mib_per_s = 2.5;
    result.cpu_median_ms = 3.5;
    result.cpu_mib_per_s = 1.5;
    result.cpu_baseline_measured = true;

    const auto report = vultra::bench::BridgeTransferToJson(result, "test build", "2026-01-01T00:00:00Z");
    CHECK_EQ(report.Find("schema")->AsUInt32(), 1u);
    CHECK(report.Find("success")->AsBool());
    CHECK_EQ(report.Find("outcome")->AsString(), "external-validated");
    CHECK(report.Find("content_match")->AsBool());
    CHECK_EQ(report.Find("source_index")->AsUInt32(), 2u);
    CHECK_EQ(report.Find("bytes")->AsUInt64(), 4096ull);
    CHECK_EQ(report.Find("iterations")->AsUInt32(), 3u);
    CHECK(report.Find("validation_enabled")->AsBool());
    CHECK_EQ(report.Find("external_mib_per_s")->AsDouble(), 2.5);

    vultra::bench::BridgeTransferResult fallback = result;
    fallback.success = false;
    fallback.outcome = "fallback-only";
    fallback.handle_imported = false;
    fallback.content_match = false;
    fallback.fallback_used = true;
    fallback.fallback_valid = true;
    fallback.error = "import failed";
    const auto fallback_report =
        vultra::bench::BridgeTransferToJson(fallback, "test build", "2026-01-01T00:00:00Z");
    CHECK(!fallback_report.Find("success")->AsBool());
    CHECK_EQ(fallback_report.Find("outcome")->AsString(), "fallback-only");
    CHECK(fallback_report.Find("fallback_used")->AsBool());
    CHECK(fallback_report.Find("fallback_valid")->AsBool());
    CHECK_EQ(fallback_report.Find("error")->AsString(), "import failed");
}

VULTRA_TEST(host_bridge_json_shape) {
    vultra::bench::HostBridgeResult result;
    result.attempted = true;
    result.setup_complete = true;
    result.success = true;
    result.content_match = true;
    result.source_index = 1;
    result.destination_index = 0;
    result.source_name = "Source";
    result.destination_name = "Destination";
    result.bytes = 4096;
    result.iterations = 3;
    result.completed_iterations = 3;
    result.warmup_iterations = 1;
    result.validation_enabled = true;
    result.readback_median_ms = 1.0;
    result.upload_median_ms = 1.5;
    result.host_copy_median_ms = 0.5;
    result.total_median_ms = 3.0;
    result.readback_mib_per_s = 2.0;
    result.upload_mib_per_s = 1.75;
    result.host_copy_mib_per_s = 1.5;
    result.mib_per_s = 1.25;
    result.outcome = "host-staged-validated";

    const auto report = vultra::bench::HostBridgeToJson(result, "test build", "2026-01-01T00:00:00Z");
    CHECK_EQ(report.Find("schema")->AsUInt32(), 1u);
    CHECK_EQ(report.Find("mechanism")->AsString(), "host-staged");
    CHECK_EQ(report.Find("pair_kind")->AsString(), "cross-physical-device");
    CHECK(report.Find("success")->AsBool());
    CHECK_EQ(report.Find("outcome")->AsString(), "host-staged-validated");
    CHECK_EQ(report.Find("source_index")->AsUInt32(), 1u);
    CHECK_EQ(report.Find("destination_index")->AsUInt32(), 0u);
    CHECK_EQ(report.Find("bytes")->AsUInt64(), 4096ull);
    CHECK_EQ(report.Find("iterations")->AsUInt32(), 3u);
    CHECK_EQ(report.Find("completed_iterations")->AsUInt32(), 3u);
    CHECK_EQ(report.Find("warmup_iterations")->AsUInt32(), 1u);
    CHECK(report.Find("content_match")->AsBool());
    CHECK_EQ(report.Find("readback_mib_per_s")->AsDouble(), 2.0);
    CHECK_EQ(report.Find("upload_mib_per_s")->AsDouble(), 1.75);
    CHECK_EQ(report.Find("host_copy_mib_per_s")->AsDouble(), 1.5);
    CHECK_EQ(report.Find("mib_per_s")->AsDouble(), 1.25);
}

VULTRA_TEST(host_bridge_failure_json) {
    vultra::bench::HostBridgeResult result;
    result.attempted = false;
    result.outcome = "unsupported";
    result.error = "host bridge requires two distinct usable GPUs";

    const auto report = vultra::bench::HostBridgeToJson(result, "test build", "2026-01-01T00:00:00Z");
    CHECK(!report.Find("attempted")->AsBool());
    CHECK(!report.Find("success")->AsBool());
    CHECK_EQ(report.Find("mechanism")->AsString(), "none");
    CHECK_EQ(report.Find("pair_kind")->AsString(), "none");
    CHECK_EQ(report.Find("completed_iterations")->AsUInt32(), 0u);
    CHECK_EQ(report.Find("outcome")->AsString(), "unsupported");
    CHECK_EQ(report.Find("error")->AsString(), "host bridge requires two distinct usable GPUs");
    CHECK(report.Find("note")->AsString().find("not a peer-to-peer") != std::string::npos);
}

VULTRA_TEST(host_memory_bridge_json_shape) {
    vultra::bench::HostMemoryBridgeResult result;
    result.attempted = true;
    result.setup_complete = true;
    result.success = true;
    result.content_match = true;
    result.host_content_match = true;
    result.destination_content_match = true;
    result.source_index = 1;
    result.destination_index = 2;
    result.source_name = "Source";
    result.destination_name = "Destination";
    result.bytes = 4096;
    result.iterations = 3;
    result.completed_iterations = 3;
    result.warmup_iterations = 1;
    result.host_alignment = 4096;
    result.source_memory_type = 3;
    result.destination_memory_type = 4;
    result.validation_enabled = true;
    result.write_median_ms = 0.25;
    result.read_median_ms = 0.75;
    result.total_median_ms = 1.0;
    result.write_mib_per_s = 16.0;
    result.read_mib_per_s = 5.33;
    result.mib_per_s = 4.0;
    result.outcome = "shared-host-memory-validated";

    const auto report =
        vultra::bench::HostMemoryBridgeToJson(result, "test build", "2026-01-01T00:00:00Z");
    CHECK_EQ(report.Find("tool")->AsString(), "vultra_bridge_host_memory");
    CHECK_EQ(report.Find("schema")->AsUInt32(), 1u);
    CHECK_EQ(report.Find("mechanism")->AsString(), "shared-host-memory");
    CHECK_EQ(report.Find("pair_kind")->AsString(), "cross-physical-device");
    CHECK_EQ(report.Find("handle_type")->AsString(), "HOST_ALLOCATION");
    CHECK(report.Find("success")->AsBool());
    CHECK(report.Find("content_match")->AsBool());
    CHECK(report.Find("host_content_match")->AsBool());
    CHECK(report.Find("destination_content_match")->AsBool());
    CHECK_EQ(report.Find("host_alignment")->AsUInt64(), 4096ull);
    CHECK_EQ(report.Find("source_memory_type")->AsUInt32(), 3u);
    CHECK_EQ(report.Find("destination_memory_type")->AsUInt32(), 4u);
    CHECK_EQ(report.Find("iterations")->AsUInt32(), 3u);
    CHECK_EQ(report.Find("completed_iterations")->AsUInt32(), 3u);
    CHECK_EQ(report.Find("mib_per_s")->AsDouble(), 4.0);
}

VULTRA_TEST(host_memory_bridge_failure_json) {
    vultra::bench::HostMemoryBridgeResult result;
    result.attempted = false;
    result.outcome = "unsupported";
    result.error = "shared host memory requires two distinct usable GPUs";

    const auto report =
        vultra::bench::HostMemoryBridgeToJson(result, "test build", "2026-01-01T00:00:00Z");
    CHECK(!report.Find("attempted")->AsBool());
    CHECK(!report.Find("success")->AsBool());
    CHECK_EQ(report.Find("mechanism")->AsString(), "none");
    CHECK_EQ(report.Find("pair_kind")->AsString(), "none");
    CHECK_EQ(report.Find("handle_type")->AsString(), "none");
    CHECK_EQ(report.Find("completed_iterations")->AsUInt32(), 0u);
    CHECK_EQ(report.Find("error")->AsString(), "shared host memory requires two distinct usable GPUs");
    CHECK(report.Find("note")->AsString().find("not peer-to-peer") != std::string::npos);
}

VULTRA_TEST(d3d12_peer_json_shape) {
    vultra::bench::D3d12PeerResult result;
    result.attempted = true;
    result.setup_complete = true;
    result.success = true;
    result.content_match = true;
    result.source_feature_cross_adapter = false;
    result.destination_feature_cross_adapter = false;
    result.feature_cross_adapter = false;
    result.cross_adapter_supported = true;
    result.poison_verified = true;
    result.verified_iterations = 3;
    result.debug_layer = true;
    result.debug_layer_checked = true;
    result.debug_layer_status = "enabled";
    result.debug_messages = 2;
    result.debug_errors = 0;
    result.source_index = 1;
    result.destination_index = 0;
    result.source_name = "Source";
    result.destination_name = "Destination";
    result.source_luid = "0000000000010E44";
    result.destination_luid = "00000000000145B2";
    result.source_dxgi_luid = "0000000000010E44";
    result.destination_dxgi_luid = "00000000000145B2";
    result.bytes = 4194304;
    result.iterations = 3;
    result.completed_iterations = 3;
    result.warmup_iterations = 1;
    result.write_median_ms = 0.25;
    result.read_median_ms = 0.75;
    result.total_median_ms = 1.0;
    result.write_mib_per_s = 16.0;
    result.read_mib_per_s = 5.33;
    result.mib_per_s = 4.0;
    result.outcome = "d3d12-cross-adapter-validated";

    const auto report = vultra::bench::D3d12PeerToJson(result, "test build", "2026-01-01T00:00:00Z");
    CHECK_EQ(report.Find("tool")->AsString(), "vultra_bridge_peer_d3d12");
    CHECK_EQ(report.Find("schema")->AsUInt32(), 1u);
    CHECK_EQ(report.Find("mechanism")->AsString(), "d3d12-cross-adapter");
    CHECK_EQ(report.Find("pair_kind")->AsString(), "cross-physical-device");
    CHECK_EQ(report.Find("handle_type")->AsString(), "D3D12_SHARED_TEXTURE");
    CHECK(report.Find("source_cross_adapter_srv_uav")->AsBool() == false);
    CHECK(report.Find("destination_cross_adapter_srv_uav")->AsBool() == false);
    CHECK(report.Find("feature_cross_adapter")->AsBool() == false);
    CHECK(report.Find("cross_adapter_supported")->AsBool());
    CHECK(report.Find("poison_verified")->AsBool());
    CHECK_EQ(report.Find("verified_iterations")->AsUInt32(), 3u);
    CHECK(report.Find("d3d12_debug_layer")->AsBool());
    CHECK(report.Find("d3d12_debug_layer_checked")->AsBool());
    CHECK_EQ(report.Find("d3d12_debug_layer_status")->AsString(), "enabled");
    CHECK_EQ(report.Find("debug_errors")->AsUInt64(), 0ull);
    CHECK(report.Find("success")->AsBool());
    CHECK(report.Find("content_match")->AsBool());
    CHECK_EQ(report.Find("source_luid")->AsString(), "0000000000010E44");
    CHECK_EQ(report.Find("destination_luid")->AsString(), "00000000000145B2");
    CHECK_EQ(report.Find("source_dxgi_luid")->AsString(), "0000000000010E44");
    CHECK_EQ(report.Find("destination_dxgi_luid")->AsString(), "00000000000145B2");
    CHECK_EQ(report.Find("bytes")->AsUInt64(), 4194304ull);
    CHECK_EQ(report.Find("iterations")->AsUInt32(), 3u);
    CHECK_EQ(report.Find("completed_iterations")->AsUInt32(), 3u);
    CHECK_EQ(report.Find("mib_per_s")->AsDouble(), 4.0);
}

VULTRA_TEST(d3d12_peer_failure_json) {
    vultra::bench::D3d12PeerResult result;
    result.attempted = false;
    result.outcome = "unsupported";
    result.error = "D3D12 cross-adapter probe requires two distinct usable GPUs";

    const auto report = vultra::bench::D3d12PeerToJson(result, "test build", "2026-01-01T00:00:00Z");
    CHECK(!report.Find("attempted")->AsBool());
    CHECK(!report.Find("success")->AsBool());
    CHECK_EQ(report.Find("mechanism")->AsString(), "none");
    CHECK_EQ(report.Find("pair_kind")->AsString(), "none");
    CHECK_EQ(report.Find("handle_type")->AsString(), "none");
    CHECK_EQ(report.Find("completed_iterations")->AsUInt32(), 0u);
    CHECK_EQ(report.Find("error")->AsString(), "D3D12 cross-adapter probe requires two distinct usable GPUs");
}

VULTRA_TEST(peer_vram_json_shape) {
    vultra::bench::PeerVramResult result;
    result.attempted = true;
    result.cuda_available = true;
    result.success = true;
    result.content_match = true;
    result.poison_verified = true;
    result.source_can_access_peer = true;
    result.destination_can_access_peer = true;
    result.same_vulkan_device_group = false;
    result.source_index = 1;
    result.destination_index = 0;
    result.source_name = "Source";
    result.destination_name = "Destination";
    result.source_uuid = "source-uuid";
    result.destination_uuid = "destination-uuid";
    result.source_cuda_uuid = "cuda-source";
    result.destination_cuda_uuid = "cuda-destination";
    result.source_group = "group 0";
    result.destination_group = "group 1";
    result.source_cuda_device = 0;
    result.destination_cuda_device = 1;
    result.bytes = 4096;
    result.iterations = 3;
    result.completed_iterations = 3;
    result.verified_iterations = 3;
    result.warmup_iterations = 1;
    result.total_median_ms = 1.0;
    result.mib_per_s = 4.0;
    result.outcome = "cuda-p2p-validated";

    const auto report = vultra::bench::PeerVramToJson(result, "test build", "2026-01-01T00:00:00Z");
    CHECK_EQ(report.Find("tool")->AsString(), "vultra_bridge_peer_vram");
    CHECK_EQ(report.Find("schema")->AsUInt32(), 1u);
    CHECK_EQ(report.Find("mechanism")->AsString(), "cuda-p2p");
    CHECK_EQ(report.Find("pair_kind")->AsString(), "cross-physical-device");
    CHECK_EQ(report.Find("handle_type")->AsString(), "CUDA_DEVICE_PTR");
    CHECK(report.Find("success")->AsBool());
    CHECK(report.Find("content_match")->AsBool());
    CHECK(report.Find("source_can_access_peer")->AsBool());
    CHECK(report.Find("destination_can_access_peer")->AsBool());
    CHECK(!report.Find("same_vulkan_device_group")->AsBool());
    CHECK_EQ(report.Find("source_cuda_device")->AsInt(), 0);
    CHECK_EQ(report.Find("destination_cuda_device")->AsInt(), 1);
    CHECK_EQ(report.Find("bytes")->AsUInt64(), 4096ull);
    CHECK_EQ(report.Find("iterations")->AsUInt32(), 3u);
    CHECK_EQ(report.Find("completed_iterations")->AsUInt32(), 3u);
    CHECK_EQ(report.Find("verified_iterations")->AsUInt32(), 3u);
    CHECK(report.Find("poison_verified")->AsBool());
    CHECK_EQ(report.Find("mib_per_s")->AsDouble(), 4.0);
}

VULTRA_TEST(peer_vram_failure_json) {
    vultra::bench::PeerVramResult result;
    result.cuda_available = true;
    result.source_index = 1;
    result.destination_index = 0;
    result.source_name = "Source";
    result.destination_name = "Destination";
    result.outcome = "unsupported";
    result.error = "CUDA reports no peer access";

    const auto report = vultra::bench::PeerVramToJson(result, "test build", "2026-01-01T00:00:00Z");
    CHECK(!report.Find("attempted")->AsBool());
    CHECK(!report.Find("success")->AsBool());
    CHECK_EQ(report.Find("mechanism")->AsString(), "none");
    CHECK_EQ(report.Find("pair_kind")->AsString(), "none");
    CHECK_EQ(report.Find("handle_type")->AsString(), "none");
    CHECK_EQ(report.Find("outcome")->AsString(), "unsupported");
    CHECK_EQ(report.Find("error")->AsString(), "CUDA reports no peer access");
}

VULTRA_TEST(translation_probe_json_shape) {
    vultra::bench::TranslationProbeResult result;
    result.success = true;
    result.all_available = false;
    result.outcome = "translation-capability-probe";
    vultra::bench::TranslationApiInfo d3d11;
    d3d11.name = "d3d11";
    d3d11.path = "C:\\Windows\\System32\\d3d11.dll";
    d3d11.version = "10.0.26100.9818";
    d3d11.fixed_version = "6.2.26100.9818";
    d3d11.available = true;
    d3d11.entry_points = {"D3D11CreateDevice"};
    d3d11.entry_point_available = {true};
    vultra::bench::TranslationApiInfo opengl;
    opengl.name = "opengl32";
    opengl.path = "C:\\Windows\\System32\\opengl32.dll";
    opengl.version = "10.0.26100.9818";
    opengl.fixed_version = "6.2.26100.9818";
    opengl.available = false;
    opengl.entry_points = {"wglCreateContext"};
    opengl.entry_point_available = {false};
    result.apis = {d3d11, opengl};

    const auto report =
        vultra::bench::TranslationProbeToJson(result, "test build", "2026-01-01T00:00:00Z");
    CHECK_EQ(report.Find("tool")->AsString(), "vultra_translation_probe");
    CHECK_EQ(report.Find("schema")->AsUInt32(), 2u);
    CHECK(report.Find("success")->AsBool());
    CHECK(!report.Find("all_available")->AsBool());
    CHECK(!report.Find("success_note")->AsString().empty());
    CHECK_EQ(report.Find("outcome")->AsString(), "translation-capability-probe");
    const auto* apis = report.Find("apis");
    CHECK(apis && apis->IsArray());
    CHECK_EQ(apis->AsArray().size(), static_cast<size_t>(2));
    CHECK_EQ(apis->At(0)->Find("name")->AsString(), "d3d11");
    CHECK_EQ(apis->At(0)->Find("version")->AsString(), "10.0.26100.9818");
    CHECK_EQ(apis->At(0)->Find("fixed_version")->AsString(), "6.2.26100.9818");
    CHECK(apis->At(0)->Find("available")->AsBool());
    CHECK_EQ(apis->At(0)->Find("entry_points")->AsArray().size(), static_cast<size_t>(1));
    CHECK(apis->At(0)->Find("entry_points")->At(0)->Find("available")->AsBool());
    CHECK_EQ(apis->At(1)->Find("name")->AsString(), "opengl32");
    CHECK(!apis->At(1)->Find("available")->AsBool());
    CHECK(!apis->At(1)->Find("entry_points")->At(0)->Find("available")->AsBool());
}

VULTRA_TEST(translation_probe_failure_json) {
    vultra::bench::TranslationProbeResult result;
    result.outcome = "failed";
    result.error = "GetSystemDirectoryW failed";
    const auto report =
        vultra::bench::TranslationProbeToJson(result, "test build", "2026-01-01T00:00:00Z");
    CHECK(!report.Find("success")->AsBool());
    CHECK(!report.Find("all_available")->AsBool());
    CHECK_EQ(report.Find("outcome")->AsString(), "failed");
    CHECK_EQ(report.Find("error")->AsString(), "GetSystemDirectoryW failed");
    CHECK(report.Find("apis")->AsArray().empty());
}

VULTRA_TEST(translation_probe_runs) {
    const auto result = vultra::bench::RunTranslationProbe();
    CHECK(result.success);
    CHECK_EQ(result.apis.size(), static_cast<size_t>(4));
    CHECK(result.apis[0].available);
    CHECK(result.apis[1].available);
    for (const auto& api : result.apis) {
        CHECK(!api.version.empty());
        CHECK(!api.fixed_version.empty());
        CHECK(!api.entry_points.empty());
    }
}

VULTRA_TEST(translation_passthrough_json_shape) {
    vultra::translate::PassthroughProbeResult result;
    result.success = true;
    result.outcome = "passthrough-validated";
    result.direct.loaded = true;
    result.direct.module_path = "C:\\Windows\\System32\\d3d11.dll";
    result.direct.entry_resolved = true;
    result.direct.success = true;
    result.direct.driver_type_requested = "hardware";
    result.direct.feature_level = 45312;
    result.direct.device_created = true;
    result.direct.context_created = true;
    result.proxy.loaded = true;
    result.proxy.source_path = "C:\\build\\bin\\vultra_d3d11_proxy.dll";
    result.proxy.module_path = "C:\\Temp\\vultra-passthrough-1\\d3d11.dll";
    result.proxy.real_dll_path = "C:\\Windows\\System32\\d3d11.dll";
    result.proxy.entry_resolved = true;
    result.proxy.success = true;
    result.proxy.driver_type_requested = "hardware";
    result.proxy.feature_level = 45312;
    result.proxy.device_created = true;
    result.proxy.context_created = true;
    result.entry_points_differ = true;
    result.proxy_forwarded_to_system32 = true;
    result.match = true;
    result.cleanup_ok = true;

    const auto report = vultra::translate::PassthroughProbeToJson(result, "test build",
                                                                 "2026-01-01T00:00:00Z");
    CHECK_EQ(report.Find("tool")->AsString(), "vultra_translation_passthrough");
    CHECK_EQ(report.Find("schema")->AsUInt32(), 2u);
    CHECK(report.Find("cleanup_ok")->AsBool());
    CHECK(report.Find("cleanup_error")->AsString().empty());
    CHECK(report.Find("success")->AsBool());
    CHECK_EQ(report.Find("outcome")->AsString(), "passthrough-validated");
    CHECK(report.Find("match")->AsBool());
    CHECK(report.Find("entry_points_differ")->AsBool());
    CHECK(report.Find("proxy_forwarded_to_system32")->AsBool());
    const auto* direct = report.Find("direct");
    CHECK(direct && direct->IsObject());
    CHECK(direct->Find("success")->AsBool());
    CHECK_EQ(direct->Find("feature_level_name")->AsString(), "11_1");
    CHECK_EQ(direct->Find("hresult_hex")->AsString(), "0x00000000");
    CHECK_EQ(direct->Find("driver_type_requested")->AsString(), "hardware");
    const auto* proxy = report.Find("proxy");
    CHECK(proxy && proxy->IsObject());
    CHECK_EQ(proxy->Find("real_dll_path")->AsString(), "C:\\Windows\\System32\\d3d11.dll");
    CHECK(proxy->Find("context_created")->AsBool());
}

VULTRA_TEST(staged_proxy_rejects_missing_source) {
    vultra::translate::detail::StagedProxy staging;
    std::string error;
    CHECK(!staging.Stage(L"C:\\no-such-directory\\no-such-proxy.dll", L"d3d11.dll", &error));
    CHECK(!error.empty());
    CHECK(!staging.loaded());
}

VULTRA_TEST(staged_proxy_stages_and_cleans_up) {
    wchar_t module_path[MAX_PATH] = {};
    const DWORD length = GetModuleFileNameW(nullptr, module_path, MAX_PATH);
    CHECK(length > 0 && length < MAX_PATH);
    const std::filesystem::path proxy =
        std::filesystem::path(module_path).parent_path() / L"vultra_d3d11_proxy.dll";

    vultra::translate::detail::StagedProxy staging;
    std::string error;
    CHECK(staging.Stage(proxy, L"d3d11.dll", &error));
    CHECK(error.empty());
    CHECK(staging.loaded());
    CHECK(staging.module() != nullptr);
    CHECK(staging.module_path().find("d3d11.dll") != std::string::npos);
    CHECK(staging.Cleanup(&error));
    CHECK(error.empty());
    CHECK(!staging.loaded());
    CHECK(staging.module() == nullptr);
}

VULTRA_TEST(staged_proxy_rejects_directory_source) {
    wchar_t temp_directory[MAX_PATH] = {};
    CHECK(GetTempPathW(MAX_PATH, temp_directory) > 0);
    wchar_t unique_name[MAX_PATH] = {};
    CHECK(GetTempFileNameW(temp_directory, L"vuldir", 0, unique_name) != 0);
    CHECK(DeleteFileW(unique_name));
    CHECK(CreateDirectoryW(unique_name, nullptr));

    // CopyFileW fails for a directory source, exercising the post-creation
    // cleanup path without asking the loader to map an invalid DLL.
    vultra::translate::detail::StagedProxy staging;
    std::string error;
    CHECK(!staging.Stage(std::filesystem::path(unique_name), L"d3d11.dll", &error));
    CHECK(!error.empty());
    CHECK(!staging.loaded());
    std::string cleanup_error;
    CHECK(staging.Cleanup(&cleanup_error));
    CHECK(cleanup_error.empty());
    RemoveDirectoryW(unique_name);
}

VULTRA_TEST(d3d11_proxy_exports) {
    wchar_t module_path[MAX_PATH] = {};
    const DWORD length = GetModuleFileNameW(nullptr, module_path, MAX_PATH);
    CHECK(length > 0 && length < MAX_PATH);
    const std::filesystem::path proxy =
        std::filesystem::path(module_path).parent_path() / L"vultra_d3d11_proxy.dll";
    HMODULE module = LoadLibraryW(proxy.c_str());
    CHECK(module != nullptr);
    if (module == nullptr) return;

    CHECK(GetProcAddress(module, "D3D11CreateDevice") != nullptr);
    CHECK(GetProcAddress(module, "D3D11CreateDeviceAndSwapChain") != nullptr);
    CHECK(GetProcAddress(module, "D3D11On12CreateDevice") != nullptr);
    // Check the diagnostic export exists, but do not call it here: calling it
    // loads the real System32 d3d11.dll, and some drivers hang during DLL
    // detach in the unit-test process. The CLI probes exercise the real path.
    CHECK(GetProcAddress(module, "VultraProxyGetRealDllPath") != nullptr);
    CHECK(GetProcAddress(module, "VultraProxyGetInterceptStats") != nullptr);
    CHECK(GetProcAddress(module, "VultraProxyResetInterceptStats") != nullptr);

    // The stats exports do not load the real d3d11.dll, so they are safe to
    // call here. A too-small buffer must not be written, and a reset must
    // clear the counters.
    using GetStatsFn = void(WINAPI*)(vultra::translate::ProxyInterceptStats*, uint32_t);
    using ResetStatsFn = void(WINAPI*)();
    const auto get_stats = reinterpret_cast<GetStatsFn>(
        GetProcAddress(module, "VultraProxyGetInterceptStats"));
    const auto reset_stats = reinterpret_cast<ResetStatsFn>(
        GetProcAddress(module, "VultraProxyResetInterceptStats"));
    if (get_stats != nullptr && reset_stats != nullptr) {
        uint8_t small_buffer[8] = {};
        get_stats(reinterpret_cast<vultra::translate::ProxyInterceptStats*>(small_buffer),
                  static_cast<uint32_t>(sizeof(small_buffer)));
        for (const uint8_t byte : small_buffer) CHECK_EQ(byte, 0u);
        reset_stats();
        vultra::translate::ProxyInterceptStats stats{};
        get_stats(&stats, static_cast<uint32_t>(sizeof(stats)));
        CHECK_EQ(stats.version, vultra::translate::kProxyInterceptStatsVersion);
        CHECK_EQ(stats.struct_size,
                 static_cast<uint32_t>(sizeof(vultra::translate::ProxyInterceptStats)));
        CHECK_EQ(stats.swapchains_created, 0ull);
        CHECK_EQ(stats.present_calls, 0ull);
        CHECK_EQ(stats.present1_calls, 0ull);
        CHECK_EQ(stats.present1_s_ok, 0ull);
        CHECK_EQ(stats.last_present1_hresult, 0);
        CHECK_EQ(stats.resize_calls, 0ull);
    }
    FreeLibrary(module);
}

VULTRA_TEST(translation_present_json_shape) {
    vultra::translate::PresentProbeResult result;
    result.success = true;
    result.outcome = "present-passthrough-validated";
    result.direct.loaded = true;
    result.direct.entry_resolved = true;
    result.direct.success = true;
    result.direct.device_created = true;
    result.direct.swapchain_created = true;
    result.direct.clear_ok = true;
    result.direct.readback_ok = true;
    result.direct.present_ok = true;
    result.direct.driver_type_requested = "hardware";
    result.direct.feature_level = 45312;
    result.direct.width = 256;
    result.direct.height = 256;
    result.direct.buffer_count = 2;
    result.direct.format = "BGRA8_UNORM";
    result.direct.swap_effect = "discard";
    result.direct.clear_color = "0.25,0.5,0.75,1.0";
    result.direct.window_class = "VultraPassthroughPresentProbe-1-2";
    result.direct.fixed_size = true;
    result.direct.readback_hresult = 0;
    result.direct.checksum = 0x1234;
    result.proxy = result.direct;
    result.proxy.real_dll_path = "C:\\Windows\\System32\\d3d11.dll";
    result.entry_points_differ = true;
    result.proxy_forwarded_to_system32 = true;
    result.checksum_match = true;
    result.match = true;
    result.cleanup_ok = true;

    const auto report = vultra::translate::PresentProbeToJson(result, "test build",
                                                              "2026-01-01T00:00:00Z");
    CHECK_EQ(report.Find("tool")->AsString(), "vultra_translation_present");
    CHECK_EQ(report.Find("schema")->AsUInt32(), 2u);
    CHECK(report.Find("success")->AsBool());
    CHECK_EQ(report.Find("outcome")->AsString(), "present-passthrough-validated");
    CHECK(report.Find("checksum_match")->AsBool());
    CHECK(report.Find("match")->AsBool());
    CHECK(report.Find("cleanup_ok")->AsBool());
    const auto* direct = report.Find("direct");
    CHECK(direct && direct->IsObject());
    CHECK(direct->Find("swapchain_created")->AsBool());
    CHECK(direct->Find("clear_ok")->AsBool());
    CHECK(direct->Find("present_ok")->AsBool());
    CHECK_EQ(direct->Find("width")->AsUInt32(), 256u);
    CHECK_EQ(direct->Find("buffer_count")->AsUInt32(), 2u);
    CHECK_EQ(direct->Find("format")->AsString(), "BGRA8_UNORM");
    CHECK_EQ(direct->Find("swap_effect")->AsString(), "discard");
    CHECK_EQ(direct->Find("clear_color")->AsString(), "0.25,0.5,0.75,1.0");
    CHECK_EQ(direct->Find("window_class")->AsString(), "VultraPassthroughPresentProbe-1-2");
    CHECK(direct->Find("fixed_size")->AsBool());
    CHECK_EQ(direct->Find("readback_hresult_hex")->AsString(), "0x00000000");
    CHECK_EQ(direct->Find("checksum")->AsString(), vultra::json::HexU64(0x1234));
    CHECK_EQ(direct->Find("feature_level_name")->AsString(), "11_1");
    CHECK_EQ(report.Find("proxy")->Find("real_dll_path")->AsString(),
             "C:\\Windows\\System32\\d3d11.dll");
}

VULTRA_TEST(dxgi_probe_json_shape) {
    vultra::translate::DxgiProbeResult result;
    result.success = true;
    result.outcome = "dxgi-adapters-enumerated";
    vultra::translate::DxgiAdapterInfo hardware;
    hardware.index = 0;
    hardware.description = "Test GPU";
    hardware.vendor_id = 0x10DE;
    hardware.device_id = 0x2D05;
    hardware.subsystem_id = 0x1234;
    hardware.revision = 1;
    hardware.dedicated_video_memory = 8ull * 1024 * 1024 * 1024;
    hardware.dedicated_system_memory = 512ull * 1024 * 1024;
    hardware.shared_system_memory = 16ull * 1024 * 1024 * 1024;
    hardware.luid = "123456789ABCDEF0";
    vultra::translate::DxgiAdapterInfo software;
    software.index = 1;
    software.description = "Microsoft Basic Render Driver";
    software.vendor_id = 0x1414;
    software.device_id = 0x008C;
    software.software = true;
    software.remote = true;
    result.adapters = {hardware, software};

    const auto report =
        vultra::translate::DxgiProbeToJson(result, "test build", "2026-01-01T00:00:00Z");
    CHECK_EQ(report.Find("tool")->AsString(), "vultra_dxgi_adapters");
    CHECK_EQ(report.Find("schema")->AsUInt32(), 1u);
    CHECK(report.Find("success")->AsBool());
    CHECK_EQ(report.Find("adapter_count")->AsUInt32(), 2u);
    const auto* adapters = report.Find("adapters");
    CHECK(adapters && adapters->IsArray());
    CHECK_EQ(adapters->AsArray().size(), static_cast<size_t>(2));
    CHECK_EQ(adapters->At(0)->Find("index")->AsUInt32(), 0u);
    CHECK_EQ(adapters->At(0)->Find("description")->AsString(), "Test GPU");
    CHECK_EQ(adapters->At(0)->Find("vendor_id")->AsUInt32(), 0x10DEu);
    CHECK_EQ(adapters->At(0)->Find("device_id")->AsUInt32(), 0x2D05u);
    CHECK_EQ(adapters->At(0)->Find("subsystem_id")->AsUInt32(), 0x1234u);
    CHECK_EQ(adapters->At(0)->Find("revision")->AsUInt32(), 1u);
    CHECK_EQ(adapters->At(0)->Find("dedicated_video_memory")->AsUInt64(),
             8ull * 1024 * 1024 * 1024);
    CHECK_EQ(adapters->At(0)->Find("dedicated_system_memory")->AsUInt64(),
             512ull * 1024 * 1024);
    CHECK_EQ(adapters->At(0)->Find("shared_system_memory")->AsUInt64(),
             16ull * 1024 * 1024 * 1024);
    CHECK_EQ(adapters->At(0)->Find("luid")->AsString(), "123456789ABCDEF0");
    CHECK(!adapters->At(0)->Find("software")->AsBool());
    CHECK(!adapters->At(0)->Find("remote")->AsBool());
    CHECK_EQ(adapters->At(1)->Find("index")->AsUInt32(), 1u);
    CHECK(adapters->At(1)->Find("software")->AsBool());
    CHECK(adapters->At(1)->Find("remote")->AsBool());
}

VULTRA_TEST(dxgi_probe_failure_json) {
    vultra::translate::DxgiProbeResult result;
    result.outcome = "failed";
    result.error = "CreateDXGIFactory1 failed (0x80004005)";
    const auto report =
        vultra::translate::DxgiProbeToJson(result, "test build", "2026-01-01T00:00:00Z");
    CHECK(!report.Find("success")->AsBool());
    CHECK_EQ(report.Find("outcome")->AsString(), "failed");
    CHECK_EQ(report.Find("error")->AsString(), "CreateDXGIFactory1 failed (0x80004005)");
    CHECK_EQ(report.Find("adapter_count")->AsUInt32(), 0u);
    CHECK(report.Find("adapters")->AsArray().empty());
}

VULTRA_TEST(dxgi_probe_runs) {
    const auto result = vultra::translate::RunDxgiProbe();
    CHECK(result.success);
    for (const auto& adapter : result.adapters) {
        CHECK(!adapter.description.empty());
        CHECK(!adapter.luid.empty());
    }
}

VULTRA_TEST(translation_features_json_shape) {
    vultra::translate::FeatureProbeResult result;
    result.success = true;
    result.all_created = true;
    result.outcome = "feature-levels-probed";
    result.cleanup_ok = true;
    result.d3d11.attempted = true;
    result.d3d11.device_created = true;
    result.d3d11.feature_level = 45312;
    result.d3d11.driver_type_requested = "hardware";
    result.d3d11.cleanup_ok = true;
    result.d3d12.attempted = true;
    result.d3d12.device_created = true;
    result.d3d12.feature_levels_reported = true;
    result.d3d12.max_feature_level = 0xC200;
    result.d3d12.cleanup_ok = true;
    result.opengl.attempted = true;
    result.opengl.context_created = true;
    result.opengl.version = "4.6.0";
    result.opengl.renderer = "Test Renderer";
    result.opengl.vendor = "Test Vendor";
    result.opengl.cleanup_ok = true;

    const auto report = vultra::translate::FeatureProbeToJson(result, "test build",
                                                              "2026-01-01T00:00:00Z");
    CHECK_EQ(report.Find("tool")->AsString(), "vultra_translation_features");
    CHECK_EQ(report.Find("schema")->AsUInt32(), 1u);
    CHECK(report.Find("success")->AsBool());
    CHECK(report.Find("all_created")->AsBool());
    CHECK(report.Find("cleanup_ok")->AsBool());
    CHECK_EQ(report.Find("outcome")->AsString(), "feature-levels-probed");
    const auto* d3d11 = report.Find("d3d11");
    CHECK(d3d11 && d3d11->IsObject());
    CHECK(d3d11->Find("device_created")->AsBool());
    CHECK_EQ(d3d11->Find("feature_level_name")->AsString(), "11_1");
    CHECK_EQ(d3d11->Find("driver_type_requested")->AsString(), "hardware");
    CHECK_EQ(d3d11->Find("hardware_hresult_hex")->AsString(), "0x00000000");
    CHECK(!d3d11->Find("warp_fallback")->AsBool());
    CHECK(d3d11->Find("cleanup_ok")->AsBool());
    const auto* d3d12 = report.Find("d3d12");
    CHECK(d3d12 && d3d12->IsObject());
    CHECK(d3d12->Find("device_created")->AsBool());
    CHECK_EQ(d3d12->Find("max_feature_level_name")->AsString(), "12_2");
    CHECK(d3d12->Find("feature_levels_reported")->AsBool());
    const auto* opengl = report.Find("opengl");
    CHECK(opengl && opengl->IsObject());
    CHECK(opengl->Find("context_created")->AsBool());
    CHECK_EQ(opengl->Find("version")->AsString(), "4.6.0");
    CHECK_EQ(opengl->Find("renderer")->AsString(), "Test Renderer");
    CHECK_EQ(opengl->Find("vendor")->AsString(), "Test Vendor");
}

VULTRA_TEST(translation_features_failure_json) {
    vultra::translate::FeatureProbeResult result;
    result.outcome = "failed";
    result.error = "D3D11: device creation failed; OpenGL: context creation failed; cleanup: OpenGL cleanup failed";
    result.d3d11.attempted = true;
    result.d3d11.hresult = static_cast<int32_t>(0x80004005);
    result.d3d11.hardware_hresult = static_cast<int32_t>(0x887A0004);
    result.d3d11.warp_fallback = true;
    result.d3d11.feature_level = 0;
    result.d3d11.cleanup_ok = true;
    result.d3d12.attempted = true;
    result.d3d12.hresult = static_cast<int32_t>(0x80004005);
    result.d3d12.feature_levels_reported = false;
    result.d3d12.max_feature_level = 0;
    result.d3d12.cleanup_ok = true;
    result.opengl.attempted = true;
    result.opengl.cleanup_ok = false;
    result.cleanup_ok = false;
    result.cleanup_error = "OpenGL cleanup failed";

    const auto report = vultra::translate::FeatureProbeToJson(result, "test build",
                                                              "2026-01-01T00:00:00Z");
    CHECK(!report.Find("success")->AsBool());
    CHECK(!report.Find("all_created")->AsBool());
    CHECK(!report.Find("cleanup_ok")->AsBool());
    CHECK_EQ(report.Find("cleanup_error")->AsString(), "OpenGL cleanup failed");
    CHECK_EQ(report.Find("outcome")->AsString(), "failed");
    const auto* d3d11 = report.Find("d3d11");
    CHECK(!d3d11->Find("device_created")->AsBool());
    CHECK_EQ(d3d11->Find("feature_level_name")->AsString(), "unknown");
    CHECK_EQ(d3d11->Find("hresult_hex")->AsString(), "0x80004005");
    CHECK_EQ(d3d11->Find("hardware_hresult_hex")->AsString(), "0x887A0004");
    CHECK(d3d11->Find("warp_fallback")->AsBool());
    const auto* d3d12 = report.Find("d3d12");
    CHECK(!d3d12->Find("device_created")->AsBool());
    CHECK(!d3d12->Find("feature_levels_reported")->AsBool());
    CHECK_EQ(d3d12->Find("max_feature_level_name")->AsString(), "unknown");
    const auto* opengl = report.Find("opengl");
    CHECK(!opengl->Find("context_created")->AsBool());
    CHECK(!opengl->Find("cleanup_ok")->AsBool());
}

VULTRA_TEST(present_distributed_json_shape) {
    vultra::present::PresentResult result;
    result.success = true;
    result.presented = true;
    result.validation_attempted = true;
    result.validated = true;
    result.readback_supported = true;
    result.readback_match = true;
    result.composed_checksum = 0x1111;
    result.upload_checksum = 0x2222;
    result.readback_checksum = 0x2222;
    result.acquire_result = 0;
    result.present_result = 0;
    result.format = "B8G8R8A8_UNORM";
    result.present_mode = "mailbox";
    result.width = 320;
    result.height = 180;
    result.outcome = "presented-validated";

    const auto report = vultra::present::PresentResultToJson(result, "test build",
                                                            "2026-01-01T00:00:00Z");
    CHECK_EQ(report.Find("tool")->AsString(), "vultra_present_distributed");
    CHECK_EQ(report.Find("schema")->AsUInt32(), 1u);
    CHECK(report.Find("success")->AsBool());
    CHECK(report.Find("presented")->AsBool());
    CHECK(report.Find("validation_attempted")->AsBool());
    CHECK(report.Find("validated")->AsBool());
    CHECK(report.Find("readback_supported")->AsBool());
    CHECK(report.Find("readback_match")->AsBool());
    CHECK_EQ(report.Find("composed_checksum")->AsString(), vultra::json::HexU64(0x1111));
    CHECK_EQ(report.Find("upload_checksum")->AsString(), vultra::json::HexU64(0x2222));
    CHECK_EQ(report.Find("readback_checksum")->AsString(), vultra::json::HexU64(0x2222));
    CHECK_EQ(report.Find("acquire_result")->AsInt(), 0);
    CHECK_EQ(report.Find("present_result")->AsInt(), 0);
    CHECK_EQ(report.Find("format")->AsString(), "B8G8R8A8_UNORM");
    CHECK_EQ(report.Find("present_mode")->AsString(), "mailbox");
    CHECK_EQ(report.Find("width")->AsUInt32(), 320u);
    CHECK_EQ(report.Find("height")->AsUInt32(), 180u);
    CHECK_EQ(report.Find("outcome")->AsString(), "presented-validated");
}

VULTRA_TEST(present_distributed_unvalidated_json) {
    vultra::present::PresentResult result;
    result.presented = true;
    result.validation_attempted = false;
    result.validated = false;
    result.readback_supported = false;
    result.readback_match = false;
    result.outcome = "presented-unvalidated";
    result.format = "R8G8B8A8_UNORM";
    result.present_mode = "fifo";
    result.width = 1280;
    result.height = 720;

    const auto report = vultra::present::PresentResultToJson(result, "test build",
                                                            "2026-01-01T00:00:00Z");
    CHECK(!report.Find("success")->AsBool());
    CHECK(report.Find("presented")->AsBool());
    CHECK(!report.Find("validation_attempted")->AsBool());
    CHECK(!report.Find("validated")->AsBool());
    CHECK(!report.Find("readback_supported")->AsBool());
    CHECK(!report.Find("readback_match")->AsBool());
    CHECK_EQ(report.Find("outcome")->AsString(), "presented-unvalidated");
}

VULTRA_TEST(present_loop_json_shape) {
    vultra::present::LoopResult result;
    result.success = true;
    result.width = 1280;
    result.height = 720;
    result.swapchain_width = 1280;
    result.swapchain_height = 720;
    result.recreate_every = 20;
    result.format = "B8G8R8A8_UNORM";
    result.present_mode = "mailbox";
    result.readback_supported = true;
    result.frames_requested = 60;
    result.frames_presented = 60;
    result.frames_validated = 60;
    result.unvalidated_frames = 0;
    result.readback_mismatches = 0;
    result.paused_frames = 0;
    result.recreations = 2;
    result.explicit_recreations = 2;
    result.resized_frames = 0;
    result.target_fps = 30.0;
    result.average_fps = 29.8;
    result.average_paced_ms = 33.5;
    result.p95_paced_ms = 34.0;
    result.average_work_ms = 12.0;
    result.p95_work_ms = 13.0;
    result.base_checksum = 0x1234;
    result.outcome = "loop-validated";

    const auto report = vultra::present::LoopResultToJson(result, "test build",
                                                          "2026-01-01T00:00:00Z");
    CHECK_EQ(report.Find("tool")->AsString(), "vultra_present_loop");
    CHECK_EQ(report.Find("schema")->AsUInt32(), 1u);
    CHECK(report.Find("success")->AsBool());
    CHECK_EQ(report.Find("outcome")->AsString(), "loop-validated");
    CHECK_EQ(report.Find("width")->AsUInt32(), 1280u);
    CHECK_EQ(report.Find("height")->AsUInt32(), 720u);
    CHECK_EQ(report.Find("swapchain_width")->AsUInt32(), 1280u);
    CHECK_EQ(report.Find("swapchain_height")->AsUInt32(), 720u);
    CHECK_EQ(report.Find("format")->AsString(), "B8G8R8A8_UNORM");
    CHECK_EQ(report.Find("present_mode")->AsString(), "mailbox");
    CHECK(report.Find("readback_supported")->AsBool());
    CHECK_EQ(report.Find("recreate_every")->AsUInt32(), 20u);
    CHECK_EQ(report.Find("frames_requested")->AsUInt32(), 60u);
    CHECK_EQ(report.Find("frames_presented")->AsUInt32(), 60u);
    CHECK_EQ(report.Find("frames_validated")->AsUInt32(), 60u);
    CHECK_EQ(report.Find("unvalidated_frames")->AsUInt32(), 0u);
    CHECK_EQ(report.Find("readback_mismatches")->AsUInt32(), 0u);
    CHECK_EQ(report.Find("paused_frames")->AsUInt32(), 0u);
    CHECK_EQ(report.Find("recreations")->AsUInt32(), 2u);
    CHECK_EQ(report.Find("explicit_recreations")->AsUInt32(), 2u);
    CHECK_EQ(report.Find("out_of_date_recreations")->AsUInt32(), 0u);
    CHECK_EQ(report.Find("suboptimal_recreations")->AsUInt32(), 0u);
    CHECK_EQ(report.Find("resize_events")->AsUInt32(), 0u);
    CHECK_EQ(report.Find("resize_recreations")->AsUInt32(), 0u);
    CHECK_EQ(report.Find("resized_frames")->AsUInt32(), 0u);
    CHECK_EQ(report.Find("resize_at_frame")->AsUInt32(), 0u);
    CHECK_EQ(report.Find("resize_back_at_frame")->AsUInt32(), 0u);
    CHECK_EQ(report.Find("resize_width")->AsUInt32(), 0u);
    CHECK_EQ(report.Find("resize_height")->AsUInt32(), 0u);
    CHECK_EQ(report.Find("target_fps")->AsDouble(), 30.0);
    CHECK(report.Find("average_fps")->AsDouble() > 29.0);
    CHECK(report.Find("average_paced_ms")->AsDouble() > 30.0);
    CHECK(report.Find("p95_paced_ms")->AsDouble() > 30.0);
    CHECK(report.Find("average_work_ms")->AsDouble() > 10.0);
    CHECK(report.Find("p95_work_ms")->AsDouble() > 10.0);
    CHECK_EQ(report.Find("base_checksum")->AsString(), vultra::json::HexU64(0x1234));
}

VULTRA_TEST(present_loop_resize_json) {
    vultra::present::LoopResult result;
    result.frames_requested = 60;
    result.frames_presented = 60;
    result.frames_validated = 40;
    result.unvalidated_frames = 20;
    result.recreations = 2;
    result.resize_events = 2;
    result.resize_recreations = 2;
    result.resized_frames = 2;
    result.resize_at_frame = 20;
    result.resize_back_at_frame = 40;
    result.resize_width = 800;
    result.resize_height = 500;
    result.outcome = "loop-incomplete";
    result.error = "";
    const auto report = vultra::present::LoopResultToJson(result, "test build",
                                                          "2026-01-01T00:00:00Z");
    CHECK(!report.Find("success")->AsBool());
    CHECK_EQ(report.Find("outcome")->AsString(), "loop-incomplete");
    CHECK_EQ(report.Find("frames_validated")->AsUInt32(), 40u);
    CHECK_EQ(report.Find("unvalidated_frames")->AsUInt32(), 20u);
    CHECK_EQ(report.Find("resize_events")->AsUInt32(), 2u);
    CHECK_EQ(report.Find("resize_recreations")->AsUInt32(), 2u);
    CHECK_EQ(report.Find("resized_frames")->AsUInt32(), 2u);
    CHECK_EQ(report.Find("resize_at_frame")->AsUInt32(), 20u);
    CHECK_EQ(report.Find("resize_back_at_frame")->AsUInt32(), 40u);
    CHECK_EQ(report.Find("resize_width")->AsUInt32(), 800u);
    CHECK_EQ(report.Find("resize_height")->AsUInt32(), 500u);
}

VULTRA_TEST(translation_sample_json) {
    vultra::translate::SampleProbeResult result;
    result.success = true;
    result.outcome = "sample-passthrough-validated";
    result.entry_points_differ = true;
    result.proxy_forwarded_to_system32 = true;
    result.checksum_match = true;
    result.match = true;
    result.cleanup_ok = true;
    result.direct.attempted = true;
    result.direct.loaded = true;
    result.direct.entry_resolved = true;
    result.direct.device_created = true;
    result.direct.swapchain_created = true;
    result.direct.vs_compiled = true;
    result.direct.ps_compiled = true;
    result.direct.pipeline_created = true;
    result.direct.draw_issued = true;
    result.direct.readback_ok = true;
    result.direct.pixels_match = true;
    result.direct.present_ok = true;
    result.direct.feature_level = 45312;
    result.direct.checksum = 0x3e909f32e8ba2325ull;
    result.direct.width = 256;
    result.direct.height = 256;
    result.direct.max_delta = 1;
    result.direct.map_hresult = 0;
    result.direct.format = "BGRA8_UNORM";
    result.proxy = result.direct;
    result.proxy.real_dll_path = "C:\\WINDOWS\\system32\\d3d11.dll";

    const auto report = vultra::translate::SampleProbeToJson(result, "test build",
                                                             "2026-01-01T00:00:00Z");
    CHECK_EQ(report.Find("tool")->AsString(), "vultra_translation_sample");
    CHECK_EQ(report.Find("schema")->AsUInt32(), 1u);
    CHECK(report.Find("success")->AsBool());
    CHECK_EQ(report.Find("outcome")->AsString(), "sample-passthrough-validated");
    CHECK(report.Find("checksum_match")->AsBool());
    CHECK(report.Find("entry_points_differ")->AsBool());
    CHECK(report.Find("proxy_forwarded_to_system32")->AsBool());
    CHECK_EQ(report.Find("expected_bgra")->AsString(), "191,128,64,255");
    CHECK_EQ(report.Find("tolerance")->AsUInt32(), 1u);
    const auto* direct = report.Find("direct");
    CHECK(direct && direct->IsObject());
    CHECK(direct->Find("attempted")->AsBool());
    CHECK(direct->Find("pipeline_created")->AsBool());
    CHECK(direct->Find("draw_issued")->AsBool());
    CHECK(direct->Find("pixels_match")->AsBool());
    CHECK(!direct->Find("present_occluded")->AsBool());
    CHECK_EQ(direct->Find("max_delta")->AsUInt32(), 1u);
    CHECK_EQ(direct->Find("map_hresult_hex")->AsString(), "0x00000000");
    CHECK_EQ(direct->Find("feature_level_name")->AsString(), "11_1");
    CHECK_EQ(direct->Find("checksum")->AsString(), "0x3e909f32e8ba2325");
    CHECK_EQ(direct->Find("create_hresult_hex")->AsString(), "0x00000000");
    const auto* proxy = report.Find("proxy");
    CHECK(proxy && proxy->IsObject());
    CHECK_EQ(proxy->Find("real_dll_path")->AsString(), "C:\\WINDOWS\\system32\\d3d11.dll");
}

VULTRA_TEST(translation_sample_failure_json) {
    vultra::translate::SampleProbeResult result;
    result.outcome = "failed";
    result.error = "proxy path: HLSL compilation failed";
    result.direct.vs_compiled = true;
    result.direct.ps_compiled = true;
    result.proxy.vs_error = "error X3000: syntax error";
    result.proxy.pixels_match = false;

    const auto report = vultra::translate::SampleProbeToJson(result, "test build",
                                                             "2026-01-01T00:00:00Z");
    CHECK(!report.Find("success")->AsBool());
    CHECK_EQ(report.Find("outcome")->AsString(), "failed");
    CHECK_EQ(report.Find("error")->AsString(), "proxy path: HLSL compilation failed");
    CHECK(!report.Find("proxy")->Find("attempted")->AsBool());
    CHECK(!report.Find("proxy")->Find("vs_compiled")->AsBool());
    CHECK_EQ(report.Find("proxy")->Find("vs_error")->AsString(), "error X3000: syntax error");
}

VULTRA_TEST(translation_swapchain_json) {
    vultra::translate::SwapchainProbeResult result;
    result.success = true;
    result.outcome = "swapchain-intercepted";
    result.present_mode = "Present";
    result.stats_available = true;
    result.stats_reset_ok = true;
    result.stats_ok = true;
    result.entry_points_differ = true;
    result.proxy_forwarded_to_system32 = true;
    result.checksum_match = true;
    result.resized_checksum_match = true;
    result.match = true;
    result.cleanup_ok = true;
    result.direct.attempted = true;
    result.direct.loaded = true;
    result.direct.device_created = true;
    result.direct.swapchain_created = true;
    result.direct.vs_compiled = true;
    result.direct.ps_compiled = true;
    result.direct.pipeline_created = true;
    result.direct.draw_issued = true;
    result.direct.readback_ok = true;
    result.direct.pixels_match = true;
    result.direct.resized_pixels_match = true;
    result.direct.present_attempted = true;
    result.direct.present_ok = true;
    result.direct.resize_attempted = true;
    result.direct.window_resize_ok = true;
    result.direct.resize_ok = true;
    result.direct.driver_type_requested = "hardware";
    result.direct.feature_level = 45312;
    result.direct.frames_presented = 5;
    result.direct.last_present_count = 5;
    result.direct.checksum = 0x3e909f32e8ba2325ull;
    result.direct.resized_checksum = 0x428a84fa4e044325ull;
    result.direct.width = 256;
    result.direct.height = 256;
    result.direct.resized_width = 320;
    result.direct.resized_height = 240;
    result.direct.max_delta = 1;
    result.direct.resized_max_delta = 1;
    result.proxy = result.direct;
    result.intercept.version = vultra::translate::kProxyInterceptStatsVersion;
    result.intercept.struct_size =
        static_cast<uint32_t>(sizeof(vultra::translate::ProxyInterceptStats));
    result.intercept.swapchains_created = 1;
    result.intercept.present_calls = 5;
    result.intercept.present_ok = 5;
    result.intercept.present_s_ok = 5;
    result.intercept.resize_calls = 1;
    result.intercept.last_present_hresult = 0;
    result.intercept.last_resize_hresult = 0;

    const auto report = vultra::translate::SwapchainProbeToJson(result, "test build",
                                                                "2026-01-01T00:00:00Z");
    CHECK_EQ(report.Find("tool")->AsString(), "vultra_translation_swapchain");
    CHECK_EQ(report.Find("present_mode")->AsString(), "Present");
    CHECK_EQ(report.Find("schema")->AsUInt32(), 1u);
    CHECK(report.Find("success")->AsBool());
    CHECK_EQ(report.Find("outcome")->AsString(), "swapchain-intercepted");
    CHECK_EQ(report.Find("frames_before_resize")->AsUInt32(), 3u);
    CHECK_EQ(report.Find("frames_after_resize")->AsUInt32(), 2u);
    CHECK(report.Find("stats_ok")->AsBool());
    CHECK(report.Find("checksum_match")->AsBool());
    CHECK(report.Find("resized_checksum_match")->AsBool());
    const auto* direct = report.Find("direct");
    CHECK(direct && direct->IsObject());
    CHECK(direct->Find("pipeline_created")->AsBool());
    CHECK(direct->Find("present_attempted")->AsBool());
    CHECK(direct->Find("resize_attempted")->AsBool());
    CHECK(direct->Find("window_resize_ok")->AsBool());
    CHECK(direct->Find("resize_ok")->AsBool());
    CHECK_EQ(direct->Find("frames_presented")->AsUInt32(), 5u);
    CHECK_EQ(direct->Find("resized_width")->AsUInt32(), 320u);
    CHECK_EQ(direct->Find("resized_height")->AsUInt32(), 240u);
    CHECK_EQ(direct->Find("resized_checksum")->AsString(), "0x428a84fa4e044325");
    const auto* intercept = report.Find("intercept");
    CHECK(intercept && intercept->IsObject());
    CHECK_EQ(intercept->Find("swapchains_created")->AsUInt64(), 1ull);
    CHECK_EQ(intercept->Find("present_calls")->AsUInt64(), 5ull);
    CHECK_EQ(intercept->Find("present_s_ok")->AsUInt64(), 5ull);
    CHECK_EQ(intercept->Find("present1_calls")->AsUInt64(), 0ull);
    CHECK_EQ(intercept->Find("resize_calls")->AsUInt64(), 1ull);
    CHECK_EQ(intercept->Find("last_present_hresult_hex")->AsString(), "0x00000000");
}

VULTRA_TEST(translation_present1_json) {
    vultra::translate::SwapchainProbeResult result;
    result.success = true;
    result.outcome = "present1-intercepted";
    result.present_mode = "Present1";
    result.stats_available = true;
    result.stats_reset_ok = true;
    result.stats_ok = true;
    result.entry_points_differ = true;
    result.proxy_forwarded_to_system32 = true;
    result.checksum_match = true;
    result.resized_checksum_match = true;
    result.match = true;
    result.cleanup_ok = true;
    result.direct.attempted = true;
    result.direct.loaded = true;
    result.direct.device_created = true;
    result.direct.swapchain_created = true;
    result.direct.vs_compiled = true;
    result.direct.ps_compiled = true;
    result.direct.pipeline_created = true;
    result.direct.draw_issued = true;
    result.direct.readback_ok = true;
    result.direct.pixels_match = true;
    result.direct.resized_pixels_match = true;
    result.direct.present_attempted = true;
    result.direct.present_ok = true;
    result.direct.resize_attempted = true;
    result.direct.window_resize_ok = true;
    result.direct.resize_ok = true;
    result.direct.driver_type_requested = "hardware";
    result.direct.feature_level = 45312;
    result.direct.frames_presented = 5;
    result.direct.last_present_count = 5;
    result.direct.checksum = 0x3e909f32e8ba2325ull;
    result.direct.resized_checksum = 0x428a84fa4e044325ull;
    result.proxy = result.direct;
    result.intercept.version = vultra::translate::kProxyInterceptStatsVersion;
    result.intercept.struct_size =
        static_cast<uint32_t>(sizeof(vultra::translate::ProxyInterceptStats));
    result.intercept.swapchains_created = 1;
    result.intercept.present1_calls = 5;
    result.intercept.present1_ok = 5;
    result.intercept.present1_s_ok = 5;
    result.intercept.resize_calls = 1;
    result.intercept.last_present1_hresult = 0;

    const auto report = vultra::translate::SwapchainProbeToJson(result, "test build",
                                                                "2026-01-01T00:00:00Z");
    CHECK_EQ(report.Find("tool")->AsString(), "vultra_translation_present1");
    CHECK_EQ(report.Find("present_mode")->AsString(), "Present1");
    CHECK_EQ(report.Find("outcome")->AsString(), "present1-intercepted");
    CHECK(report.Find("success")->AsBool());
    const auto* intercept = report.Find("intercept");
    CHECK_EQ(intercept->Find("present_calls")->AsUInt64(), 0ull);
    CHECK_EQ(intercept->Find("present1_calls")->AsUInt64(), 5ull);
    CHECK_EQ(intercept->Find("present1_s_ok")->AsUInt64(), 5ull);
    CHECK_EQ(intercept->Find("present1_failed")->AsUInt64(), 0ull);
    CHECK_EQ(intercept->Find("present1_occluded")->AsUInt64(), 0ull);
    CHECK_EQ(intercept->Find("last_present1_hresult_hex")->AsString(), "0x00000000");
    CHECK_EQ(intercept->Find("last_present1_flags")->AsUInt32(), 0u);
    CHECK_EQ(intercept->Find("last_present1_dirty_rects")->AsUInt32(), 0u);
    CHECK_EQ(intercept->Find("last_present1_scroll_rect")->AsUInt32(), 0u);
}

VULTRA_TEST(translation_present1_failure_json) {
    vultra::translate::SwapchainProbeResult result;
    result.outcome = "failed";
    result.present_mode = "Present1";
    result.error = "Present1 failed (0x887A0001)";
    result.stats_available = true;
    result.stats_ok = false;
    result.intercept.version = vultra::translate::kProxyInterceptStatsVersion;
    result.intercept.struct_size =
        static_cast<uint32_t>(sizeof(vultra::translate::ProxyInterceptStats));
    result.intercept.present1_calls = 5;
    result.intercept.present1_failed = 1;
    result.intercept.present1_occluded = 1;
    result.intercept.last_present1_hresult = static_cast<int32_t>(0x887A0001);

    const auto report = vultra::translate::SwapchainProbeToJson(result, "test build",
                                                                "2026-01-01T00:00:00Z");
    CHECK_EQ(report.Find("tool")->AsString(), "vultra_translation_present1");
    CHECK(!report.Find("success")->AsBool());
    CHECK_EQ(report.Find("error")->AsString(), "Present1 failed (0x887A0001)");
    const auto* intercept = report.Find("intercept");
    CHECK_EQ(intercept->Find("present1_calls")->AsUInt64(), 5ull);
    CHECK_EQ(intercept->Find("present1_failed")->AsUInt64(), 1ull);
    CHECK_EQ(intercept->Find("present1_occluded")->AsUInt64(), 1ull);
    CHECK_EQ(intercept->Find("last_present1_hresult_hex")->AsString(), "0x887A0001");
}

VULTRA_TEST(translation_swapchain_failure_json) {
    vultra::translate::SwapchainProbeResult result;
    result.outcome = "failed";
    result.error = "proxy interception counters do not match the expected calls";
    result.stats_available = true;
    result.stats_ok = false;
    result.proxy.attempted = true;
    result.proxy.error = "ResizeBuffers failed (0x887A0001)";
    result.proxy.resize_hresult = static_cast<int32_t>(0x887A0001);
    result.intercept.version = vultra::translate::kProxyInterceptStatsVersion;
    result.intercept.struct_size =
        static_cast<uint32_t>(sizeof(vultra::translate::ProxyInterceptStats));
    result.intercept.swapchains_created = 1;
    result.intercept.present_calls = 5;
    result.intercept.present_failed = 1;

    const auto report = vultra::translate::SwapchainProbeToJson(result, "test build",
                                                                "2026-01-01T00:00:00Z");
    CHECK(!report.Find("success")->AsBool());
    CHECK_EQ(report.Find("outcome")->AsString(), "failed");
    CHECK_EQ(report.Find("error")->AsString(),
             "proxy interception counters do not match the expected calls");
    CHECK(!report.Find("stats_ok")->AsBool());
    CHECK_EQ(report.Find("proxy")->Find("resize_hresult_hex")->AsString(), "0x887A0001");
    CHECK_EQ(report.Find("intercept")->Find("present_failed")->AsUInt64(), 1ull);
}

VULTRA_TEST(dxgi_proxy_exports) {
    wchar_t module_path[MAX_PATH] = {};
    const DWORD length = GetModuleFileNameW(nullptr, module_path, MAX_PATH);
    CHECK(length > 0 && length < MAX_PATH);
    const std::filesystem::path proxy =
        std::filesystem::path(module_path).parent_path() / L"vultra_dxgi_proxy.dll";
    HMODULE module = LoadLibraryW(proxy.c_str());
    CHECK(module != nullptr);
    if (module == nullptr) return;

    CHECK(GetProcAddress(module, "CreateDXGIFactory") != nullptr);
    CHECK(GetProcAddress(module, "CreateDXGIFactory1") != nullptr);
    CHECK(GetProcAddress(module, "CreateDXGIFactory2") != nullptr);
    CHECK(GetProcAddress(module, "DXGIDeclareAdapterRemovalSupport") != nullptr);
    CHECK(GetProcAddress(module, "DXGIGetDebugInterface1") != nullptr);
    CHECK(GetProcAddress(module, "VultraProxyGetInterceptStats") != nullptr);
    CHECK(GetProcAddress(module, "VultraProxyResetInterceptStats") != nullptr);
    // Do not call VultraProxyGetRealDllPath here: it loads System32 dxgi.dll.
    using GetStatsFn = void(WINAPI*)(vultra::translate::ProxyInterceptStats*, uint32_t);
    using ResetStatsFn = void(WINAPI*)();
    const auto get_stats = reinterpret_cast<GetStatsFn>(
        GetProcAddress(module, "VultraProxyGetInterceptStats"));
    const auto reset_stats = reinterpret_cast<ResetStatsFn>(
        GetProcAddress(module, "VultraProxyResetInterceptStats"));
    if (get_stats != nullptr && reset_stats != nullptr) {
        reset_stats();
        vultra::translate::ProxyInterceptStats stats{};
        get_stats(&stats, static_cast<uint32_t>(sizeof(stats)));
        CHECK_EQ(stats.version, vultra::translate::kProxyInterceptStatsVersion);
        CHECK_EQ(stats.struct_size,
                 static_cast<uint32_t>(sizeof(vultra::translate::ProxyInterceptStats)));
        CHECK_EQ(stats.swapchains_created, 0ull);
        CHECK_EQ(stats.present1_calls, 0ull);
    }
    FreeLibrary(module);
}

VULTRA_TEST(translation_dxgi_factory_json) {
    vultra::translate::DxgiFactoryProbeResult result;
    result.success = true;
    result.outcome = "dxgi-factory-intercepted";
    result.stats_available = true;
    result.stats_reset_ok = true;
    result.stats_ok = true;
    result.entry_points_differ = true;
    result.proxy_forwarded_to_system32 = true;
    result.checksum_match = true;
    result.resized_checksum_match = true;
    result.match = true;
    result.cleanup_ok = true;
    result.direct.attempted = true;
    result.direct.loaded = true;
    result.direct.device_created = true;
    result.direct.factory_created = true;
    result.direct.legacy_factory_created = true;
    result.direct.legacy_enum_adapters1 = true;
    result.direct.legacy_is_current = true;
    result.direct.swapchain_created = true;
    result.direct.pipeline_created = true;
    result.direct.draw_issued = true;
    result.direct.readback_ok = true;
    result.direct.pixels_match = true;
    result.direct.resized_pixels_match = true;
    result.direct.present_attempted = true;
    result.direct.present_ok = true;
    result.direct.resize_attempted = true;
    result.direct.window_resize_ok = true;
    result.direct.resize_ok = true;
    result.direct.driver_type_requested = "hardware";
    result.direct.feature_level = 45312;
    result.direct.frames_presented = 5;
    result.direct.last_present_count = 5;
    result.direct.checksum = 0x3e909f32e8ba2325ull;
    result.direct.resized_checksum = 0x428a84fa4e044325ull;
    result.direct.width = 256;
    result.direct.height = 256;
    result.direct.resized_width = 320;
    result.direct.resized_height = 240;
    result.proxy = result.direct;
    result.intercept.version = vultra::translate::kProxyInterceptStatsVersion;
    result.intercept.struct_size =
        static_cast<uint32_t>(sizeof(vultra::translate::ProxyInterceptStats));
    result.intercept.swapchains_created = 1;
    result.intercept.present1_calls = 5;
    result.intercept.present1_ok = 5;
    result.intercept.present1_s_ok = 5;
    result.intercept.resize_calls = 1;

    const auto report = vultra::translate::DxgiFactoryProbeToJson(result, "test build",
                                                                  "2026-01-01T00:00:00Z");
    CHECK_EQ(report.Find("tool")->AsString(), "vultra_translation_dxgi_factory");
    CHECK_EQ(report.Find("swapchain_source")->AsString(), "CreateSwapChainForHwnd");
    CHECK(report.Find("success")->AsBool());
    CHECK(report.Find("stats_ok")->AsBool());
    CHECK(report.Find("checksum_match")->AsBool());
    const auto* direct = report.Find("direct");
    CHECK(direct->Find("factory_created")->AsBool());
    CHECK(direct->Find("legacy_factory_created")->AsBool());
    CHECK(direct->Find("legacy_enum_adapters1")->AsBool());
    CHECK(direct->Find("legacy_is_current")->AsBool());
    CHECK_EQ(direct->Find("legacy_qi_hresult_hex")->AsString(), "0x00000000");
    CHECK_EQ(direct->Find("legacy_enum_hresult_hex")->AsString(), "0x00000000");
    CHECK(direct->Find("swapchain_created")->AsBool());
    CHECK_EQ(direct->Find("create_swapchain_hresult_hex")->AsString(), "0x00000000");
    CHECK_EQ(direct->Find("checksum")->AsString(), "0x3e909f32e8ba2325");
    const auto* intercept = report.Find("intercept");
    CHECK_EQ(intercept->Find("present_calls")->AsUInt64(), 0ull);
    CHECK_EQ(intercept->Find("present1_calls")->AsUInt64(), 5ull);
    CHECK_EQ(intercept->Find("resize_calls")->AsUInt64(), 1ull);
}

VULTRA_TEST(translation_dxgi_factory_failure_json) {
    vultra::translate::DxgiFactoryProbeResult result;
    result.outcome = "failed";
    result.error = "proxy path: CreateSwapChainForHwnd failed (0x887A0001)";
    result.stats_available = true;
    result.stats_ok = false;
    result.proxy.attempted = true;
    result.proxy.error = "CreateSwapChainForHwnd failed (0x887A0001)";
    result.proxy.create_swapchain_hresult = static_cast<int32_t>(0x887A0001);
    result.intercept.version = vultra::translate::kProxyInterceptStatsVersion;
    result.intercept.struct_size =
        static_cast<uint32_t>(sizeof(vultra::translate::ProxyInterceptStats));
    result.intercept.swapchains_created = 1;
    result.intercept.present1_calls = 0;

    const auto report = vultra::translate::DxgiFactoryProbeToJson(result, "test build",
                                                                  "2026-01-01T00:00:00Z");
    CHECK(!report.Find("success")->AsBool());
    CHECK_EQ(report.Find("outcome")->AsString(), "failed");
    CHECK_EQ(report.Find("error")->AsString(),
             "proxy path: CreateSwapChainForHwnd failed (0x887A0001)");
    CHECK_EQ(report.Find("proxy")->Find("create_swapchain_hresult_hex")->AsString(),
             "0x887A0001");
    CHECK_EQ(report.Find("intercept")->Find("present1_calls")->AsUInt64(), 0ull);
}

VULTRA_TEST(translation_app_capture_json) {
    vultra::translate::AppCaptureResult result;
    result.success = true;
    result.outcome = "app-capture-validated";
    result.app_path = "C:\\build\\vultra_d3d11_app.exe";
    result.direct_dir = "C:\\temp\\direct";
    result.proxy_dir = "C:\\temp\\proxy";
    result.capture_path = "C:\\temp\\proxy\\capture.txt";
    result.capture_file_found = true;
    result.window_on_secondary = true;
    result.window_moved = true;
    result.window_x = 0;
    result.window_y = 1080;
    result.window_width = 256;
    result.window_height = 256;
    result.direct_exit_code = 0;
    result.proxy_exit_code = 0;
    result.frames_captured = 5;
    result.capture_errors = 0;
    result.width = 256;
    result.height = 256;
    result.format = 87;
    result.expected_checksum = "0x3e909f32e8ba2325";
    result.first_checksum = result.expected_checksum;
    result.last_checksum = result.expected_checksum;
    result.checksums_match = true;
    result.reference_available = true;
    result.reference_width = 256;
    result.reference_height = 256;
    result.reference_format = 87;
    result.reference_checksum = "0x3e909f32e8ba2325";
    result.cleanup_ok = true;

    const auto report = vultra::translate::AppCaptureToJson(result, "test build",
                                                            "2026-01-01T00:00:00Z");
    CHECK_EQ(report.Find("tool")->AsString(), "vultra_translation_app_capture");
    CHECK_EQ(report.Find("schema")->AsUInt32(), 1u);
    CHECK(report.Find("success")->AsBool());
    CHECK_EQ(report.Find("outcome")->AsString(), "app-capture-validated");
    CHECK_EQ(report.Find("frames_captured")->AsUInt32(), 5u);
    CHECK(report.Find("window_on_secondary")->AsBool());
    CHECK(report.Find("window_moved")->AsBool());
    CHECK_EQ(report.Find("window_y")->AsInt(), 1080);
    CHECK_EQ(report.Find("window_width")->AsUInt32(), 256u);
    CHECK_EQ(report.Find("capture_errors")->AsUInt32(), 0u);
    CHECK_EQ(report.Find("width")->AsUInt32(), 256u);
    CHECK_EQ(report.Find("height")->AsUInt32(), 256u);
    CHECK_EQ(report.Find("format")->AsUInt32(), 87u);
    CHECK(report.Find("checksums_match")->AsBool());
    CHECK(report.Find("reference_available")->AsBool());
    CHECK_EQ(report.Find("reference_width")->AsUInt32(), 256u);
    CHECK_EQ(report.Find("reference_height")->AsUInt32(), 256u);
    CHECK_EQ(report.Find("reference_format")->AsUInt32(), 87u);
    CHECK_EQ(report.Find("reference_checksum")->AsString(), "0x3e909f32e8ba2325");
    CHECK_EQ(report.Find("first_checksum")->AsString(), "0x3e909f32e8ba2325");
    CHECK(report.Find("cleanup_ok")->AsBool());
}

VULTRA_TEST(translation_app_capture_failure_json) {
    vultra::translate::AppCaptureResult result;
    result.outcome = "failed";
    result.error = "proxy run exited 1";
    result.direct_exit_code = 0;
    result.proxy_exit_code = 1;
    result.frames_captured = 0;
    result.capture_errors = 1;
    result.capture_file_found = false;
    result.expected_checksum = "0x3e909f32e8ba2325";
    result.checksums_match = false;
    result.cleanup_ok = true;

    const auto report = vultra::translate::AppCaptureToJson(result, "test build",
                                                            "2026-01-01T00:00:00Z");
    CHECK(!report.Find("success")->AsBool());
    CHECK_EQ(report.Find("outcome")->AsString(), "failed");
    CHECK_EQ(report.Find("error")->AsString(), "proxy run exited 1");
    CHECK_EQ(report.Find("proxy_exit_code")->AsInt(), 1);
    CHECK(!report.Find("checksums_match")->AsBool());
}

VULTRA_TEST(translation_game_capture_json) {
    vultra::translate::GameCaptureResult result;
    result.success = true;
    result.outcome = "game-shaders-extracted";
    result.game_path = "D:\\Games\\REPO.exe";
    result.game_dir = "D:\\Games";
    result.game_args = "-force-d3d11 -screen-fullscreen 0";
    result.capture_path = "C:\\temp\\capture.txt";
    result.require_shaders = true;
    result.proxies_staged = true;
    result.stale_proxies_removed = false;
    result.process_started = true;
    result.process_exited = true;
    result.terminated = true;
    result.exit_code = 1;
    result.capture_file_found = true;
    result.frames_captured = 11;
    result.distinct_checksums = 11;
    result.capture_errors = 0;
    result.capture_end_reason = "frame-threshold";
    result.secondary_display_found = true;
    result.game_window_on_secondary = true;
    result.game_window_moved = true;
    result.game_window_x = 0;
    result.game_window_y = 1080;
    result.game_window_width = 1280;
    result.game_window_height = 720;
    result.relaunched_processes_terminated = 1;
    result.frame_capture_ok = true;
    result.shader_capture_ok = true;
    result.shaders_captured = 110;
    result.vs_shaders = 55;
    result.ps_shaders = 55;
    result.shader_bytes = 164108;
    result.distinct_shader_bytes = 120000;
    result.distinct_shader_hashes = 77;
    result.shader_inventory_checksum = 0x1122334455667788ull;
    result.shader_inventory_complete = true;
    result.invalid_shader_entries = 0;
    result.width = 1280;
    result.height = 720;
    result.format = 28;
    result.first_checksum = "0x26553d972f7c1775";
    result.last_checksum = "0x328a5dc013f796e0";
    result.min_frames = 10;
    result.timeout_seconds = 30;
    result.cleanup_ok = true;

    const auto report = vultra::translate::GameCaptureToJson(result, "test build",
                                                             "2026-01-01T00:00:00Z");
    CHECK_EQ(report.Find("tool")->AsString(), "vultra_translation_game_shaders");
    CHECK_EQ(report.Find("schema")->AsUInt32(), 1u);
    CHECK(report.Find("success")->AsBool());
    CHECK_EQ(report.Find("outcome")->AsString(), "game-shaders-extracted");
    CHECK_EQ(report.Find("frames_captured")->AsUInt32(), 11u);
    CHECK_EQ(report.Find("distinct_checksums")->AsUInt32(), 11u);
    CHECK_EQ(report.Find("capture_end_reason")->AsString(), "frame-threshold");
    CHECK(report.Find("secondary_display_found")->AsBool());
    CHECK(report.Find("game_window_on_secondary")->AsBool());
    CHECK(report.Find("game_window_moved")->AsBool());
    CHECK_EQ(report.Find("game_window_y")->AsInt(), 1080);
    CHECK_EQ(report.Find("relaunched_processes_terminated")->AsUInt32(), 1u);
    CHECK(report.Find("require_shaders")->AsBool());
    CHECK(report.Find("frame_capture_ok")->AsBool());
    CHECK(report.Find("shader_capture_ok")->AsBool());
    CHECK_EQ(report.Find("shaders_captured")->AsUInt32(), 110u);
    CHECK_EQ(report.Find("vs_shaders")->AsUInt32(), 55u);
    CHECK_EQ(report.Find("ps_shaders")->AsUInt32(), 55u);
    CHECK_EQ(report.Find("shader_bytes")->AsUInt64(), 164108ull);
    CHECK_EQ(report.Find("distinct_shader_bytes")->AsUInt64(), 120000ull);
    CHECK_EQ(report.Find("distinct_shader_hashes")->AsUInt32(), 77u);
    CHECK_EQ(report.Find("shader_inventory_checksum")->AsString(),
             "0x1122334455667788");
    CHECK(report.Find("shader_inventory_complete")->AsBool());
    CHECK_EQ(report.Find("invalid_shader_entries")->AsUInt32(), 0u);
    CHECK_EQ(report.Find("width")->AsUInt32(), 1280u);
    CHECK_EQ(report.Find("height")->AsUInt32(), 720u);
    CHECK_EQ(report.Find("format")->AsUInt32(), 28u);
    CHECK_EQ(report.Find("first_checksum")->AsString(), "0x26553d972f7c1775");
    CHECK(report.Find("process_exited")->AsBool());
    CHECK(report.Find("capture_file_found")->AsBool());
    CHECK(!report.Find("stale_proxies_removed")->AsBool());
    CHECK(report.Find("cleanup_ok")->AsBool());
}

VULTRA_TEST(shader_inventory_manifest) {
    namespace fs = std::filesystem;
    const auto directory = fs::temp_directory_path() /
                           ("vultra-shader-inventory-" + vultra::paths::TimestampForFilename());
    std::error_code ec;
    fs::remove_all(directory, ec);
    fs::create_directories(directory, ec);
    CHECK(!ec);

    const std::vector<uint8_t> vs_bytes = {0x01, 0x02, 0x03, 0x04};
    const std::vector<uint8_t> ps_bytes = {0x10, 0x20, 0x30, 0x40, 0x50, 0x60};
    const auto write_file = [](const fs::path& path, const std::vector<uint8_t>& bytes) {
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()),
                  static_cast<std::streamsize>(bytes.size()));
        return out.good();
    };
    CHECK(write_file(directory / "vs.dxbc", vs_bytes));
    CHECK(write_file(directory / "ps.dxbc", ps_bytes));

    const uint64_t vs_hash = vultra::checksum::Fnv1a64(vs_bytes.data(), vs_bytes.size());
    const uint64_t ps_hash = vultra::checksum::Fnv1a64(ps_bytes.data(), ps_bytes.size());
    {
        std::ofstream manifest(directory / "manifest.txt");
        char line[256] = {};
        std::snprintf(line, sizeof(line), "stage=vs file=vs.dxbc size=4 hash=0x%016llx\n",
                      static_cast<unsigned long long>(vs_hash));
        manifest << line;
        std::snprintf(line, sizeof(line), "stage=ps file=ps.dxbc size=6 hash=0x%016llx\n",
                      static_cast<unsigned long long>(ps_hash));
        manifest << line;
        std::snprintf(line, sizeof(line), "stage=ps file=ps.dxbc size=6 hash=0x%016llx\n",
                      static_cast<unsigned long long>(ps_hash));
        manifest << line;
    }

    const auto inventory = vultra::translate::ReadShaderInventory(directory);
    CHECK(inventory.manifest_found);
    CHECK(inventory.complete);
    CHECK_EQ(inventory.entries, 3u);
    CHECK_EQ(inventory.vs, 1u);
    CHECK_EQ(inventory.ps, 2u);
    CHECK_EQ(inventory.bytes, 16ull);
    CHECK_EQ(inventory.distinct_bytes, 10ull);
    CHECK_EQ(inventory.distinct_hashes, 2u);
    CHECK_EQ(inventory.invalid_entries, 0u);

    std::vector<uint64_t> hashes = {vs_hash, ps_hash};
    std::sort(hashes.begin(), hashes.end());
    uint64_t expected_checksum = 14695981039346656037ull;
    for (const uint64_t hash : hashes) {
        for (int shift = 0; shift < 64; shift += 8) {
            expected_checksum ^= (hash >> shift) & 0xff;
            expected_checksum *= 1099511628211ull;
        }
    }
    CHECK_EQ(inventory.checksum, expected_checksum);

    {
        std::ofstream manifest(directory / "manifest.txt", std::ios::app);
        manifest << "stage=vs file=missing.dxbc size=4 hash=0x0000000000000001\n";
        char line[256] = {};
        std::snprintf(line, sizeof(line), "stage=ps file=ps.dxbc size=99 hash=0x%016llx\n",
                      static_cast<unsigned long long>(ps_hash));
        manifest << line;
    }
    const auto invalid = vultra::translate::ReadShaderInventory(directory);
    CHECK(!invalid.complete);
    CHECK_EQ(invalid.invalid_entries, 2u);
    CHECK(!invalid.error.empty());

    fs::remove_all(directory, ec);
}

VULTRA_TEST(translation_game_capture_failure_json) {
    vultra::translate::GameCaptureResult result;
    result.outcome = "failed";
    result.error = "not enough frames were captured";
    result.process_started = true;
    result.proxies_staged = true;
    result.frames_captured = 2;
    result.min_frames = 10;
    result.capture_errors = 0;
    result.cleanup_ok = true;

    const auto report = vultra::translate::GameCaptureToJson(result, "test build",
                                                             "2026-01-01T00:00:00Z");
    CHECK(!report.Find("success")->AsBool());
    CHECK_EQ(report.Find("outcome")->AsString(), "failed");
    CHECK_EQ(report.Find("error")->AsString(), "not enough frames were captured");
    CHECK_EQ(report.Find("frames_captured")->AsUInt32(), 2u);
}

VULTRA_TEST(translation_shader_json) {
    vultra::translate::ShaderProbeResult result;
    result.success = true;
    result.outcome = "translated-render-presented";
    result.app_capture_ok = true;
    result.shaders_captured = 2;
    result.vs_dxbc_bytes = 512;
    result.ps_dxbc_bytes = 660;
    result.vs_spirv_bytes = 448;
    result.ps_spirv_bytes = 540;
    result.vs_dxbc_hash = "0x1111111111111111";
    result.ps_dxbc_hash = "0x2222222222222222";
    result.vs_spirv_hash = "0x3333333333333333";
    result.ps_spirv_hash = "0x4444444444444444";
    result.dxc_found = true;
    result.spirv_val_found = true;
    result.spirv_val_path = "C:\\VulkanSDK\\Bin\\spirv-val.exe";
    result.vs_compile_ok = true;
    result.ps_compile_ok = true;
    result.spirv_val_ok = true;
    result.validation_requested = true;
    result.validation_enabled = true;
    result.validation_note = "validation layer enabled";
    result.pipeline_created = true;
    result.render_ok = true;
    result.present_requested = true;
    result.presented = true;
    result.present_readback_match = true;
    result.present_readback_supported = true;
    result.present_api_validation_requested = true;
    result.present_validation_attempted = true;
    result.present_validated = true;
    result.present_reference_checksum_match = true;
    result.present_checksum = 0x3e909f32e8ba2325ull;
    result.present_format = "B8G8R8A8_UNORM";
    result.present_mode = "mailbox";
    result.present_window_x = 0;
    result.present_window_y = 1080;
    result.present_window_width = 256;
    result.present_window_height = 256;
    result.pixels_match = true;
    result.reference_available = true;
    result.comparison_ran = true;
    result.max_delta = 0;
    result.d3d11_reference_checksum = "0x3e909f32e8ba2325";
    result.reference_width = 256;
    result.reference_height = 256;
    result.rendered_checksum = 0x0cdfd7858b7a2325ull;
    result.width = 256;
    result.height = 256;
    result.format = "R8G8B8A8_UNORM";

    const auto report = vultra::translate::ShaderProbeToJson(result, "test build",
                                                             "2026-01-01T00:00:00Z");
    CHECK_EQ(report.Find("tool")->AsString(), "vultra_translation_render_present");
    CHECK_EQ(report.Find("schema")->AsUInt32(), 1u);
    CHECK(report.Find("success")->AsBool());
    CHECK_EQ(report.Find("shaders_captured")->AsUInt32(), 2u);
    CHECK_EQ(report.Find("vs_dxbc_bytes")->AsUInt32(), 512u);
    CHECK_EQ(report.Find("ps_spirv_bytes")->AsUInt32(), 540u);
    CHECK(report.Find("spirv_val_found")->AsBool());
    CHECK(report.Find("spirv_val_ok")->AsBool());
    CHECK_EQ(report.Find("spirv_val_path")->AsString(),
             "C:\\VulkanSDK\\Bin\\spirv-val.exe");
    CHECK(report.Find("validation_requested")->AsBool());
    CHECK(report.Find("validation_enabled")->AsBool());
    CHECK_EQ(report.Find("validation_note")->AsString(), "validation layer enabled");
    CHECK(report.Find("pipeline_created")->AsBool());
    CHECK(report.Find("present_requested")->AsBool());
    CHECK(report.Find("presented")->AsBool());
    CHECK(report.Find("present_readback_match")->AsBool());
    CHECK(report.Find("present_readback_supported")->AsBool());
    CHECK(report.Find("present_api_validation_requested")->AsBool());
    CHECK(report.Find("present_validation_attempted")->AsBool());
    CHECK(report.Find("present_validated")->AsBool());
    CHECK(report.Find("present_reference_checksum_match")->AsBool());
    CHECK_EQ(report.Find("present_checksum")->AsString(), "0x3e909f32e8ba2325");
    CHECK_EQ(report.Find("present_format")->AsString(), "B8G8R8A8_UNORM");
    CHECK_EQ(report.Find("present_mode")->AsString(), "mailbox");
    CHECK_EQ(report.Find("present_window_y")->AsInt(), 1080);
    CHECK_EQ(report.Find("present_window_width")->AsUInt32(), 256u);
    CHECK(report.Find("pixels_match")->AsBool());
    CHECK(report.Find("reference_available")->AsBool());
    CHECK(report.Find("comparison_ran")->AsBool());
    CHECK_EQ(report.Find("max_delta")->AsUInt32(), 0u);
    CHECK_EQ(report.Find("d3d11_reference_checksum")->AsString(), "0x3e909f32e8ba2325");
    CHECK_EQ(report.Find("rendered_checksum")->AsString(), "0x0cdfd7858b7a2325");
}

VULTRA_TEST(translation_shader_failure_json) {
    vultra::translate::ShaderProbeResult result;
    result.outcome = "failed";
    result.error = "dxc pixel compilation failed";
    result.app_capture_ok = true;
    result.shaders_captured = 2;
    result.vs_compile_ok = true;
    result.ps_compile_ok = false;

    const auto report = vultra::translate::ShaderProbeToJson(result, "test build",
                                                             "2026-01-01T00:00:00Z");
    CHECK(!report.Find("success")->AsBool());
    CHECK_EQ(report.Find("outcome")->AsString(), "failed");
    CHECK_EQ(report.Find("error")->AsString(), "dxc pixel compilation failed");
    CHECK(!report.Find("ps_compile_ok")->AsBool());
    CHECK(!report.Find("spirv_val_found")->AsBool());
}

VULTRA_TEST(game_matrix_identity_uniform) {
    const std::vector<uint8_t> data = vultra::translate::GameMatrixIdentityUniformData();
    CHECK_EQ(data.size(), 400u);
    const auto* values = reinterpret_cast<const float*>(data.data());
    CHECK_NEAR(values[0], 1.0f, 1e-6);
    CHECK_NEAR(values[5], 1.0f, 1e-6);
    CHECK_NEAR(values[10], 1.0f, 1e-6);
    CHECK_NEAR(values[15], 1.0f, 1e-6);
    // cb1 starts at float index 16; cb1[17] starts at 16 + 17*4 = 84.
    CHECK_NEAR(values[84], 1.0f, 1e-6);
    CHECK_NEAR(values[89], 1.0f, 1e-6);
    CHECK_NEAR(values[94], 1.0f, 1e-6);
    CHECK_NEAR(values[99], 1.0f, 1e-6);
    CHECK_NEAR(values[85], 0.0f, 1e-6);
    CHECK_NEAR(values[83], 0.0f, 1e-6);
}

VULTRA_TEST(translation_game_shader_json) {
    vultra::translate::GameShaderProbeResult result;
    result.success = true;
    result.outcome = "game-shader-translated";
    result.translated_vs = "supplied-vs";
    result.translator = "external-backend";
    result.backend_name = "dxbc_compiler.exe";
    result.backend_path = "C:\\tools\\dxbc_compiler.exe";
    result.vs_dxbc_path = "C:\\capture\\shader_2_vs.dxbc";
    result.vs_dxbc_bytes = 636;
    result.vs_dxbc_hash = "0x9a2a922d7dd90590";
    result.ps_dxbc_path = "C:\\capture\\shader_3_ps.dxbc";
    result.ps_dxbc_bytes = 244;
    result.ps_dxbc_hash = "0x391092b7a0b9817f";
    result.vs_spirv_bytes = 4388;
    result.ps_spirv_bytes = 852;
    result.vs_spirv_hash = "0xaaaaaaaaaaaaaaaa";
    result.ps_spirv_hash = "0xbbbbbbbbbbbbbbbb";
    result.format = "R8G8B8A8_UNORM";
    result.vulkan_gpu = "NVIDIA RTX 5060";
    result.d3d11_adapter = "NVIDIA GeForce RTX 5060";
    result.d3d11_feature_level = "0xB100";
    result.reference_available = true;
    result.width = 256;
    result.height = 256;
    result.reference_checksum = 0x1111111111111111ull;
    result.rendered_checksum = 0x2222222222222222ull;
    result.max_delta = 0;
    result.comparison_ran = true;
    result.pixels_match = true;
    result.pipeline_created = true;
    result.render_ok = true;
    result.denorm_fallback = true;
    result.validation_requested = true;
    result.validation_enabled = true;
    result.validation_clean = true;
    result.validation_error_count = 0;
    result.validation_note = "validation layer enabled";

    const auto report = vultra::translate::GameShaderProbeToJson(result, "test build",
                                                                "2026-01-01T00:00:00Z");
    CHECK_EQ(report.Find("tool")->AsString(), "vultra_translation_game_shader");
    CHECK_EQ(report.Find("schema")->AsUInt32(), 1u);
    CHECK(report.Find("success")->AsBool());
    CHECK_EQ(report.Find("outcome")->AsString(), "game-shader-translated");
    CHECK_EQ(report.Find("translated_vs")->AsString(), "supplied-vs");
    CHECK_EQ(report.Find("translator")->AsString(), "external-backend");
    CHECK_EQ(report.Find("backend_name")->AsString(), "dxbc_compiler.exe");
    CHECK_EQ(report.Find("backend_path")->AsString(), "C:\\tools\\dxbc_compiler.exe");
    CHECK_EQ(report.Find("vs_dxbc_bytes")->AsUInt32(), 636u);
    CHECK_EQ(report.Find("vs_dxbc_hash")->AsString(), "0x9a2a922d7dd90590");
    CHECK_EQ(report.Find("ps_dxbc_bytes")->AsUInt32(), 244u);
    CHECK_EQ(report.Find("ps_dxbc_hash")->AsString(), "0x391092b7a0b9817f");
    CHECK_EQ(report.Find("vs_spirv_bytes")->AsUInt32(), 4388u);
    CHECK_EQ(report.Find("ps_spirv_bytes")->AsUInt32(), 852u);
    CHECK_EQ(report.Find("vs_spirv_hash")->AsString(), "0xaaaaaaaaaaaaaaaa");
    CHECK_EQ(report.Find("ps_spirv_hash")->AsString(), "0xbbbbbbbbbbbbbbbb");
    CHECK_EQ(report.Find("format")->AsString(), "R8G8B8A8_UNORM");
    CHECK_EQ(report.Find("vulkan_gpu")->AsString(), "NVIDIA RTX 5060");
    CHECK_EQ(report.Find("d3d11_adapter")->AsString(), "NVIDIA GeForce RTX 5060");
    CHECK_EQ(report.Find("d3d11_feature_level")->AsString(), "0xB100");
    CHECK(report.Find("reference_available")->AsBool());
    CHECK(report.Find("comparison_ran")->AsBool());
    CHECK(report.Find("pixels_match")->AsBool());
    CHECK_EQ(report.Find("max_delta")->AsUInt32(), 0u);
    CHECK_EQ(report.Find("reference_checksum")->AsString(), "0x1111111111111111");
    CHECK_EQ(report.Find("rendered_checksum")->AsString(), "0x2222222222222222");
    CHECK(report.Find("denorm_flush_fallback")->AsBool());
    CHECK(report.Find("validation_clean")->AsBool());
    CHECK_EQ(report.Find("validation_error_count")->AsUInt32(), 0u);
    CHECK(report.Find("validation_enabled")->AsBool());
    CHECK(report.Find("note")->AsString().find("denorm_flush_fallback") !=
          std::string::npos);
}

VULTRA_TEST(report_selection_ignores_host_bridge) {
    namespace fs = std::filesystem;
    CHECK_EQ(std::string(vultra::reports::Prefix(vultra::reports::Kind::GpuList)), std::string("gpus-"));
    CHECK_EQ(std::string(vultra::reports::Prefix(vultra::reports::Kind::Benchmark)),
             std::string("benchmark-"));
    CHECK_EQ(std::string(vultra::reports::Prefix(vultra::reports::Kind::HostBridge)),
             std::string("bridge-host-"));
    CHECK_EQ(std::string(vultra::reports::Prefix(vultra::reports::Kind::HostMemoryBridge)),
             std::string("bridge-host-memory-"));
    CHECK_EQ(std::string(vultra::reports::Prefix(vultra::reports::Kind::D3d12Peer)),
             std::string("peer-d3d12-"));
    CHECK_EQ(std::string(vultra::reports::Prefix(vultra::reports::Kind::TranslationSample)),
             std::string("translation-sample-"));
    CHECK_EQ(std::string(vultra::reports::Prefix(vultra::reports::Kind::TranslationSwapchain)),
             std::string("translation-swapchain-"));
    CHECK_EQ(std::string(vultra::reports::Prefix(vultra::reports::Kind::TranslationPresent1)),
             std::string("translation-present1-"));
    CHECK_EQ(std::string(vultra::reports::Prefix(vultra::reports::Kind::TranslationDxgiFactory)),
             std::string("translation-dxgi-factory-"));
    CHECK_EQ(std::string(vultra::reports::Prefix(vultra::reports::Kind::TranslationAppCapture)),
             std::string("translation-app-capture-"));
    CHECK_EQ(std::string(vultra::reports::Prefix(vultra::reports::Kind::TranslationGameCapture)),
             std::string("translation-game-capture-"));
    CHECK_EQ(std::string(vultra::reports::Prefix(vultra::reports::Kind::TranslationGameShaders)),
             std::string("translation-game-shaders-"));
    CHECK_EQ(std::string(vultra::reports::Prefix(vultra::reports::Kind::TranslationRenderPresent)),
             std::string("translation-render-present-"));
    CHECK_EQ(std::string(vultra::reports::Prefix(vultra::reports::Kind::TranslationGameShader)),
             std::string("translation-game-shader-"));
    CHECK_EQ(std::string(vultra::reports::Prefix(vultra::reports::Kind::TranslationShader)),
             std::string("translation-shader-"));
    CHECK_EQ(std::string(vultra::reports::Prefix(vultra::reports::Kind::PeerVram)),
             std::string("peer-vram-"));
    CHECK_EQ(std::string(vultra::reports::Prefix(vultra::reports::Kind::TranslationProbe)),
             std::string("translation-probe-"));
    CHECK_EQ(std::string(vultra::reports::Prefix(vultra::reports::Kind::TranslationPassthrough)),
             std::string("translation-passthrough-"));
    CHECK_EQ(std::string(vultra::reports::Prefix(vultra::reports::Kind::TranslationPresent)),
             std::string("translation-present-"));
    CHECK_EQ(std::string(vultra::reports::Prefix(vultra::reports::Kind::TranslationAdapters)),
             std::string("translation-adapters-"));
    CHECK_EQ(std::string(vultra::reports::Prefix(vultra::reports::Kind::TranslationFeatures)),
             std::string("translation-features-"));
    CHECK_EQ(std::string(vultra::reports::Prefix(vultra::reports::Kind::PresentDistributed)),
             std::string("present-distributed-"));
    CHECK_EQ(std::string(vultra::reports::Prefix(vultra::reports::Kind::PresentLoop)),
             std::string("present-loop-"));
    CHECK_EQ(vultra::launcher::ReportPrefixForJob(vultra::launcher::JobKind::Benchmark),
             std::string("benchmark-"));
    CHECK_EQ(vultra::launcher::ReportPrefixForJob(vultra::launcher::JobKind::HostBridge),
             std::string("bridge-host-"));
    CHECK_EQ(vultra::launcher::ReportPrefixForJob(vultra::launcher::JobKind::HostMemoryBridge),
             std::string("bridge-host-memory-"));
    CHECK_EQ(vultra::launcher::ReportPrefixForJob(vultra::launcher::JobKind::ListGpus),
             std::string("gpus-"));

    const auto directory =
        fs::temp_directory_path() /
        ("vultra-report-selection-" + std::to_string(GetCurrentProcessId()) + "-" +
         vultra::paths::TimestampForFilename());
    std::error_code ec;
    fs::remove_all(directory, ec);
    fs::create_directories(directory, ec);
    CHECK(!ec);

    const auto benchmark_old = directory / "benchmark-20260101-000000.json";
    const auto benchmark_new = directory / "benchmark-20260101-000002.json";
    const auto host_bridge = directory / "bridge-host-20260101-000001.json";
    const auto host_memory = directory / "bridge-host-memory-20260101-000003.json";
    CHECK(vultra::platform::WriteTextFile(benchmark_old, "{}"));
    CHECK(vultra::platform::WriteTextFile(benchmark_new, "{}"));
    CHECK(vultra::platform::WriteTextFile(host_bridge, "{}"));
    CHECK(vultra::platform::WriteTextFile(host_memory, "{}"));
    fs::last_write_time(benchmark_old, fs::file_time_type::clock::now() - std::chrono::hours(3), ec);
    CHECK(!ec);
    fs::last_write_time(benchmark_new, fs::file_time_type::clock::now() - std::chrono::hours(2), ec);
    CHECK(!ec);
    fs::last_write_time(host_bridge, fs::file_time_type::clock::now() - std::chrono::hours(1), ec);
    CHECK(!ec);
    fs::last_write_time(host_memory, fs::file_time_type::clock::now(), ec);
    CHECK(!ec);

    const auto benchmark_reports = vultra::paths::FindReportsByPrefix(
        directory, vultra::reports::Prefix(vultra::reports::Kind::Benchmark));
    CHECK_EQ(benchmark_reports.size(), static_cast<size_t>(2));
    CHECK_EQ(benchmark_reports[0].filename().string(), std::string("benchmark-20260101-000002.json"));
    CHECK_EQ(benchmark_reports[1].filename().string(), std::string("benchmark-20260101-000000.json"));

    const auto host_bridge_reports = vultra::paths::FindReportsByPrefix(
        directory, vultra::reports::Prefix(vultra::reports::Kind::HostBridge));
    CHECK_EQ(host_bridge_reports.size(), static_cast<size_t>(1));
    CHECK_EQ(host_bridge_reports[0].filename().string(), std::string("bridge-host-20260101-000001.json"));

    const auto host_memory_reports = vultra::paths::FindReportsByPrefix(
        directory, vultra::reports::Prefix(vultra::reports::Kind::HostMemoryBridge));
    CHECK_EQ(host_memory_reports.size(), static_cast<size_t>(1));
    CHECK_EQ(host_memory_reports[0].filename().string(),
             std::string("bridge-host-memory-20260101-000003.json"));

    fs::remove_all(directory, ec);
}

VULTRA_TEST(report_history_discovery_and_selection) {
    namespace fs = std::filesystem;
    CHECK_EQ(vultra::launcher::ReportDisplayTimestamp("benchmark-20260101-000002.json"),
             std::string("2026-01-01 00:00:02"));
    CHECK_EQ(vultra::launcher::ReportDisplayTimestamp("benchmark-not-a-date.json"),
             std::string("benchmark-not-a-date.json"));
    CHECK_EQ(vultra::launcher::ReportDisplayTimestamp("gpus-20260101-000002.json"),
             std::string("gpus-20260101-000002.json"));

    vultra::launcher::WorkloadView workload;
    workload.recorded = true;
    workload.width = 1920;
    workload.height = 1080;
    workload.iterations = 5;
    workload.compute_passes = 1;
    workload.render_passes = 2;
    CHECK_EQ(vultra::launcher::DescribeWorkload(workload),
             std::string("1920x1080, 5 iter, 1 compute / 2 render"));
    workload.recorded = false;
    CHECK_EQ(vultra::launcher::DescribeWorkload(workload), std::string("legacy workload"));

    const auto directory =
        fs::temp_directory_path() /
        ("vultra-report-history-" + std::to_string(GetCurrentProcessId()) + "-" +
         vultra::paths::TimestampForFilename());
    std::error_code ec;
    fs::remove_all(directory, ec);
    fs::create_directories(directory, ec);
    CHECK(!ec);

    const auto old_report = directory / "benchmark-20260101-000000.json";
    const auto new_report = directory / "benchmark-20260101-000002.json";
    const auto not_a_report = directory / "benchmark-not-a-date.json";
    const auto host_bridge = directory / "bridge-host-20260101-000003.json";
    CHECK(vultra::platform::WriteTextFile(old_report, "{}"));
    CHECK(vultra::platform::WriteTextFile(new_report, "{}"));
    CHECK(vultra::platform::WriteTextFile(not_a_report, "{}"));
    CHECK(vultra::platform::WriteTextFile(host_bridge, "{}"));
    fs::last_write_time(old_report, fs::file_time_type::clock::now() - std::chrono::hours(3), ec);
    CHECK(!ec);
    fs::last_write_time(new_report, fs::file_time_type::clock::now() - std::chrono::hours(2), ec);
    CHECK(!ec);

    const auto all = vultra::launcher::DiscoverBenchmarkReports(directory);
    CHECK_EQ(all.size(), static_cast<size_t>(2));
    CHECK_EQ(all[0].file_name, std::string("benchmark-20260101-000002.json"));
    CHECK_EQ(all[0].timestamp, std::string("2026-01-01 00:00:02"));
    CHECK_EQ(all[1].file_name, std::string("benchmark-20260101-000000.json"));
    CHECK_EQ(all[1].timestamp, std::string("2026-01-01 00:00:00"));

    const auto limited = vultra::launcher::DiscoverBenchmarkReports(directory, 1);
    CHECK_EQ(limited.size(), static_cast<size_t>(1));
    CHECK_EQ(limited[0].file_name, std::string("benchmark-20260101-000002.json"));
    CHECK_EQ(vultra::launcher::DiscoverBenchmarkReports(directory, 0).size(), static_cast<size_t>(0));

    auto entries = all;
    vultra::launcher::MarkSelectedReport(&entries, new_report.string());
    CHECK(entries[0].selected);
    CHECK(!entries[1].selected);
    vultra::launcher::MarkSelectedReport(&entries, old_report.string());
    CHECK(!entries[0].selected);
    CHECK(entries[1].selected);
    vultra::launcher::MarkSelectedReport(&entries, "");
    CHECK(!entries[0].selected);
    CHECK(!entries[1].selected);

    fs::remove_all(directory, ec);
}

VULTRA_TEST(launcher_gpu_selection) {
    std::vector<vultra::launcher::GpuView> gpus(3);
    gpus[0].index = 0;
    gpus[0].usable = true;
    gpus[0].usable_known = true;
    gpus[0].discrete = true;
    gpus[1].index = 1;
    gpus[1].usable = true;
    gpus[1].usable_known = true;
    gpus[1].discrete = false;
    gpus[2].index = 2;
    gpus[2].usable = false;
    gpus[2].usable_known = true;

    vultra::launcher::ApplyGpuSelection({}, &gpus);
    CHECK(gpus[0].selected);
    CHECK(gpus[1].selected);
    CHECK(!gpus[2].selected);
    CHECK_EQ(vultra::launcher::SelectedGpuIndices(gpus).size(), static_cast<size_t>(2));

    vultra::launcher::ApplyGpuSelection({1}, &gpus);
    CHECK(!gpus[0].selected);
    CHECK(gpus[1].selected);
    CHECK(!gpus[2].selected);

    // The last selected usable GPU cannot be deselected.
    CHECK(!vultra::launcher::ToggleGpuSelection(1, &gpus));
    CHECK(gpus[1].selected);
    CHECK(vultra::launcher::ToggleGpuSelection(0, &gpus));
    CHECK(gpus[0].selected);
    CHECK(gpus[1].selected);
    CHECK(!vultra::launcher::ToggleGpuSelection(2, &gpus));

    CHECK(vultra::launcher::SelectDiscreteGpus(&gpus));
    CHECK(gpus[0].selected);
    CHECK(!gpus[1].selected);
    CHECK_EQ(vultra::launcher::SelectAllGpus(&gpus), static_cast<size_t>(2));
    CHECK(gpus[1].selected);

    // A stale saved list selects nothing rather than routing work to excluded
    // devices; "Use all" is the explicit recovery.
    vultra::launcher::ApplyGpuSelection({99}, &gpus);
    CHECK(!gpus[0].selected);
    CHECK(!gpus[1].selected);
    CHECK_EQ(vultra::launcher::SelectAllGpus(&gpus), static_cast<size_t>(2));

    std::vector<vultra::launcher::GpuView> integrated_only(1);
    integrated_only[0].index = 0;
    integrated_only[0].usable = true;
    integrated_only[0].usable_known = true;
    integrated_only[0].discrete = false;
    CHECK(!vultra::launcher::SelectDiscreteGpus(&integrated_only));

    // The child-process argument builder follows the same selection.
    const auto all_selected =
        vultra::launcher::BuildBenchmarkGpuSelection(gpus, {}, true);
    CHECK(all_selected.valid);
    CHECK(!all_selected.single_only);
    CHECK_EQ(all_selected.gpus.size(), static_cast<size_t>(2));

    gpus[1].selected = false;
    const auto one_selected =
        vultra::launcher::BuildBenchmarkGpuSelection(gpus, {}, true);
    CHECK(one_selected.valid);
    CHECK(one_selected.single_only);
    CHECK_EQ(one_selected.gpus.size(), static_cast<size_t>(1));
    CHECK_EQ(one_selected.gpus[0], 0u);

    // Three usable devices with one excluded: an explicit --gpus 0,1 filter
    // must be passed so the integrated GPU never receives work.
    std::vector<vultra::launcher::GpuView> three(3);
    for (uint32_t i = 0; i < 3; ++i) {
        three[i].index = i;
        three[i].usable = true;
        three[i].usable_known = true;
    }
    vultra::launcher::ApplyGpuSelection({0, 1}, &three);
    const auto exclude_one =
        vultra::launcher::BuildBenchmarkGpuSelection(three, {}, true);
    CHECK(exclude_one.valid);
    CHECK(!exclude_one.single_only);
    CHECK_EQ(exclude_one.gpus.size(), static_cast<size_t>(2));
    CHECK_EQ(exclude_one.gpus[0], 0u);
    CHECK_EQ(exclude_one.gpus[1], 1u);
    const auto multi_disabled =
        vultra::launcher::BuildBenchmarkGpuSelection(three, {}, false);
    CHECK(multi_disabled.valid);
    CHECK(multi_disabled.single_only);
    CHECK_EQ(multi_disabled.gpus.size(), static_cast<size_t>(2));

    // Persistence only writes live, non-empty selections and keeps the
    // "empty means all usable" convention.
    std::vector<int> persisted;
    CHECK(vultra::launcher::PersistGpuSelection(three, &persisted));
    CHECK_EQ(persisted.size(), static_cast<size_t>(2));
    CHECK_EQ(persisted[0], 0);
    CHECK_EQ(persisted[1], 1);
    CHECK_EQ(vultra::launcher::SelectAllGpus(&three), static_cast<size_t>(3));
    CHECK(vultra::launcher::PersistGpuSelection(three, &persisted));
    CHECK(persisted.empty());
    three[2].selected = false;
    CHECK(vultra::launcher::PersistGpuSelection(three, &persisted));
    CHECK_EQ(persisted.size(), static_cast<size_t>(2));

    gpus[0].selected = false;
    CHECK(!vultra::launcher::BuildBenchmarkGpuSelection(gpus, {}, true).valid);

    const auto configured = vultra::launcher::BuildBenchmarkGpuSelection(
        {}, {1, 2, 2, -1}, true);
    CHECK(configured.valid);
    CHECK_EQ(configured.gpus.size(), static_cast<size_t>(2));
    CHECK_EQ(configured.gpus[0], 1u);
    CHECK_EQ(configured.gpus[1], 2u);

    const auto automatic = vultra::launcher::BuildBenchmarkGpuSelection({}, {}, true);
    CHECK(automatic.valid);
    CHECK(automatic.gpus.empty());

    // Legacy report fallback GPUs have no live usability state; they must not
    // block a run or swallow a persisted selection.
    std::vector<vultra::launcher::GpuView> legacy(1);
    legacy[0].index = 0;
    legacy[0].usable = true;
    legacy[0].usable_known = false;
    CHECK(vultra::launcher::UsableGpuIndices(legacy).empty());
    const auto legacy_configured =
        vultra::launcher::BuildBenchmarkGpuSelection(legacy, {1, 2}, true);
    CHECK(legacy_configured.valid);
    CHECK_EQ(legacy_configured.gpus.size(), static_cast<size_t>(2));
    CHECK(vultra::launcher::BuildBenchmarkGpuSelection(legacy, {}, true).gpus.empty());
    CHECK_EQ(vultra::launcher::BuildBridgeGpuSelection(legacy, {0, 1}).gpus.size(),
             static_cast<size_t>(2));
    const auto persisted_before_legacy = persisted;
    CHECK(!vultra::launcher::PersistGpuSelection(legacy, &persisted));
    CHECK_EQ(persisted.size(), persisted_before_legacy.size());
    for (size_t i = 0; i < persisted.size(); ++i) {
        CHECK_EQ(persisted[i], persisted_before_legacy[i]);
    }

    std::vector<vultra::launcher::GpuView> all_unusable(1);
    all_unusable[0].index = 0;
    all_unusable[0].usable_known = true;
    all_unusable[0].usable = false;
    std::vector<int> keep_selection{0};
    CHECK(!vultra::launcher::PersistGpuSelection(all_unusable, &keep_selection));
    CHECK_EQ(keep_selection.size(), static_cast<size_t>(1));
    CHECK_EQ(keep_selection[0], 0);

    gpus[0].selected = true;
    gpus[1].selected = true;
    const auto bridge = vultra::launcher::BuildBridgeGpuSelection(gpus, {});
    CHECK(bridge.valid);
    CHECK_EQ(bridge.gpus.size(), static_cast<size_t>(2));

    // Live zero/one selection must fail instead of letting the CLI auto-select
    // devices the user excluded, even when a configured list exists.
    gpus[0].selected = false;
    gpus[1].selected = false;
    CHECK(!vultra::launcher::BuildBridgeGpuSelection(gpus, {0, 1}).valid);
    gpus[0].selected = true;
    CHECK(!vultra::launcher::BuildBridgeGpuSelection(gpus, {0, 1}).valid);

    const auto bridge_configured = vultra::launcher::BuildBridgeGpuSelection({}, {0, 1, 2});
    CHECK(bridge_configured.valid);
    CHECK_EQ(bridge_configured.gpus.size(), static_cast<size_t>(2));
    CHECK(!vultra::launcher::BuildBridgeGpuSelection({}, {0}).valid);
}

VULTRA_TEST(overlay_frame_stats_and_metrics) {
    vultra::launcher::BenchSideView side;
    for (int i = 1; i <= 200; ++i) {
        vultra::launcher::FrameSampleView sample;
        sample.wall_ms = static_cast<double>(i);
        sample.gpu_busy_ms = i * 0.5;
        sample.transfer_ms = i * 0.1;
        sample.per_gpu_ms = {i * 0.5, i * 0.25};
        side.samples.push_back(std::move(sample));
    }
    const auto stats = vultra::launcher::ComputeFrameStats(side);
    CHECK_EQ(stats.sample_count, static_cast<size_t>(200));
    CHECK_NEAR(stats.average_ms, 100.5, 1e-9);
    CHECK_NEAR(stats.fps, 1000.0 / 100.5, 1e-9);
    CHECK_NEAR(stats.low_1pct_ms, 199.5, 1e-9);
    CHECK_NEAR(stats.low_0_1pct_ms, 200.0, 1e-9);
    CHECK_EQ(stats.samples.size(), static_cast<size_t>(200));

    vultra::launcher::BenchSideView empty_side;
    const auto empty = vultra::launcher::ComputeFrameStats(empty_side);
    CHECK_EQ(empty.sample_count, static_cast<size_t>(0));
    CHECK_NEAR(empty.fps, 0.0, 1e-12);
    vultra::launcher::FrameSampleView invalid;
    invalid.wall_ms = 0.0;
    empty_side.samples.push_back(invalid);
    CHECK_EQ(vultra::launcher::ComputeFrameStats(empty_side).sample_count, static_cast<size_t>(0));

    CHECK_NEAR(vultra::launcher::CpuPercentFromDeltas(25, 100), 25.0, 1e-9);
    CHECK_NEAR(vultra::launcher::CpuPercentFromDeltas(0, 0), 0.0, 1e-12);
    CHECK_NEAR(vultra::launcher::CpuPercentFromDeltas(200, 100), 100.0, 1e-9);

    vultra::launcher::BenchmarkSummaryView report;
    report.available = true;
    report.all_valid = true;
    report.timestamp = "2026-01-01T00:00:00Z";
    vultra::launcher::GpuView gpu0;
    gpu0.index = 0;
    gpu0.name = "GPU Zero";
    gpu0.memory_bytes = 8ull * 1024 * 1024 * 1024;
    gpu0.participated = true;
    vultra::launcher::GpuView gpu1;
    gpu1.index = 1;
    gpu1.name = "GPU One";
    gpu1.memory_bytes = 4ull * 1024 * 1024 * 1024;
    gpu1.participated = true;
    report.gpus = {gpu0, gpu1};

    vultra::launcher::BenchView result;
    result.kind = "render";
    result.status = "validated";
    result.success = true;
    result.distributed = true;
    result.distributed_validated = true;
    result.speedup = 0.8;
    result.mismatched_pixels = 0;
    result.weights = {0.6, 0.4};
    result.multi.executed = true;
    result.multi.samples = side.samples;
    result.single.executed = true;
    result.single.samples = side.samples;
    report.results = {result};

    vultra::launcher::SystemMetrics system;
    system.cpu_valid = true;
    system.cpu_percent = 12.5;
    system.memory_valid = true;
    system.system_total_bytes = 16ull * 1024 * 1024 * 1024;
    system.system_available_bytes = 4ull * 1024 * 1024 * 1024;

    const auto distributed =
        vultra::launcher::BuildOverlayMetrics(report, system, true);
    CHECK(distributed.report_available);
    CHECK(distributed.validated);
    CHECK(distributed.distributed);
    CHECK_EQ(distributed.mode, std::string("distributed"));
    CHECK_EQ(distributed.result_kind, std::string("render"));
    CHECK_EQ(distributed.gpus.size(), static_cast<size_t>(2));
    CHECK_NEAR(distributed.gpus[0].busy_percent, 50.0, 1e-9);
    CHECK_NEAR(distributed.gpus[1].busy_percent, 25.0, 1e-9);
    CHECK(distributed.gpus[0].busy_available);
    CHECK(distributed.gpus[1].busy_available);
    CHECK_EQ(distributed.gpus[0].memory_bytes, gpu0.memory_bytes);
    CHECK_NEAR(distributed.gpus[0].weight, 0.6, 1e-9);
    CHECK_NEAR(distributed.gpus[1].weight, 0.4, 1e-9);
    CHECK_NEAR(distributed.system.cpu_percent, 12.5, 1e-9);
    CHECK_EQ(vultra::launcher::FormatOverlayBytes(8ull * 1024 * 1024 * 1024),
             std::string("8.0 GiB"));

    const auto single = vultra::launcher::BuildOverlayMetrics(report, system, false);
    CHECK(!single.distributed);
    CHECK_EQ(single.mode, std::string("single GPU"));
    CHECK_NEAR(single.gpus[0].weight, 1.0, 1e-9);
    CHECK_NEAR(single.gpus[1].weight, 0.0, 1e-12);

    auto multi_only = report;
    multi_only.results[0].single.executed = false;
    const auto multi_fallback =
        vultra::launcher::BuildOverlayMetrics(multi_only, system, false);
    CHECK(multi_fallback.distributed);
    CHECK_EQ(multi_fallback.mode, std::string("distributed"));
    CHECK_NEAR(multi_fallback.gpus[0].weight, 0.6, 1e-9);

    vultra::launcher::BenchmarkSummaryView unavailable;
    const auto none = vultra::launcher::BuildOverlayMetrics(unavailable, system, true);
    CHECK(!none.report_available);
    CHECK(none.gpus.empty());
}

VULTRA_TEST(addon_manifest_permissions_and_validation) {
    using vultra::addon::LoadManifest;
    using vultra::addon::LoadOptions;
    using vultra::addon::Permission;

    const std::string manifest = R"({
        "schema_version": 1,
        "sdk_api_version": 1,
        "id": "com.example.telemetry",
        "name": "Example Telemetry",
        "version": "1.2.3",
        "kind": "performance-monitor",
        "min_host_version": "0.1.0",
        "max_host_version": "2.0.0",
        "entry_point": "bin/addon.dll",
        "permissions": ["telemetry.read"],
        "capabilities": ["overlay.widgets"],
        "description": "Reads benchmark telemetry.",
        "compatibility": "Windows 11 x64"
    })";

    LoadOptions none;
    none.host_version = "1.0.0";
    const auto denied = LoadManifest(manifest, none);
    CHECK(!denied.ok);
    CHECK(denied.error.find("permission not granted: telemetry.read") != std::string::npos);

    LoadOptions granted;
    granted.host_version = "1.0.0";
    granted.granted_permissions = {Permission::TelemetryRead};
    const auto loaded = LoadManifest(manifest, granted);
    CHECK(loaded.ok);
    CHECK_EQ(loaded.manifest.id, std::string("com.example.telemetry"));
    CHECK_EQ(loaded.manifest.name, std::string("Example Telemetry"));
    CHECK_EQ(loaded.manifest.version, std::string("1.2.3"));
    CHECK_EQ(loaded.manifest.sdk_api_version, 1u);
    CHECK(loaded.manifest.kind == vultra::addon::AddonKind::PerformanceMonitor);
    CHECK_EQ(loaded.manifest.entry_point, std::string("bin/addon.dll"));
    CHECK_EQ(loaded.manifest.permissions.size(), static_cast<size_t>(1));
    CHECK_EQ(loaded.manifest.capabilities.size(), static_cast<size_t>(1));
    CHECK_EQ(loaded.warnings.size(), static_cast<size_t>(1));
    CHECK(loaded.warnings[0].find("isolated addon host") != std::string::npos);

    const std::string unknown_permission =
        R"({"schema_version":1,"sdk_api_version":1,"id":"com.example.unknown","name":"Unknown","version":"1.0.0","kind":"scheduler","permissions":["root.admin"]})";
    const auto unknown = LoadManifest(unknown_permission, granted);
    CHECK(!unknown.ok);
    CHECK(unknown.error.find("unknown permission: root.admin") != std::string::npos);

    const std::string risky =
        R"({"schema_version":1,"sdk_api_version":1,"id":"com.example.spawn","name":"Spawn","version":"1.0.0","kind":"launcher-integration","permissions":["process.spawn"]})";
    LoadOptions risky_options;
    risky_options.host_version = "1.0.0";
    risky_options.granted_permissions = {Permission::ProcessSpawn};
    const auto risky_result = LoadManifest(risky, risky_options);
    CHECK(risky_result.ok);
    bool risky_warning = false;
    for (const auto& warning : risky_result.warnings) {
        if (warning.find("risky permission granted: process.spawn") != std::string::npos) {
            risky_warning = true;
        }
    }
    CHECK(risky_warning);

    const std::string duplicate =
        R"({"schema_version":1,"sdk_api_version":1,"id":"com.example.duplicate","name":"Duplicate","version":"1.0.0","kind":"upscaler","permissions":["telemetry.read","telemetry.read"]})";
    const auto duplicate_result = LoadManifest(duplicate, granted);
    CHECK(duplicate_result.ok);
    CHECK_EQ(duplicate_result.manifest.permissions.size(), static_cast<size_t>(1));
    CHECK_EQ(duplicate_result.warnings.size(), static_cast<size_t>(1));

    const std::string no_permissions =
        R"({"schema_version":1,"sdk_api_version":1,"id":"com.example.empty","name":"Empty","version":"1.0.0","kind":"post-process"})";
    const auto empty = LoadManifest(no_permissions, none);
    CHECK(empty.ok);
    CHECK(empty.manifest.permissions.empty());
}

VULTRA_TEST(addon_manifest_version_and_path_rejections) {
    using vultra::addon::CompareVersions;
    using vultra::addon::LoadManifest;
    using vultra::addon::LoadOptions;

    LoadOptions options;
    options.host_version = "1.0.0";

    const std::string base =
        R"({"schema_version":1,"sdk_api_version":1,"id":"com.example.version","name":"Version","version":"1.0.0","kind":"shader-pass"})";
    const auto valid = LoadManifest(base, options);
    CHECK(valid.ok);

    auto replace = [](std::string text, const std::string& from, const std::string& to) {
        const size_t position = text.find(from);
        if (position == std::string::npos) return text;
        return text.replace(position, from.size(), to);
    };

    const auto schema = LoadManifest(replace(base, R"("schema_version":1)", R"("schema_version":2)"),
                                     options);
    CHECK(!schema.ok);
    CHECK(schema.error.find("unsupported manifest schema_version 2") != std::string::npos);

    const auto api = LoadManifest(replace(base, R"("sdk_api_version":1)", R"("sdk_api_version":2)"),
                                  options);
    CHECK(!api.ok);
    CHECK(api.error.find("unsupported sdk_api_version 2") != std::string::npos);

    const auto older = LoadManifest(
        replace(base, R"("kind":"shader-pass")", R"("kind":"shader-pass","min_host_version":"9.0.0")"),
        options);
    CHECK(!older.ok);
    CHECK(older.error.find("older than min_host_version 9.0.0") != std::string::npos);

    const auto newer = LoadManifest(
        replace(base, R"("kind":"shader-pass")", R"("kind":"shader-pass","max_host_version":"0.9.9")"),
        options);
    CHECK(!newer.ok);
    CHECK(newer.error.find("newer than max_host_version 0.9.9") != std::string::npos);

    const auto inverted = LoadManifest(
        replace(base, R"("kind":"shader-pass")",
                R"("kind":"shader-pass","min_host_version":"2.0.0","max_host_version":"1.0.0")"),
        options);
    CHECK(!inverted.ok);
    CHECK(inverted.error.find("min_host_version is newer than max_host_version") !=
          std::string::npos);

    const auto bad_version =
        LoadManifest(replace(base, R"("version":"1.0.0")", R"("version":"1.0.0-beta")"),
                     options);
    CHECK(!bad_version.ok);
    CHECK(bad_version.error.find("dotted numeric") != std::string::npos);

    const auto range = LoadManifest(
        replace(base, R"("kind":"shader-pass")",
                R"("kind":"shader-pass","min_host_version":"1.0.0","max_host_version":"2.0.0")"),
        options);
    CHECK(range.ok);
    CHECK_EQ(*CompareVersions("1.2", "1.2.0"), 0);
    CHECK_EQ(*CompareVersions("1.2.1", "1.2"), 1);
    CHECK(!CompareVersions("1.2.0-beta", "1.2.0").has_value());

    const std::string kind = base;
    const auto unknown_kind = LoadManifest(
        replace(kind, R"("kind":"shader-pass")", R"("kind":"rootkit")"), options);
    CHECK(!unknown_kind.ok);
    CHECK(unknown_kind.error.find("unknown addon kind") != std::string::npos);

    const auto absolute_entry = LoadManifest(
        replace(base, R"("kind":"shader-pass")",
                R"("kind":"shader-pass","entry_point":"C:\\addon.dll")"),
        options);
    CHECK(!absolute_entry.ok);
    CHECK(absolute_entry.error.find("relative path") != std::string::npos);

    const auto traversal_entry = LoadManifest(
        replace(base, R"("kind":"shader-pass")",
                R"("kind":"shader-pass","entry_point":"..\\evil.dll")"),
        options);
    CHECK(!traversal_entry.ok);
    CHECK(traversal_entry.error.find("relative path") != std::string::npos);

    const auto slash_entry = LoadManifest(
        replace(base, R"("kind":"shader-pass")",
                R"("kind":"shader-pass","entry_point":"/abs/addon.dll")"),
        options);
    CHECK(!slash_entry.ok);

    const auto bad_id = LoadManifest(
        replace(base, R"("id":"com.example.version")", R"("id":"../escape")"), options);
    CHECK(!bad_id.ok);
    CHECK(bad_id.error.find("id is missing or invalid") != std::string::npos);

    const auto malformed = LoadManifest("{not json", options);
    CHECK(!malformed.ok);
    CHECK(malformed.error.find("invalid manifest JSON") != std::string::npos);

    const auto empty = LoadManifest("", options);
    CHECK(!empty.ok);
    CHECK(empty.error.find("empty") != std::string::npos);
}

VULTRA_TEST(addon_manifest_directory_scan) {
    namespace fs = std::filesystem;
    using vultra::addon::LoadOptions;
    using vultra::addon::ScanAddonDirectory;

    const auto directory =
        fs::temp_directory_path() /
        ("vultra-addon-scan-" + std::to_string(GetCurrentProcessId()) + "-" +
         vultra::paths::TimestampForFilename());
    std::error_code ec;
    fs::remove_all(directory, ec);
    fs::create_directories(directory, ec);
    CHECK(!ec);

    const auto valid_dir = directory / "first";
    const auto invalid_dir = directory / "second";
    const auto duplicate_dir = directory / "third";
    const auto no_manifest_dir = directory / "fourth";
    fs::create_directories(valid_dir, ec);
    fs::create_directories(invalid_dir, ec);
    fs::create_directories(duplicate_dir, ec);
    fs::create_directories(no_manifest_dir, ec);
    CHECK(!ec);

    const std::string valid = R"({
        "schema_version": 1,
        "sdk_api_version": 1,
        "id": "com.example.valid",
        "name": "Valid",
        "version": "1.0.0",
        "kind": "launcher-integration"
    })";
    CHECK(vultra::platform::WriteTextFile(valid_dir / "addon.json", valid));
    CHECK(vultra::platform::WriteTextFile(invalid_dir / "addon.json", "{bad"));
    CHECK(vultra::platform::WriteTextFile(duplicate_dir / "addon.json", valid));
    CHECK(vultra::platform::WriteTextFile(no_manifest_dir / "readme.txt", "not an addon"));
    CHECK(vultra::platform::WriteTextFile(directory / "addon.json", valid));

    LoadOptions options;
    options.host_version = "1.0.0";
    const auto entries = ScanAddonDirectory(directory, options);
    CHECK_EQ(entries.size(), static_cast<size_t>(3));
    CHECK(entries[0].ok);
    CHECK_EQ(entries[0].manifest.id, std::string("com.example.valid"));
    CHECK(!entries[1].ok);
    CHECK(entries[1].error.find("invalid manifest JSON") != std::string::npos);
    CHECK(!entries[2].ok);
    CHECK(entries[2].error.find("duplicate addon id") != std::string::npos);

    const auto missing = ScanAddonDirectory(directory / "does-not-exist", options);
    CHECK(missing.empty());

    fs::remove_all(directory, ec);
}

VULTRA_TEST(addon_reference_manifest_is_valid) {
    namespace fs = std::filesystem;
    using vultra::addon::LoadManifestFile;
    using vultra::addon::LoadOptions;
    using vultra::addon::Permission;

    const fs::path root = fs::path(__FILE__).parent_path().parent_path();
    const fs::path manifest =
        root / "examples" / "addons" / "example-telemetry" / "addon.json";
    CHECK(fs::exists(manifest));

    LoadOptions options;
    options.host_version = "1.0.0";
    options.granted_permissions = {Permission::TelemetryRead};
    const auto loaded = LoadManifestFile(manifest, options);
    CHECK(loaded.ok);
    CHECK_EQ(loaded.manifest.id, std::string("com.example.telemetry"));
    CHECK(loaded.manifest.kind == vultra::addon::AddonKind::PerformanceMonitor);
    CHECK_EQ(loaded.manifest.permissions.size(), static_cast<size_t>(1));
    CHECK(loaded.manifest.permissions[0] == Permission::TelemetryRead);

    const auto denied = LoadManifestFile(manifest, LoadOptions{});
    CHECK(!denied.ok);
    CHECK(denied.error.find("permission not granted") != std::string::npos);
}

VULTRA_TEST(addon_metadata_inspection_and_permission_grants) {
    using vultra::addon::LoadManifest;
    using vultra::addon::LoadOptions;
    using vultra::addon::Permission;
    using vultra::addon::ScanEntry;
    using vultra::launcher::AddonGrantMap;
    using vultra::launcher::AddonPermissionAction;
    using vultra::launcher::BuildAddonViews;
    using vultra::launcher::IsAddonPermissionGranted;
    using vultra::launcher::ParseAddonPermissionAction;
    using vultra::launcher::SetAddonPermission;

    const std::string manifest = R"({
        "schema_version": 1,
        "sdk_api_version": 1,
        "id": "com.example.metadata",
        "name": "Metadata Addon",
        "version": "1.0.0",
        "kind": "performance-monitor",
        "entry_point": "vultra_test_addon.dll",
        "permissions": ["telemetry.read", "process.spawn"],
        "capabilities": ["overlay.widgets"]
    })";
    LoadOptions inspect;
    inspect.host_version = "1.0.0";
    inspect.enforce_permissions = false;
    const auto loaded = LoadManifest(manifest, inspect);
    CHECK(loaded.ok);
    CHECK_EQ(loaded.manifest.permissions.size(), static_cast<size_t>(2));
    bool enforcement_warning = false;
    bool risky_warning = false;
    for (const auto& warning : loaded.warnings) {
        if (warning.find("permission enforcement disabled") != std::string::npos) {
            enforcement_warning = true;
        }
        if (warning.find("requests risky permission: process.spawn") != std::string::npos) {
            risky_warning = true;
        }
    }
    CHECK(enforcement_warning);
    CHECK(risky_warning);

    ScanEntry entry;
    entry.ok = true;
    entry.manifest = loaded.manifest;
    entry.directory = "addons/metadata";
    entry.warnings = loaded.warnings;

    AddonGrantMap grants;
    auto views = BuildAddonViews({entry}, grants);
    CHECK_EQ(views.size(), static_cast<size_t>(1));
    CHECK(views[0].valid);
    CHECK_EQ(views[0].name, std::string("Metadata Addon"));
    CHECK_EQ(views[0].permissions.size(), static_cast<size_t>(2));
    CHECK_EQ(views[0].permissions[0].id, std::string("telemetry.read"));
    CHECK(!views[0].permissions[0].granted);
    CHECK(views[0].permissions[1].risky);
    CHECK(!views[0].all_permissions_granted);
    CHECK(!views[0].runnable);

    CHECK(SetAddonPermission(&grants, "com.example.metadata", "telemetry.read", true));
    CHECK(IsAddonPermissionGranted(grants, "com.example.metadata", "telemetry.read"));
    views = BuildAddonViews({entry}, grants);
    CHECK(views[0].permissions[0].granted);
    CHECK(!views[0].permissions[1].granted);
    CHECK(!views[0].all_permissions_granted);
    CHECK(!views[0].runnable);

    auto all_grants = grants;
    CHECK(SetAddonPermission(&all_grants, "com.example.metadata", "process.spawn", true));
    const auto all_views = BuildAddonViews({entry}, all_grants);
    CHECK(all_views[0].all_permissions_granted);
    CHECK(all_views[0].runnable);

    CHECK(SetAddonPermission(&grants, "com.example.metadata", "telemetry.read", false));
    CHECK(!IsAddonPermissionGranted(grants, "com.example.metadata", "telemetry.read"));
    CHECK(grants.empty());
    CHECK(!SetAddonPermission(&grants, "com.example.metadata", "telemetry.read", false));

    const std::string action = AddonPermissionAction("com.example.metadata", "process.spawn");
    std::string parsed_addon;
    std::string parsed_permission;
    CHECK(ParseAddonPermissionAction(action, &parsed_addon, &parsed_permission));
    CHECK_EQ(parsed_addon, std::string("com.example.metadata"));
    CHECK_EQ(parsed_permission, std::string("process.spawn"));
    CHECK(!ParseAddonPermissionAction("missing-separator", &parsed_addon, &parsed_permission));

    ScanEntry invalid;
    invalid.ok = false;
    invalid.error = "invalid manifest JSON";
    invalid.directory = "addons/broken";
    const auto invalid_views = BuildAddonViews({invalid}, grants);
    CHECK_EQ(invalid_views.size(), static_cast<size_t>(1));
    CHECK(!invalid_views[0].valid);
    CHECK_EQ(invalid_views[0].error, std::string("invalid manifest JSON"));
}

VULTRA_TEST(report_helpers) {
    CHECK(!vultra::bench::HostName().empty());
    CHECK(!vultra::bench::HostOs().empty());
    CHECK(vultra::bench::UtcTimestamp().find('T') != std::string::npos);
    const auto gpu = vultra::bench::MakeGpuRunInfo(vultra::gpu::GpuInfo{}, false, true);
    CHECK(gpu.name.empty());
    CHECK(!gpu.usable);
    CHECK(gpu.selected);
    CHECK(!gpu.participated);
    CHECK(!vultra::bench::DistributedCoverageComplete(2, 1));
    CHECK(!vultra::bench::DistributedCoverageComplete(1, 1));
    CHECK(!vultra::bench::DistributedCoverageComplete(3, 2));
    CHECK(vultra::bench::DistributedCoverageComplete(2, 2));
    const std::vector<double> tiny_weights{0.5, 0.5};
    const auto tiny = vultra::sched::PlanWeightedRows(tiny_weights, 1, 16);
    CHECK(tiny.valid);
    CHECK_EQ(tiny.tiles.size(), static_cast<size_t>(1));
    CHECK(!vultra::bench::DistributedCoverageComplete(2, tiny.tiles.size()));
}

VULTRA_TEST(gpu_checksum_cpu_reference) {
    uint8_t pixels[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    const auto first = vultra::translate::ComputeGpuChecksum(pixels, sizeof(pixels));
    const auto second = vultra::translate::ComputeGpuChecksum(pixels, sizeof(pixels));
    CHECK(first == second);
    CHECK_EQ(first.values[0], 0x5c57aa82u);
    CHECK_EQ(first.values[1], 0x86a95d5bu);
    CHECK_EQ(first.values[2], 0xac67b046u);
    CHECK_EQ(first.values[3], 0xeb6910d3u);
    uint8_t changed[16] = {};
    std::memcpy(changed, pixels, sizeof(changed));
    changed[5] ^= 0x01;
    const auto modified = vultra::translate::ComputeGpuChecksum(changed, sizeof(changed));
    CHECK(first != modified);
    CHECK(vultra::translate::ComputeGpuChecksum(nullptr, 0) ==
          vultra::translate::GpuChecksum{});
    CHECK(vultra::translate::ComputeGpuChecksum(pixels, 3) ==
          vultra::translate::GpuChecksum{});
}

VULTRA_TEST(gpu_checksum_solid_color_matches_buffer) {
    const uint8_t rgba[4] = {255, 0, 255, 255};
    uint8_t pixels[4 * 37];
    for (size_t i = 0; i < 37; ++i) std::memcpy(pixels + i * 4, rgba, 4);
    uint32_t word = 0;
    std::memcpy(&word, rgba, sizeof(word));
    const auto buffer =
        vultra::translate::ComputeGpuChecksum(pixels, sizeof(pixels));
    const auto solid = vultra::translate::ComputeSolidColorGpuChecksum(word, 37);
    CHECK(buffer == solid);
    CHECK(solid != vultra::translate::GpuChecksum{});
    const auto other = vultra::translate::ComputeSolidColorGpuChecksum(
        word ^ 0x00FF0000u, 37);
    CHECK(other != solid);
}

VULTRA_TEST(live_shared_harness_report) {
    vultra::bench::LiveSharedHarnessResult result;
    result.success = true;
    result.outcome = "validated";
    result.gpu_name = "Test GPU";
    result.vulkan_gpu = "Test Vulkan GPU";
    result.luid = "00000000000104DC";
    result.capture_dir = "C:/capture";
    result.width = 1920;
    result.height = 1080;
    result.dxgi_format = 28;
    result.helper_abi = 3;
    result.helper_checksum.values[0] = 0x253801ebu;
    result.helper_checksum.values[1] = 0x904e0115u;
    result.helper_checksum.values[2] = 0x3e44ac63u;
    result.helper_checksum.values[3] = 0x96e10102u;
    result.cpu_checksum = result.helper_checksum;
    result.checksum_match = true;
    result.reference_match = true;
    result.keyed_mutex = true;
    result.keyed_mutex_release_ok = true;
    result.validation_requested = true;
    result.validation_enabled = true;
    result.validation_clean = true;
    result.validation_error_count = 0;
    result.external_verified = true;
    result.translator = "external-backend";
    result.denorm_fallback = true;
    result.flag_test = true;
    result.flag_match = true;
    result.flag_mismatch_detected = true;
    result.flag_match_value = 1;
    result.flag_mismatch_value = 0;
    result.helper_duration_ms = 323.5;
    result.negative_cases.push_back({"bad-format", true, ""});
    const auto json = vultra::bench::LiveSharedHarnessToJson(
        result, "build", "timestamp");
    const std::string text = vultra::json::Serialize(json, true);
    CHECK(text.find("vultra_live_shared_harness") != std::string::npos);
    CHECK(text.find("\"helper_checksum\": \"253801eb904e01153e44ac6396e10102\"") !=
          std::string::npos);
    CHECK(text.find("\"checksum_match\": true") != std::string::npos);
    CHECK(text.find("\"reference_match\": true") != std::string::npos);
    CHECK(text.find("\"vulkan_gpu\": \"Test Vulkan GPU\"") != std::string::npos);
    CHECK(text.find("\"validation_enabled\": true") != std::string::npos);
    CHECK(text.find("\"validation_clean\": true") != std::string::npos);
    CHECK(text.find("\"validation_error_count\": 0") != std::string::npos);
    CHECK(text.find("\"external_verified\": true") != std::string::npos);
    CHECK(text.find("\"translator\": \"external-backend\"") != std::string::npos);
    CHECK(text.find("\"denorm_flush_fallback\": true") != std::string::npos);
    CHECK(text.find("\"flag_test\": true") != std::string::npos);
    CHECK(text.find("\"flag_match\": true") != std::string::npos);
    CHECK(text.find("\"flag_mismatch_detected\": true") != std::string::npos);
    CHECK(text.find("\"flag_match_value\": 1") != std::string::npos);
    CHECK(text.find("\"flag_mismatch_value\": 0") != std::string::npos);
    CHECK(text.find("\"helper_duration_ms\": 323.5") != std::string::npos);
    CHECK(text.find("\"keyed_mutex_release_ok\": true") != std::string::npos);
    CHECK(text.find("\"mismatched_bytes\": 0") != std::string::npos);
    CHECK(text.find("\"bad-format\"") != std::string::npos);
}

VULTRA_TEST(shared_capture_format_guard) {
    std::string error;
    CHECK(vultra::translate::SharedCaptureFormatMatches(28, 28, &error));
    CHECK(error.empty());
    CHECK(vultra::translate::SharedCaptureFormatMatches(29, 29, &error));
    CHECK(error.empty());
    CHECK(!vultra::translate::SharedCaptureFormatMatches(29, 28, &error));
    CHECK(error.find("does not match") != std::string::npos);
    error.clear();
    CHECK(!vultra::translate::SharedCaptureFormatMatches(28, 29, &error));
    CHECK(error.find("does not match") != std::string::npos);
    error.clear();
    CHECK(!vultra::translate::SharedCaptureFormatMatches(28, 99, &error));
    CHECK(error.find("UNORM/SRGB") != std::string::npos);
}

VULTRA_TEST(live_shared_external_requires_shader_dir) {
    const auto result = vultra::bench::RunLiveSharedHarness(
        "C:/nonexistent", 0, true, "", true);
    CHECK(!result.success);
    CHECK_EQ(result.outcome, std::string("setup-failed"));
    CHECK(result.error.find("shader") != std::string::npos);
}

VULTRA_TEST(live_external_evidence_requires_exported_backend) {
    CHECK(vultra::bench::ExternalLiveEvidenceMatches(false, false, nullptr));
    CHECK(!vultra::bench::ExternalLiveEvidenceMatches(true, false, nullptr));
    CHECK(!vultra::bench::ExternalLiveEvidenceMatches(true, true, nullptr));
    CHECK(!vultra::bench::ExternalLiveEvidenceMatches(true, true, ""));
    CHECK(!vultra::bench::ExternalLiveEvidenceMatches(true, true, "hand-written"));
    CHECK(vultra::bench::ExternalLiveEvidenceMatches(true, true,
                                                    "external-backend"));
    CHECK(vultra::translate::detail::ExternalLiveAbiSupported(3, true, true, true));
    CHECK(vultra::translate::detail::ExternalLiveAbiSupported(4, true, true, true));
    CHECK(!vultra::translate::detail::ExternalLiveAbiSupported(2, true, true, true));
    CHECK(!vultra::translate::detail::ExternalLiveAbiSupported(3, false, true, true));
    CHECK(!vultra::translate::detail::ExternalLiveAbiSupported(3, true, false, true));
    CHECK(!vultra::translate::detail::ExternalLiveAbiSupported(3, true, true, false));
}

VULTRA_TEST(live_shared_external_setup_failure_is_not_verified) {
    const auto result = vultra::bench::RunLiveSharedHarness(
        "C:/nonexistent", 0, false, "C:/nonexistent-shaders", true);
    CHECK(!result.success);
    CHECK(!result.external_verified);
    CHECK_EQ(result.translator, std::string("unknown"));
}

VULTRA_TEST(device_extensions_keyed_mutex_opt_in) {
    vultra::gpu::GpuInfo info;
    info.supports_external_memory_win32 = true;
    info.device_extensions = {
        VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME,
        VK_KHR_WIN32_KEYED_MUTEX_EXTENSION_NAME,
    };
    const auto without = vultra::vk::Instance::DeviceExtensionsFor(
        info, true, false, false, false);
    const auto with = vultra::vk::Instance::DeviceExtensionsFor(
        info, true, false, false, true);
    const auto contains = [](const std::vector<const char*>& list,
                             const char* name) {
        return std::find_if(list.begin(), list.end(), [&](const char* item) {
                   return std::string(item) == name;
               }) != list.end();
    };
    CHECK(!contains(without, VK_KHR_WIN32_KEYED_MUTEX_EXTENSION_NAME));
    CHECK(contains(with, VK_KHR_WIN32_KEYED_MUTEX_EXTENSION_NAME));
}

VULTRA_TEST(replacement_loader_rejects_bad_manifests) {
    const auto directory =
        std::filesystem::temp_directory_path() /
        ("vultra-replacement-loader-" + std::to_string(GetCurrentProcessId()) +
         "-" + vultra::paths::TimestampForFilename());
    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    CHECK(!ec);
    const auto manifest_path = directory / "manifest.txt";
    const auto rtv_path = directory / "rtv_after.bin";
    const std::string valid =
        "draw_index=1 type=DrawIndexed index_count=6 start_index=0 "
        "base_vertex=768 rtv_format=28 rtv_width=2 rtv_height=2 "
        "viewport=0,0,2x2 topology=4 scissor=0 scissor_rect=0,0,2,2 "
        "vs=0x6ac4a20eccdabf3f ps=0x376df559ebf1cde2";
    const auto write_capture = [&](const std::string& manifest,
                                   size_t rtv_bytes) {
        CHECK(vultra::platform::WriteTextFile(manifest_path, manifest));
        std::ofstream rtv(rtv_path, std::ios::binary | std::ios::trunc);
        const std::vector<uint8_t> zeros(rtv_bytes, 0);
        rtv.write(reinterpret_cast<const char*>(zeros.data()),
                  static_cast<std::streamsize>(zeros.size()));
        CHECK(rtv.good());
    };
    const ScopedEnv directory_env(
        "VULTRA_DRAW_REPLACE_DIR",
        vultra::platform::Utf8FromWide(directory.wstring()));
    {
        const ScopedEnv index("VULTRA_DRAW_REPLACE_INDEX", "1");
        write_capture(valid, 16);
        vultra::translate::detail::ReplacementCapture state;
        CHECK(vultra::translate::detail::EnsureReplacementLoaded(&state));
        CHECK_EQ(state.width, 2u);
        CHECK_EQ(state.height, 2u);
        CHECK_EQ(state.format, 28u);
        CHECK_EQ(state.index_count, 6u);
        CHECK_EQ(state.topology, 4u);
        CHECK(!state.scissor_enable);
        CHECK(state.expected_checksum != 0);
    }
    {
        const ScopedEnv preload("VULTRA_DRAW_REPLACE_PRELOAD", "async");
        const auto log = directory / "preload.log";
        const ScopedEnv capture(
            "VULTRA_DRAW_CAPTURE",
            vultra::platform::Utf8FromWide(log.wstring()));
        vultra::translate::detail::PreloadReplacementIfRequested();
        auto& global = vultra::translate::detail::ReplacementState();
        CHECK(global.preload_future.valid());
        CHECK(vultra::translate::detail::EnsureReplacementLoaded(&global));
        CHECK(global.ok);
        const auto text = vultra::platform::ReadTextFile(log);
        CHECK(text.has_value());
        CHECK(text->find("replace-preload-async") != std::string::npos);
    }
    {
        vultra::translate::detail::ReplacementCapture local;
        local.preload_future = std::async(
            std::launch::async,
            vultra::translate::detail::PreloadReplacementWorker, &local);
    }
    {
        const ScopedEnv index("VULTRA_DRAW_REPLACE_INDEX", "not-a-number");
        CHECK(!vultra::translate::detail::ReplacementConfigured());
    }
    {
        const ScopedEnv index("VULTRA_DRAW_REPLACE_INDEX", "1");
        write_capture(valid, 15);
        vultra::translate::detail::ReplacementCapture state;
        CHECK(!vultra::translate::detail::EnsureReplacementLoaded(&state));
        write_capture(valid, 16);
        std::string instanced = valid;
        instanced.replace(instanced.find("type=DrawIndexed"),
                          std::string("type=DrawIndexed").size(),
                          "type=DrawIndexedInstanced");
        write_capture(instanced, 16);
        vultra::translate::detail::ReplacementCapture instanced_state;
        CHECK(!vultra::translate::detail::EnsureReplacementLoaded(
            &instanced_state));
        std::string bad_viewport = valid;
        bad_viewport.replace(bad_viewport.find("viewport=0,0,2x2"),
                             std::string("viewport=0,0,2x2").size(),
                             "viewport=0,0,1x1");
        write_capture(bad_viewport, 16);
        vultra::translate::detail::ReplacementCapture viewport_state;
        CHECK(!vultra::translate::detail::EnsureReplacementLoaded(
            &viewport_state));
        std::string bad_format = valid;
        bad_format.replace(bad_format.find("rtv_format=28"),
                           std::string("rtv_format=28").size(),
                           "rtv_format=27");
        write_capture(bad_format, 16);
        vultra::translate::detail::ReplacementCapture format_state;
        CHECK(!vultra::translate::detail::EnsureReplacementLoaded(
            &format_state));
        std::string legacy_no_scissor = valid;
        const auto legacy_tokens =
            legacy_no_scissor.find(" scissor=0 scissor_rect=0,0,2,2");
        CHECK(legacy_tokens != std::string::npos);
        legacy_no_scissor.erase(
            legacy_tokens, std::string(" scissor=0 scissor_rect=0,0,2,2").size());
        write_capture(legacy_no_scissor, 16);
        vultra::translate::detail::ReplacementCapture no_scissor_state;
        CHECK(vultra::translate::detail::EnsureReplacementLoaded(
            &no_scissor_state));
        CHECK(!no_scissor_state.scissor_enable);
        CHECK_EQ(no_scissor_state.scissor_right, 2);
        std::string bad_width = valid;
        bad_width.replace(bad_width.find("rtv_width=2"),
                          std::string("rtv_width=2").size(), "rtv_width=2x");
        write_capture(bad_width, 16);
        vultra::translate::detail::ReplacementCapture bad_width_state;
        CHECK(!vultra::translate::detail::EnsureReplacementLoaded(
            &bad_width_state));
        std::string missing_rect = valid;
        const auto rect = missing_rect.find(" scissor_rect=0,0,2,2");
        CHECK(rect != std::string::npos);
        missing_rect.erase(rect, std::string(" scissor_rect=0,0,2,2").size());
        write_capture(missing_rect, 16);
        vultra::translate::detail::ReplacementCapture legacy_state;
        CHECK(vultra::translate::detail::EnsureReplacementLoaded(
            &legacy_state));
        CHECK_EQ(legacy_state.scissor_right, 2);
        std::string enabled_without_rect = missing_rect;
        enabled_without_rect.replace(enabled_without_rect.find("scissor=0"),
                                     std::string("scissor=0").size(),
                                     "scissor=1");
        write_capture(enabled_without_rect, 16);
        vultra::translate::detail::ReplacementCapture missing_rect_state;
        CHECK(!vultra::translate::detail::EnsureReplacementLoaded(
            &missing_rect_state));
        std::string scissor_capture = valid;
        scissor_capture.replace(scissor_capture.find("scissor=0"),
                                std::string("scissor=0").size(), "scissor=1");
        write_capture(scissor_capture, 16);
        vultra::translate::detail::ReplacementCapture scissor_state;
        CHECK(vultra::translate::detail::EnsureReplacementLoaded(
            &scissor_state));
        CHECK(scissor_state.scissor_enable);
        CHECK_EQ(scissor_state.scissor_left, 0);
        CHECK_EQ(scissor_state.scissor_right, 2);
        std::string partial_scissor = valid;
        partial_scissor.replace(partial_scissor.find("scissor=0"),
                                std::string("scissor=0").size(), "scissor=1");
        partial_scissor.replace(partial_scissor.find("scissor_rect=0,0,2,2"),
                                std::string("scissor_rect=0,0,2,2").size(),
                                "scissor_rect=1,0,2,2");
        write_capture(partial_scissor, 16);
        vultra::translate::detail::ReplacementCapture partial_state;
        CHECK(!vultra::translate::detail::EnsureReplacementLoaded(
            &partial_state));
        std::string malformed_scissor = valid;
        malformed_scissor.replace(malformed_scissor.find("scissor=0"),
                                  std::string("scissor=0").size(), "scissor=1x");
        malformed_scissor.replace(
            malformed_scissor.find("scissor_rect=0,0,2,2"),
            std::string("scissor_rect=0,0,2,2").size(),
            "scissor_rect=1,0,2,2");
        write_capture(malformed_scissor, 16);
        vultra::translate::detail::ReplacementCapture malformed_state;
        CHECK(!vultra::translate::detail::EnsureReplacementLoaded(
            &malformed_state));
        std::string invalid_scissor = valid;
        invalid_scissor.replace(invalid_scissor.find("scissor=0"),
                                std::string("scissor=0").size(), "scissor=2");
        write_capture(invalid_scissor, 16);
        vultra::translate::detail::ReplacementCapture invalid_state;
        CHECK(!vultra::translate::detail::EnsureReplacementLoaded(
            &invalid_state));
        std::string bad_rect = valid;
        bad_rect.replace(bad_rect.find("scissor_rect=0,0,2,2"),
                         std::string("scissor_rect=0,0,2,2").size(),
                         "scissor_rect=0,0,2,2garbage");
        write_capture(bad_rect, 16);
        vultra::translate::detail::ReplacementCapture rect_tail_state;
        CHECK(!vultra::translate::detail::EnsureReplacementLoaded(
            &rect_tail_state));
        std::string bad_hash = valid;
        bad_hash += "garbage";
        write_capture(bad_hash, 16);
        vultra::translate::detail::ReplacementCapture hash_state;
        CHECK(!vultra::translate::detail::EnsureReplacementLoaded(
            &hash_state));
        std::filesystem::remove(manifest_path, ec);
        CHECK(!ec);
        vultra::translate::detail::ReplacementCapture missing_state;
        CHECK(!vultra::translate::detail::EnsureReplacementLoaded(
            &missing_state));
    }
    std::filesystem::remove_all(directory, ec);
}

VULTRA_TEST(texture_share_helpers) {
    CHECK_EQ(vultra::bench::FormatLuid(0x00000000000104DCull),
             std::string("00000000000104DC"));
    CHECK_EQ(vultra::bench::FormatLuid(0xFFFFFFFFFFFFFFFFull),
             std::string("FFFFFFFFFFFFFFFF"));

    const uint8_t expected[4] = {17, 34, 51, 255};
    // Two rows with a 16-byte pitch; the last 8 bytes of each row are padding.
    std::vector<uint8_t> pixels(2 * 16, 0xAA);
    for (uint32_t y = 0; y < 2; ++y) {
        for (uint32_t x = 0; x < 2; ++x) {
            std::memcpy(pixels.data() + y * 16 + x * 4, expected, 4);
        }
    }
    uint64_t mismatched = 99;
    std::string first;
    CHECK(vultra::bench::CompareTextureBytes(pixels.data(), 16, 2, 2,
                                             expected, &mismatched, &first));
    CHECK_EQ(mismatched, 0ull);
    CHECK(first.empty());

    // Change the first channel of pixel (1,0); the comparison must report one
    // mismatched pixel and ignore the 0xAA padding bytes.
    pixels[4] = 18;
    CHECK(!vultra::bench::CompareTextureBytes(pixels.data(), 16, 2, 2,
                                              expected, &mismatched, &first));
    CHECK_EQ(mismatched, 1ull);
    CHECK(first == "first mismatch at (1,0): 18,34,51,255");
}

VULTRA_TEST(d3d11_texture_share_report) {
    vultra::bench::D3d11TextureShareResult result;
    result.attempted = true;
    result.setup_complete = true;
    result.success = true;
    result.content_match = true;
    result.keyed_mutex = true;
    result.keyed_mutex_used = true;
    result.external_memory_importable = true;
    result.dedicated_only = true;
    result.d3d11_debug_requested = true;
    result.d3d11_debug_enabled = true;
    result.d3d11_debug_message_count = 2;
    result.d3d11_debug_error_count = 0;
    result.d3d11_debug_warning_count = 1;
    result.poisoned = true;
    result.poison_verified = true;
    result.gpu_index = 2;
    result.gpu_name = "Test GPU";
    result.luid = "00000000000104DC";
    result.dxgi_luid = result.luid;
    result.width = 1024;
    result.height = 1024;
    result.bytes = 4194304;
    result.setup_ms = 10.5;
    result.roundtrip_ms = 2.5;
    result.outcome = "validated";
    const auto json =
        vultra::bench::D3d11TextureShareToJson(result, "build", "timestamp");
    const std::string text = vultra::json::Serialize(json, true);
    CHECK(text.find("vultra_shared_texture_probe") != std::string::npos);
    CHECK(text.find("\"handle_type\": \"D3D11_TEXTURE\"") != std::string::npos);
    CHECK(text.find("\"keyed_mutex\": true") != std::string::npos);
    CHECK(text.find("\"keyed_mutex_used\": true") != std::string::npos);
    CHECK(text.find("\"external_memory_importable\": true") != std::string::npos);
    CHECK(text.find("\"dedicated_only\": true") != std::string::npos);
    CHECK(text.find("\"d3d11_debug_requested\": true") != std::string::npos);
    CHECK(text.find("\"d3d11_debug_enabled\": true") != std::string::npos);
    CHECK(text.find("\"d3d11_debug_message_count\": 2") != std::string::npos);
    CHECK(text.find("\"d3d11_debug_error_count\": 0") != std::string::npos);
    CHECK(text.find("\"d3d11_debug_warning_count\": 1") != std::string::npos);
    CHECK(text.find("\"poisoned\": true") != std::string::npos);
    CHECK(text.find("\"poison_verified\": true") != std::string::npos);
    CHECK(text.find("\"content_match\": true") != std::string::npos);
    CHECK(text.find("\"roundtrip_ms\": 2.5") != std::string::npos);
    CHECK(text.find("\"outcome\": \"validated\"") != std::string::npos);
    CHECK(text.find("not cross-GPU") != std::string::npos);
}

VULTRA_TEST(d3d11_texture_share_failure_report) {
    vultra::bench::D3d11TextureShareResult result;
    result.attempted = true;
    result.setup_complete = true;
    result.outcome = "failed";
    result.error = "D3D11 readback did not match the Vulkan clear color";
    result.width = 1024;
    result.height = 1024;
    result.content_match = false;
    result.mismatched_pixels = 3;
    result.first_mismatch = "first mismatch at (4,5): 0,0,0,0";
    const auto json =
        vultra::bench::D3d11TextureShareToJson(result, "build", "timestamp");
    const std::string text = vultra::json::Serialize(json, true);
    CHECK(text.find("\"success\": false") != std::string::npos);
    CHECK(text.find("\"content_match\": false") != std::string::npos);
    CHECK(text.find("\"outcome\": \"failed\"") != std::string::npos);
    CHECK(text.find("\"mismatched_pixels\": 3") != std::string::npos);
    CHECK(text.find("first mismatch at (4,5)") != std::string::npos);
    CHECK(text.find("D3D11 readback did not match") != std::string::npos);
}

VULTRA_TEST(sdk_capability_report) {
    const VultraSdkVersion version = vultra_sdk_version();
    CHECK_EQ(version.major, static_cast<uint32_t>(VULTRA_SDK_VERSION_MAJOR));
    CHECK_EQ(version.minor, static_cast<uint32_t>(VULTRA_SDK_VERSION_MINOR));
    CHECK_EQ(version.patch, static_cast<uint32_t>(VULTRA_SDK_VERSION_PATCH));
    CHECK_EQ(version.abi, static_cast<uint32_t>(VULTRA_SDK_ABI_VERSION));
    CHECK_EQ(std::string(vultra_sdk_version_string()), std::string("0.1.0"));

    VultraSdkCapabilities capabilities{};
    capabilities.struct_size = sizeof(VultraSdkCapabilities);
    CHECK_EQ(vultra_sdk_capabilities(&capabilities), 0);
    CHECK((capabilities.flags & VULTRA_SDK_CAP_CAPTURED_DRAW_REPLAY) != 0);
    CHECK((capabilities.flags & VULTRA_SDK_CAP_MULTI_GPU_REPLAY) != 0);
    CHECK((capabilities.flags & VULTRA_SDK_CAP_SPLIT_FRAME_REPLAY) != 0);
    CHECK((capabilities.flags & VULTRA_SDK_CAP_MRT_REPLAY) != 0);
    CHECK((capabilities.flags & VULTRA_SDK_CAP_PRESENT_OVERLAY) != 0);
    CHECK((capabilities.flags & VULTRA_SDK_CAP_D3D9_SUBSET_TRANSLATION) != 0);
    CHECK((capabilities.flags & VULTRA_SDK_CAP_CROSS_GPU_HANDOFF) != 0);
    CHECK((capabilities.flags & VULTRA_SDK_CAP_LIVE_DEPTH_REPLACEMENT) != 0);
    CHECK_EQ(capabilities.max_render_targets, 4u);
    CHECK_EQ(capabilities.max_texture_slots, 8u);
    CHECK((capabilities.flags & VULTRA_SDK_CAP_CHAINED_CROSS_GPU_HANDOFF) != 0);
    CHECK_EQ(capabilities.max_sampler_slots, 4u);
    CHECK_EQ(capabilities.max_vs_constant_buffers, 4u);
    CHECK_EQ(capabilities.max_ps_constant_buffers, 1u);
    CHECK_EQ(capabilities.general_d3d_translation, 0u);
    CHECK_EQ(capabilities.live_multi_gpu_game_rendering, 0u);
    CHECK_EQ(capabilities.production_overlay, 0u);
    CHECK_EQ(capabilities.stable_api, 0u);

    VultraSdkCapabilities wrong_size{};
    CHECK_EQ(vultra_sdk_capabilities(&wrong_size), -1);
    CHECK(std::string(vultra_sdk_last_error()).find("struct_size") !=
          std::string::npos);
    CHECK_EQ(vultra_sdk_capabilities(nullptr), -1);

    char buffer[2048] = {};
    const int length = vultra_sdk_capabilities_json(buffer, sizeof(buffer));
    CHECK(length > 0);
    const std::string text(buffer);
    CHECK(text.find("\"captured_draw_replay\":true") != std::string::npos);
    CHECK(text.find("\"general_d3d_translation\":false") != std::string::npos);
    CHECK(text.find("\"live_multi_gpu_game_rendering\":false") !=
          std::string::npos);
    CHECK(text.find("\"max_render_targets\":4") != std::string::npos);
    CHECK(text.find("\"d3d9_subset_translation\":true") != std::string::npos);
    CHECK(text.find("\"cross_gpu_handoff\":true") != std::string::npos);
    // A short buffer is truncated but still terminated and reports the full
    // required length.
    char tiny[8] = {};
    CHECK_EQ(vultra_sdk_capabilities_json(tiny, sizeof(tiny)), length);
    CHECK_EQ(tiny[7], '\0');
}

VULTRA_TEST(sdk_replay_entry_point) {
    VultraSdkReplayResult result{};
    result.struct_size = sizeof(VultraSdkReplayResult);
    // A null capture directory is rejected.
    CHECK_EQ(vultra_sdk_replay_captured_draw(nullptr, nullptr, nullptr, &result),
             -1);
    CHECK(std::string(vultra_sdk_last_error()).find("capture_dir") !=
          std::string::npos);
    // A null result is rejected.
    CHECK_EQ(vultra_sdk_replay_captured_draw("C:/capture", nullptr, nullptr,
                                             nullptr),
             -1);
    // A mismatched options struct_size is rejected.
    VultraSdkReplayOptions options{};
    options.gpu_index = -1;
    options.tile_count = 1;
    CHECK_EQ(vultra_sdk_replay_captured_draw("C:/capture", nullptr, &options,
                                             &result),
             -1);
    CHECK(std::string(vultra_sdk_last_error()).find("struct_size") !=
          std::string::npos);
    // The external backend requires a shader directory.
    options.struct_size = sizeof(VultraSdkReplayOptions);
    options.flags = VULTRA_SDK_REPLAY_EXTERNAL_BACKEND;
    CHECK_EQ(vultra_sdk_replay_captured_draw("C:/capture", nullptr, &options,
                                             &result),
             -1);
    CHECK(std::string(vultra_sdk_last_error()).find("shader_dir") !=
          std::string::npos);
    // A nonexistent capture returns a replay result with an error (no GPU
    // work is needed for this failure).
    options.flags = 0;
    result = VultraSdkReplayResult{};
    result.struct_size = sizeof(VultraSdkReplayResult);
    CHECK_EQ(vultra_sdk_replay_captured_draw(
                 "C:/vultra-nonexistent-capture", nullptr, &options, &result),
             0);
    CHECK_EQ(result.success, 0);
    CHECK(result.error[0] != '\0');
}

VULTRA_TEST(sdk_sequence_entry_point) {
    VultraSdkSequenceResult result{};
    result.struct_size = sizeof(VultraSdkSequenceResult);
    // A null capture directory is rejected.
    CHECK_EQ(vultra_sdk_replay_frame_sequence(nullptr, nullptr, nullptr,
                                              nullptr, &result),
             -1);
    CHECK(std::string(vultra_sdk_last_error()).find("capture_dir") !=
          std::string::npos);
    // A null result is rejected.
    CHECK_EQ(vultra_sdk_replay_frame_sequence("C:/capture", nullptr, nullptr,
                                              nullptr, nullptr),
             -1);
    // A mismatched options struct_size is rejected.
    VultraSdkSequenceOptions options{};
    options.gpu_index = -1;
    CHECK_EQ(vultra_sdk_replay_frame_sequence("C:/capture", nullptr, nullptr,
                                              &options, &result),
             -1);
    CHECK(std::string(vultra_sdk_last_error()).find("struct_size") !=
          std::string::npos);
    // The external backend requires a shader directory.
    options.struct_size = sizeof(VultraSdkSequenceOptions);
    options.flags = VULTRA_SDK_REPLAY_EXTERNAL_BACKEND;
    CHECK_EQ(vultra_sdk_replay_frame_sequence("C:/capture", nullptr, nullptr,
                                              &options, &result),
             -1);
    CHECK(std::string(vultra_sdk_last_error()).find("shader_dir") !=
          std::string::npos);
    // A nonexistent capture returns a replay result with an error and needs
    // no GPU work.
    options.flags = 0;
    result = VultraSdkSequenceResult{};
    result.struct_size = sizeof(VultraSdkSequenceResult);
    CHECK_EQ(vultra_sdk_replay_frame_sequence(
                 "C:/vultra-nonexistent-capture", nullptr, nullptr, &options,
                 &result),
             0);
    CHECK_EQ(result.success, 0);
    CHECK(result.error[0] != '\0');
}

VULTRA_TEST(sdk_chain_entry_point) {
    VultraSdkChainResult result{};
    result.struct_size = sizeof(VultraSdkChainResult);
    CHECK_EQ(vultra_sdk_replay_chain(nullptr, "C:/capture", nullptr, nullptr,
                                     &result),
             -1);
    CHECK(std::string(vultra_sdk_last_error()).find("null") !=
          std::string::npos);
    CHECK_EQ(vultra_sdk_replay_chain("C:/capture", nullptr, nullptr, nullptr,
                                     &result),
             -1);
    CHECK_EQ(vultra_sdk_replay_chain("C:/capture", "C:/capture", nullptr, nullptr,
                                     nullptr),
             -1);
    VultraSdkChainResult bad_result{};
    CHECK_EQ(vultra_sdk_replay_chain("C:/capture", "C:/capture", nullptr, nullptr,
                                     &bad_result),
             -1);
    CHECK(std::string(vultra_sdk_last_error()).find("struct_size") !=
          std::string::npos);
    VultraSdkChainOptions options{};
    options.struct_size = sizeof(VultraSdkChainOptions);
    options.first_gpu_index = 1;
    options.second_gpu_index = 1;
    CHECK_EQ(vultra_sdk_replay_chain("C:/capture", "C:/capture", nullptr,
                                     &options, &result),
             -1);
    CHECK(std::string(vultra_sdk_last_error()).find("distinct") !=
          std::string::npos);
    options.second_gpu_index = 2;
    options.flags = VULTRA_SDK_CHAIN_EXTERNAL_BACKEND;
    CHECK_EQ(vultra_sdk_replay_chain("C:/capture", "C:/capture", nullptr,
                                     &options, &result),
             -1);
    CHECK(std::string(vultra_sdk_last_error()).find("shader") !=
          std::string::npos);
}

VULTRA_TEST(sdk_gpu_enumeration) {
    // The count pointer is required.
    CHECK_EQ(vultra_sdk_enumerate_gpus(nullptr, 0, nullptr), -1);
    uint32_t count = 0;
    CHECK_EQ(vultra_sdk_enumerate_gpus(nullptr, 0, &count), 0);
    if (count == 0) {
        // No Vulkan GPU on this machine: nothing more to check.
        return;
    }
    std::vector<VultraSdkGpuInfo> gpus(count);
    for (auto& info : gpus) info.struct_size = sizeof(VultraSdkGpuInfo);
    uint32_t written = 0;
    CHECK_EQ(vultra_sdk_enumerate_gpus(gpus.data(), count, &written), 0);
    CHECK_EQ(written, count);
    for (const auto& info : gpus) {
        CHECK(info.name[0] != '\0');
        CHECK(info.vendor_id != 0);
        CHECK_EQ(info.struct_size, static_cast<uint32_t>(sizeof(VultraSdkGpuInfo)));
    }
    // A capacity smaller than the GPU count fills only that many entries.
    VultraSdkGpuInfo first{};
    first.struct_size = sizeof(VultraSdkGpuInfo);
    written = 0;
    CHECK_EQ(vultra_sdk_enumerate_gpus(&first, 1, &written), 0);
    CHECK_EQ(written, 1u);
    CHECK(first.name[0] != '\0');
    // An entry whose struct_size was not set fails closed.
    VultraSdkGpuInfo bad{};
    CHECK_EQ(vultra_sdk_enumerate_gpus(&bad, 1, &written), -1);
    CHECK(std::string(vultra_sdk_last_error()).find("struct_size") !=
          std::string::npos);
}

VULTRA_TEST(d3d9_subset_translates_probe_shaders) {
    // Synthetic vs_2_0: def c0; dcl_position v0; mad oPos, v0.xyxx,
    // c1.xyyy, c1.yzwz; mov oD0, c0; end.
    const auto instruction = [](uint32_t opcode, std::initializer_list<uint32_t> params) {
        std::vector<uint32_t> words;
        words.push_back((static_cast<uint32_t>(params.size()) << 24) | opcode);
        words.insert(words.end(), params.begin(), params.end());
        return words;
    };
    std::vector<uint32_t> vs_words = {0xFFFE0200u};
    const auto append = [](std::vector<uint32_t>* target,
                           const std::vector<uint32_t>& more) {
        target->insert(target->end(), more.begin(), more.end());
    };
    uint32_t color_bits[4] = {};
    const float color[4] = {0.1f, 0.9f, 0.2f, 1.0f};
    std::memcpy(color_bits, color, sizeof(color_bits));
    append(&vs_words, instruction(81, {0xA00F0000u, color_bits[0], color_bits[1],
                                       color_bits[2], color_bits[3]}));
    append(&vs_words, instruction(31, {0x80000000u, 0x900F0000u}));
    append(&vs_words, instruction(4, {0xC00F0000u, 0x90240000u, 0xA0400001u,
                                      0xA0150001u}));
    append(&vs_words, instruction(46, {0xB0000000u, 0xA0E40000u}));  // mova a0, c0
    append(&vs_words, instruction(1, {0x800F0001u, 0x20E42003u, 0xB0000000u}));  // mov r1, c[a0.x + 3]
    append(&vs_words, instruction(1, {0xD00F0000u, 0xA0E40000u}));
    vs_words.push_back(0x0000FFFFu);
    // Synthetic ps_2_0: mov r0, v0; mov oC0, r0; end.
    std::vector<uint32_t> ps_words = {0xFFFF0200u};
    append(&ps_words, instruction(1, {0x800F0000u, 0x90E40000u}));
    append(&ps_words, instruction(1, {0x800F0800u, 0x80E40000u}));
    ps_words.push_back(0x0000FFFFu);
    std::vector<uint8_t> vs(vs_words.size() * sizeof(uint32_t));
    std::memcpy(vs.data(), vs_words.data(), vs.size());
    std::vector<uint8_t> ps(ps_words.size() * sizeof(uint32_t));
    std::memcpy(ps.data(), ps_words.data(), ps.size());

    const auto vs_translation = vultra::translate::TranslateD3d9Shader(vs, false);
    CHECK(vs_translation.success);
    CHECK(vs_translation.instruction_count > 0);
    CHECK(vs_translation.spirv.size() >= 5 * sizeof(uint32_t));
    uint32_t magic = 0;
    std::memcpy(&magic, vs_translation.spirv.data(), sizeof(magic));
    CHECK_EQ(magic, 0x07230203u);
    const auto ps_translation = vultra::translate::TranslateD3d9Shader(ps, true);
    CHECK(ps_translation.success);
    CHECK(ps_translation.instruction_count > 0);
    // Optional debug dump for offline spirv-val.
    char subset_dump[8] = {};
    const bool dump_subset =
        GetEnvironmentVariableA("VULTRA_D3D9_SUBSET_DUMP", subset_dump,
                                sizeof(subset_dump)) > 0;
    if (dump_subset) {
        const auto dump = [](const char* name, const std::vector<uint8_t>& bytes) {
            std::ofstream out(std::filesystem::temp_directory_path() / name,
                              std::ios::binary);
            out.write(reinterpret_cast<const char*>(bytes.data()),
                      static_cast<std::streamsize>(bytes.size()));
        };
        dump("vultra-d3d9-subset-vs.spv", vs_translation.spirv);
        dump("vultra-d3d9-subset-ps.spv", ps_translation.spirv);
    }

    // Wrong stage, truncated and malformed inputs fail closed with a message.
    const auto wrong_stage = vultra::translate::TranslateD3d9Shader(vs, true);
    CHECK(!wrong_stage.success);
    CHECK(!wrong_stage.error.empty());
    const std::vector<uint8_t> truncated(vs.begin(), vs.begin() + 6);
    const auto truncated_result =
        vultra::translate::TranslateD3d9Shader(truncated, false);
    CHECK(!truncated_result.success);
    const std::vector<uint8_t> garbage = {0, 1, 2, 3, 4, 5, 6, 7};
    const auto garbage_result =
        vultra::translate::TranslateD3d9Shader(garbage, false);
    CHECK(!garbage_result.success);
    CHECK(!garbage_result.error.empty());
}

VULTRA_TEST(d3d9_subset_translates_extended_alu) {
    // ps_2_0 with min/max/frc/rcp/rsq/exp/log and the negate/abs modifiers.
    const auto instruction = [](uint32_t opcode, std::initializer_list<uint32_t> params) {
        std::vector<uint32_t> words;
        words.push_back((static_cast<uint32_t>(params.size()) << 24) | opcode);
        words.insert(words.end(), params.begin(), params.end());
        return words;
    };
    std::vector<uint32_t> words = {0xFFFF0200u};
    const auto append = [&words](const std::vector<uint32_t>& more) {
        words.insert(words.end(), more.begin(), more.end());
    };
    append(instruction(1, {0x800F0000u, 0xA0E40000u}));  // mov r0, c0
    append(instruction(10, {0x800F0000u, 0x80E40000u, 0xA0E40001u}));  // min r0, r0, c1
    append(instruction(11, {0x800F0000u, 0x80E40000u, 0xA0E40001u}));  // max
    append(instruction(19, {0x800F0001u, 0x80E40000u}));  // frc r1, r0
    append(instruction(6, {0x800F0001u, 0x80E40000u}));   // rcp r1, r0
    append(instruction(7, {0x800F0001u, 0x80E40000u}));   // rsq r1, r0
    append(instruction(14, {0x800F0001u, 0x80E40000u}));  // exp r1, r0
    append(instruction(15, {0x800F0001u, 0x80E40000u}));  // log r1, r0
    append(instruction(1, {0x800F0002u, 0x01E40000u}));   // mov r2, -r0
    append(instruction(1, {0x800F0002u, 0x0BE40000u}));   // mov r2, |r0|
    append(instruction(8, {0x800F0003u, 0x80E40000u, 0xA0E40001u}));  // dp3 r3, r0, c1
    append(instruction(12, {0x800F0003u, 0x80E40000u, 0xA0E40001u})); // slt r3, r0, c1
    append(instruction(13, {0x800F0003u, 0x80E40000u, 0xA0E40001u})); // sge r3, r0, c1
    append(instruction(18, {0x800F0003u, 0x80E40000u, 0xA0E40001u, 0xA0E40002u}));  // lrp
    append(instruction(32, {0x800F0003u, 0x80E40000u, 0xA0E40001u}));  // pow
    append(instruction(33, {0x800F0003u, 0x80E40000u, 0xA0E40001u}));  // crs
    append(instruction(35, {0x800F0003u, 0x80E40000u}));  // abs
    append(instruction(36, {0x800F0003u, 0x80E40000u}));  // nrm
    append(instruction(65, {0x80E40000u}));  // texkill t0
    append(instruction(47, {0x80000000u, 1u}));  // defb b0, true
    append(instruction(40, {0x80000000u}));  // if b0
    append(instruction(1, {0x800F0004u, 0xA0E40000u}));  // mov r4, c0
    append(instruction(42, {0}));  // else
    append(instruction(1, {0x800F0004u, 0xA0E40001u}));  // mov r4, c1
    append(instruction(43, {0}));  // endif (outer if)
    append(instruction(41 | (4u << 16), {0x80E40000u, 0xA0E40000u}));  // ifc_lt
    append(instruction(1, {0x800F0007u, 0xA0E40001u}));  // mov r7, c1
    append(instruction(43, {0}));  // endif (ifc)
    append(instruction(38, {0xF0000000u}));  // rep i0 (loop register)
    append(instruction(1, {0x800F0005u, 0xA0E40000u}));  // mov r5, c0
    append(instruction(44, {0}));  // break
    append(instruction(96, {0x30E41000u}));  // breakp p0
    append(instruction(45 | (1u << 16), {0x80E40000u, 0xA0E40000u}));  // breakc_gt
    append(instruction(39, {0}));  // endrep
    append(instruction(88, {0x800F0006u, 0x80E40000u, 0xA0E40000u, 0xA0E40001u}));  // cmp
    append(instruction(90, {0x800F0006u, 0x80E40000u, 0xA0E40000u, 0xA0E40001u}));  // dp2add
    append(instruction(27, {0xF0000000u, 0xB0000000u}));  // loop aL, i0
    append(instruction(1, {0x800F0007u, 0xF0E40000u}));  // mov r7, aL
    append(instruction(29, {0}));  // endloop
    append(instruction(66, {0x800F0008u, 0x32E40000u, 0x20E40800u}));  // texldb t0
    append(instruction(66, {0x800F0009u, 0x39E40000u, 0x20E40800u}));  // texld t0(dz)
    append(instruction(66, {0x800F000Au, 0x3AE40000u, 0x20E40800u}));  // texld t0(dw)
    append(instruction(37, {0x800F000Bu, 0xA0E40000u}));  // sincos r11, c0
    append(instruction(78, {0x800F000Bu, 0xA0E40000u}));  // expp r11, c0
    append(instruction(79, {0x800F000Bu, 0xA0E40000u}));  // logp r11, c0
    append(instruction(23, {0x800F000Cu, 0xA0E40000u, 0xA0E40001u}));  // m3x3 r12, c0, c1
    append(instruction(34, {0x800F000Du, 0xA0E40000u}));  // sgn r13, c0
    append(instruction(91, {0x800F000Eu, 0xA0E40000u}));  // dsx r14, c0
    append(instruction(92, {0x800F000Eu, 0xA0E40000u}));  // dsy r14, c0
    append(instruction(16, {0x800F000Fu, 0xA0E40000u}));  // lit r15, c0
    append(instruction(17, {0x800F000Fu, 0xA0E40000u, 0xA0E40001u}));  // dst r15, c0, c1
    append(instruction(20, {0x800F0006u, 0x90E40000u, 0xA0E40000u}));  // m4x4 r6, v0, c0
    append(instruction(1, {0x800F0800u, 0x80E40000u}));   // mov oC0, r0
    words.push_back(0x0000FFFFu);
    std::vector<uint8_t> bytes(words.size() * sizeof(uint32_t));
    std::memcpy(bytes.data(), words.data(), bytes.size());
    const auto translation = vultra::translate::TranslateD3d9Shader(bytes, true);
    if (!translation.success) {
        throw std::runtime_error("extended ALU translation failed: " +
                                 translation.error);
    }
    CHECK(translation.success);
    CHECK(translation.instruction_count >= 10);
    uint32_t magic = 0;
    std::memcpy(&magic, translation.spirv.data(), sizeof(magic));
    CHECK_EQ(magic, 0x07230203u);
    char subset_dump[8] = {};
    if (GetEnvironmentVariableA("VULTRA_D3D9_SUBSET_DUMP", subset_dump,
                                sizeof(subset_dump)) > 0) {
        std::ofstream out(std::filesystem::temp_directory_path() /
                              "vultra-d3d9-subset-ext.spv",
                          std::ios::binary);
        out.write(reinterpret_cast<const char*>(translation.spirv.data()),
                  static_cast<std::streamsize>(translation.spirv.size()));
    }
}

VULTRA_TEST(d3d9_subset_translates_texld) {
    // ps_2_0: texld r0, t0, s0; mov oC0, r0; end
    // t0 is texture register 0 (type 3), s0 is sampler 0 (type 10).
    const std::vector<uint32_t> words = {
        0xFFFF0200u,
        (3u << 24) | 66u, 0x800F0000u, 0x30E40000u, 0x20E40800u,  // texld
        (2u << 24) | 1u, 0x800F0800u, 0x80E40000u,                // mov oC0, r0
        0x0000FFFFu};
    std::vector<uint8_t> bytes(words.size() * sizeof(uint32_t));
    std::memcpy(bytes.data(), words.data(), bytes.size());
    const auto translation = vultra::translate::TranslateD3d9Shader(bytes, true);
    if (!translation.success) {
        throw std::runtime_error("texld translation failed: " + translation.error);
    }
    uint32_t magic = 0;
    std::memcpy(&magic, translation.spirv.data(), sizeof(magic));
    CHECK_EQ(magic, 0x07230203u);
    char subset_dump[8] = {};
    if (GetEnvironmentVariableA("VULTRA_D3D9_SUBSET_DUMP", subset_dump,
                                sizeof(subset_dump)) > 0) {
        std::ofstream out(std::filesystem::temp_directory_path() /
                              "vultra-d3d9-subset-texld.spv",
                          std::ios::binary);
        out.write(reinterpret_cast<const char*>(translation.spirv.data()),
                  static_cast<std::streamsize>(translation.spirv.size()));
    }
}

VULTRA_TEST(d3d9_subset_translates_call_label) {
    // vs_2_0: call l0; mov oPos, c0; label l0; mov oPos, c0; ret; end
    const auto instruction = [](uint32_t opcode, std::initializer_list<uint32_t> params) {
        std::vector<uint32_t> words;
        words.push_back((static_cast<uint32_t>(params.size()) << 24) | opcode);
        words.insert(words.end(), params.begin(), params.end());
        return words;
    };
    std::vector<uint32_t> words = {0xFFFE0200u};
    const auto append = [&words](const std::vector<uint32_t>& more) {
        words.insert(words.end(), more.begin(), more.end());
    };
    append(instruction(25, {0x20000800u}));               // call l0
    append(instruction(26, {0x20000800u, 0xA0E40000u})); // callnz l0, c0
    append(instruction(1, {0xC00F0000u, 0xA0E40000u}));   // mov oPos, c0
    append(instruction(30, {0x20000800u}));               // label l0
    append(instruction(1, {0xC00F0000u, 0xA0E40001u}));   // mov oPos, c1
    append(instruction(28, {}));                          // ret
    words.push_back(0x0000FFFFu);
    std::vector<uint8_t> bytes(words.size() * sizeof(uint32_t));
    std::memcpy(bytes.data(), words.data(), bytes.size());
    const auto translation = vultra::translate::TranslateD3d9Shader(bytes, false);
    if (!translation.success) {
        throw std::runtime_error("call/label translation failed: " +
                                 translation.error);
    }
    CHECK(translation.instruction_count >= 3);
    char subset_dump[8] = {};
    if (GetEnvironmentVariableA("VULTRA_D3D9_SUBSET_DUMP", subset_dump,
                                sizeof(subset_dump)) > 0) {
        std::ofstream out(std::filesystem::temp_directory_path() /
                              "vultra-d3d9-subset-call.spv",
                          std::ios::binary);
        out.write(reinterpret_cast<const char*>(translation.spirv.data()),
                  static_cast<std::streamsize>(translation.spirv.size()));
    }
}

VULTRA_TEST(d3d9_subset_accepts_shader_model_3) {
    // ps_3_0: texld r0, t0, s0; mov oC0, r0; end
    const std::vector<uint32_t> words = {
        0xFFFF0300u,
        (3u << 24) | 66u, 0x800F0000u, 0x30E40000u, 0x20E40800u,  // texld
        (2u << 24) | 1u, 0x800F0800u, 0x80E40000u,                // mov oC0, r0
        0x0000FFFFu};
    std::vector<uint8_t> bytes(words.size() * sizeof(uint32_t));
    std::memcpy(bytes.data(), words.data(), bytes.size());
    const auto translation = vultra::translate::TranslateD3d9Shader(bytes, true);
    if (!translation.success) {
        throw std::runtime_error("ps_3_0 translation failed: " + translation.error);
    }
    uint32_t magic = 0;
    std::memcpy(&magic, translation.spirv.data(), sizeof(magic));
    CHECK_EQ(magic, 0x07230203u);
    // vs_2_0 bytecode is rejected by the pixel stage gate.
    const auto wrong_stage = vultra::translate::TranslateD3d9Shader(bytes, false);
    CHECK(!wrong_stage.success);
}

VULTRA_TEST(d3d9_subset_translates_explicit_lod) {
    // ps_3_0: texldl r0, t0, s0; texldd r1, t0, s0, c0, c1; mov oC0, r0; end
    const auto instruction = [](uint32_t opcode, std::initializer_list<uint32_t> params) {
        std::vector<uint32_t> words;
        words.push_back((static_cast<uint32_t>(params.size()) << 24) | opcode);
        words.insert(words.end(), params.begin(), params.end());
        return words;
    };
    std::vector<uint32_t> words = {0xFFFF0300u};
    const auto append = [&words](const std::vector<uint32_t>& more) {
        words.insert(words.end(), more.begin(), more.end());
    };
    append(instruction(95, {0x800F0000u, 0x30E40000u, 0x20E40800u}));  // texldl
    append(instruction(93, {0x800F0001u, 0x30E40000u, 0x20E40800u,
                            0xA0E40000u, 0xA0E40001u}));               // texldd
    append(instruction(1, {0x800F0800u, 0x80E40000u}));               // mov oC0, r0
    words.push_back(0x0000FFFFu);
    std::vector<uint8_t> bytes(words.size() * sizeof(uint32_t));
    std::memcpy(bytes.data(), words.data(), bytes.size());
    const auto translation = vultra::translate::TranslateD3d9Shader(bytes, true);
    if (!translation.success) {
        throw std::runtime_error("explicit lod translation failed: " +
                                 translation.error);
    }
    CHECK(translation.instruction_count >= 3);
    char subset_dump[8] = {};
    if (GetEnvironmentVariableA("VULTRA_D3D9_SUBSET_DUMP", subset_dump,
                                sizeof(subset_dump)) > 0) {
        std::ofstream out(std::filesystem::temp_directory_path() /
                              "vultra-d3d9-subset-lod.spv",
                          std::ios::binary);
        out.write(reinterpret_cast<const char*>(translation.spirv.data()),
                  static_cast<std::streamsize>(translation.spirv.size()));
    }
}

VULTRA_TEST(d3d9_subset_translates_vpos) {
    // ps_3_0: mov r0, vPos; mov oC0, r0; end
    const std::vector<uint32_t> words = {
        0xFFFF0300u,
        (2u << 24) | 1u, 0x800F0000u, 0x10E40000u,  // mov r0, vPos
        (2u << 24) | 1u, 0x800F0800u, 0x80E40000u,  // mov oC0, r0
        0x0000FFFFu};
    std::vector<uint8_t> bytes(words.size() * sizeof(uint32_t));
    std::memcpy(bytes.data(), words.data(), bytes.size());
    const auto translation = vultra::translate::TranslateD3d9Shader(bytes, true);
    if (!translation.success) {
        throw std::runtime_error("vPos translation failed: " + translation.error);
    }
    char subset_dump[8] = {};
    if (GetEnvironmentVariableA("VULTRA_D3D9_SUBSET_DUMP", subset_dump,
                                sizeof(subset_dump)) > 0) {
        std::ofstream out(std::filesystem::temp_directory_path() /
                              "vultra-d3d9-subset-vpos.spv",
                          std::ios::binary);
        out.write(reinterpret_cast<const char*>(translation.spirv.data()),
                  static_cast<std::streamsize>(translation.spirv.size()));
    }
}

VULTRA_TEST(sdk_frame_validation_entry) {
    // Missing capture directory is rejected.
    CHECK_EQ(vultra_sdk_validate_frame_capture_json(nullptr, nullptr, 0), -1);
    CHECK_EQ(vultra_sdk_validate_frame_capture_json("", nullptr, 0), -1);
    // A nonexistent capture returns a JSON report (valid=false) rather than
    // failing the call.
    char buffer[1024] = {};
    const int length = vultra_sdk_validate_frame_capture_json(
        "C:/vultra-nonexistent-capture", buffer, sizeof(buffer));
    CHECK(length > 0);
    const std::string text(buffer);
    CHECK(text.find("\"valid\":false") != std::string::npos);
    // Size query and truncation semantics.
    CHECK_EQ(vultra_sdk_validate_frame_capture_json(
                 "C:/vultra-nonexistent-capture", nullptr, 0),
             length);
    char tiny[8] = {};
    CHECK_EQ(vultra_sdk_validate_frame_capture_json(
                 "C:/vultra-nonexistent-capture", tiny, sizeof(tiny)),
             length);
    CHECK_EQ(tiny[7], '\0');
}

VULTRA_TEST(d3d9_subset_translates_setp_predication) {
    // ps_2_0: setp_gt p0, c0, c1; (p0) mov r0, c0; mov oC0, r0; end
    const std::vector<uint32_t> words = {
        0xFFFF0200u,
        (3u << 24) | (1u << 16) | 94u, 0x300F1000u, 0xA0E40000u, 0xA0E40001u,
        (2u << 24) | 0x10000000u | 1u, 0x800F0000u, 0xA0E40000u, 0x30E41000u,
        (2u << 24) | 1u, 0x800F0800u, 0x80E40000u,
        0x0000FFFFu};
    std::vector<uint8_t> bytes(words.size() * sizeof(uint32_t));
    std::memcpy(bytes.data(), words.data(), bytes.size());
    const auto translation = vultra::translate::TranslateD3d9Shader(bytes, true);
    if (!translation.success) {
        throw std::runtime_error("setp/predication translation failed: " +
                                 translation.error);
    }
    char subset_dump[8] = {};
    if (GetEnvironmentVariableA("VULTRA_D3D9_SUBSET_DUMP", subset_dump,
                                sizeof(subset_dump)) > 0) {
        std::ofstream out(std::filesystem::temp_directory_path() /
                              "vultra-d3d9-subset-setp.spv",
                          std::ios::binary);
        out.write(reinterpret_cast<const char*>(translation.spirv.data()),
                  static_cast<std::streamsize>(translation.spirv.size()));
    }
}

VULTRA_TEST(sdk_bmp_export) {
    const std::vector<uint8_t> pixels = {255, 0, 0, 255, 0, 255, 0, 255,
                                        0, 0, 255, 255, 255, 255, 255, 255};
    // Null arguments are rejected.
    CHECK_EQ(vultra_sdk_write_bmp(nullptr, 2, 2, pixels.data()), -1);
    CHECK_EQ(vultra_sdk_write_bmp("C:/vultra-test.bmp", 2, 2, nullptr), -1);
    const auto path = std::filesystem::temp_directory_path() /
                      ("vultra-sdk-" + std::to_string(GetCurrentProcessId()) +
                       ".bmp");
    CHECK_EQ(vultra_sdk_write_bmp(
                 vultra::platform::Utf8FromWide(path.wstring()).c_str(), 2, 2,
                 pixels.data()),
             0);
    CHECK(std::filesystem::exists(path));
    std::vector<uint8_t> bytes;
    {
        std::ifstream input(path, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(input),
                     std::istreambuf_iterator<char>());
    }
    CHECK(bytes.size() == 54 + 16);
    CHECK_EQ(bytes[0], static_cast<uint8_t>('B'));
    CHECK_EQ(bytes[1], static_cast<uint8_t>('M'));
    uint32_t width = 0;
    uint32_t height = 0;
    std::memcpy(&width, bytes.data() + 18, sizeof(width));
    std::memcpy(&height, bytes.data() + 22, sizeof(height));
    CHECK_EQ(width, 2u);
    CHECK_EQ(height, 2u);
    std::filesystem::remove(path);
}

VULTRA_TEST(d3d9_subset_rejects_legacy_shaders) {
    // ps_1_1 predates the token model the translator accepts.
    const std::vector<uint32_t> legacy = {0xFFFF0101u, 0x0000FFFFu};
    std::vector<uint8_t> legacy_bytes(legacy.size() * sizeof(uint32_t));
    std::memcpy(legacy_bytes.data(), legacy.data(), legacy_bytes.size());
    const auto legacy_result =
        vultra::translate::TranslateD3d9Shader(legacy_bytes, true);
    CHECK(!legacy_result.success);
    CHECK(legacy_result.error.find("ps_2_0") != std::string::npos);

    // texdepth (87) is a ps_1_x opcode: an SM2 stream carrying it fails closed.
    const std::vector<uint32_t> texdepth = {
        0xFFFF0200u, (1u << 24) | 87u, 0x800F0000u, 0x0000FFFFu};
    std::vector<uint8_t> texdepth_bytes(texdepth.size() * sizeof(uint32_t));
    std::memcpy(texdepth_bytes.data(), texdepth.data(), texdepth_bytes.size());
    const auto texdepth_result =
        vultra::translate::TranslateD3d9Shader(texdepth_bytes, true);
    CHECK(!texdepth_result.success);
    CHECK(texdepth_result.error.find("unsupported opcode 87") != std::string::npos);
}

VULTRA_TEST(d3d9_subset_translates_vs_texldl) {
    // vs_3_0: texldl r0, v0, s0; mov oPos, r0; end
    const std::vector<uint32_t> words = {
        0xFFFE0300u,
        (3u << 24) | 95u, 0x800F0000u, 0x90E40000u, 0x20E40800u,  // texldl
        (2u << 24) | 1u, 0xC00F0000u, 0x80E40000u,                // mov oPos, r0
        0x0000FFFFu};
    std::vector<uint8_t> bytes(words.size() * sizeof(uint32_t));
    std::memcpy(bytes.data(), words.data(), bytes.size());
    const auto translation = vultra::translate::TranslateD3d9Shader(bytes, false);
    if (!translation.success) {
        throw std::runtime_error("vs_3_0 texldl translation failed: " +
                                 translation.error);
    }
    char subset_dump[8] = {};
    if (GetEnvironmentVariableA("VULTRA_D3D9_SUBSET_DUMP", subset_dump,
                                sizeof(subset_dump)) > 0) {
        std::ofstream out(std::filesystem::temp_directory_path() /
                              "vultra-d3d9-subset-vstexldl.spv",
                          std::ios::binary);
        out.write(reinterpret_cast<const char*>(translation.spirv.data()),
                  static_cast<std::streamsize>(translation.spirv.size()));
    }
}

VULTRA_TEST(sdk_describe_capture) {
    // Required argument and missing manifest are rejected.
    CHECK_EQ(vultra_sdk_describe_capture_json(nullptr, nullptr, 0), -1);
    CHECK_EQ(vultra_sdk_describe_capture_json("C:/vultra-nonexistent-capture",
                                              nullptr, 0),
             -1);
    // The committed D3D9 capture describes itself.
    const auto root = vultra::paths::ExecutableDir().parent_path().parent_path();
    const std::string capture =
        vultra::platform::Utf8FromWide(
            (root / "docs/benchmarks/2026-12-11-d3d9-capture/capture").wstring());
    char buffer[4096] = {};
    const int length = vultra_sdk_describe_capture_json(capture.c_str(), buffer,
                                                       sizeof(buffer));
    CHECK(length > 0);
    const std::string text(buffer);
    CHECK(text.find("\"api\":\"d3d9\"") != std::string::npos);
    CHECK(text.find("\"draw_index\":\"0\"") != std::string::npos);
    CHECK(text.find("\"rtv_after.bin\":true") != std::string::npos);
    // Size query and truncation.
    CHECK_EQ(vultra_sdk_describe_capture_json(capture.c_str(), nullptr, 0), length);
    char tiny[8] = {};
    CHECK_EQ(vultra_sdk_describe_capture_json(capture.c_str(), tiny, sizeof(tiny)),
             length);
    CHECK_EQ(tiny[7], '\0');
}

VULTRA_TEST(sdk_live_shared_entry) {
    VultraSdkLiveSharedResult result{};
    // Struct sizes and required pointers are validated before any GPU work.
    CHECK_EQ(vultra_sdk_replay_live_shared(nullptr, nullptr, nullptr, &result),
             -1);
    result.struct_size = sizeof(VultraSdkLiveSharedResult);
    CHECK_EQ(vultra_sdk_replay_live_shared(nullptr, nullptr, nullptr, &result),
             -1);
    CHECK_EQ(vultra_sdk_replay_live_shared("C:/capture", nullptr, nullptr,
                                           nullptr),
             -1);
    VultraSdkLiveSharedOptions options{};
    CHECK_EQ(vultra_sdk_replay_live_shared("C:/capture", nullptr, &options,
                                           &result),
             -1);
    CHECK(std::string(vultra_sdk_last_error()).find("struct_size") !=
          std::string::npos);
}

VULTRA_TEST(sdk_d3d9_shader_translation) {
    // ps_2_0: mov r0, c0; mov oC0, r0; end
    const std::vector<uint32_t> words = {
        0xFFFF0200u,
        (2u << 24) | 1u, 0x800F0000u, 0xA0E40000u,
        (2u << 24) | 1u, 0x800F0800u, 0x80E40000u,
        0x0000FFFFu};
    std::vector<uint8_t> bytecode(words.size() * sizeof(uint32_t));
    std::memcpy(bytecode.data(), words.data(), bytecode.size());
    VultraSdkShaderResult result{};
    result.struct_size = sizeof(VultraSdkShaderResult);
    // Measure first.
    CHECK_EQ(vultra_sdk_translate_d3d9_shader(bytecode.data(), bytecode.size(),
                                              1, nullptr, 0, &result),
             0);
    CHECK_EQ(result.success, 1);
    CHECK(result.spirv_bytes > 0);
    const uint32_t required = result.spirv_bytes;
    // Then copy the module with a truncated buffer.
    std::vector<uint8_t> spirv(required);
    char tiny[8] = {};
    CHECK_EQ(vultra_sdk_translate_d3d9_shader(bytecode.data(), bytecode.size(),
                                              1, reinterpret_cast<uint8_t*>(tiny),
                                              sizeof(tiny), &result),
             0);
    CHECK_EQ(result.spirv_bytes, required);
    CHECK_EQ(vultra_sdk_translate_d3d9_shader(bytecode.data(), bytecode.size(),
                                              1, spirv.data(), spirv.size(),
                                              &result),
             0);
    uint32_t magic = 0;
    std::memcpy(&magic, spirv.data(), sizeof(magic));
    CHECK_EQ(magic, 0x07230203u);
    // A malformed stream reports a translation failure rather than -1.
    const std::vector<uint8_t> garbage = {1, 2, 3, 4};
    CHECK_EQ(vultra_sdk_translate_d3d9_shader(garbage.data(), garbage.size(), 1,
                                              nullptr, 0, &result),
             0);
    CHECK_EQ(result.success, 0);
    CHECK(result.error[0] != '\0');
    // Null arguments are rejected.
    CHECK_EQ(vultra_sdk_translate_d3d9_shader(nullptr, 0, 1, nullptr, 0, &result),
             -1);
}

VULTRA_TEST(glsl_spirv_backend_boundary) {
    vultra::translate::GlslSpirvRequest request;
    request.source = "#version 450\nvoid main() { gl_Position = vec4(0.0); }\n";
    {
        const ScopedEnv backend("VULTRA_GLSL_SPIRV_BACKEND",
                                "C:/vultra-missing-glslc.exe");
        const auto missing = vultra::translate::TranslateGlslToSpirv(request);
        CHECK(!missing.success);
        CHECK_EQ(missing.outcome, std::string("unsupported-backend"));
        CHECK(missing.error.find("does not exist") != std::string::npos);
    }
    {
        const ScopedEnv backend("VULTRA_GLSL_SPIRV_BACKEND", "");
        request.source.clear();
        const auto empty = vultra::translate::TranslateGlslToSpirv(request);
        CHECK(!empty.success);
        CHECK_EQ(empty.outcome, std::string("invalid-input"));
    }
    CHECK(!vultra::translate::GlslSpirvBackendSearch().empty());
    // Opt-in real-backend translation when a glslc path is configured.
    const auto real = vultra::platform::GetEnv("VULTRA_GLSL_SPIRV_BACKEND");
    if (real && !real->empty() &&
        vultra::platform::FileExists(vultra::platform::WideFromUtf8(*real))) {
        request.source =
            "#version 450\nvoid main() { gl_Position = vec4(0.0); }\n";
        request.pixel_stage = false;
        const auto translated = vultra::translate::TranslateGlslToSpirv(request);
        CHECK(translated.success);
        CHECK(translated.spirv.size() >= 5 * sizeof(uint32_t));
    }
}

VULTRA_TEST(sdk_read_capture_pixels) {
    // Required argument and missing directory are rejected.
    CHECK_EQ(vultra_sdk_read_capture_pixels(nullptr, 0, nullptr, 0), -1);
    CHECK_EQ(vultra_sdk_read_capture_pixels("C:/vultra-nonexistent-capture", 0,
                                           nullptr, 0),
             -1);
    // A committed capture reads back its full RGBA target.
    const auto root = vultra::paths::ExecutableDir().parent_path().parent_path();
    const std::string capture = vultra::platform::Utf8FromWide(
        (root / "docs/benchmarks/2026-12-11-d3d9-capture/capture").wstring());
    const int required = vultra_sdk_read_capture_pixels(capture.c_str(), 0,
                                                       nullptr, 0);
    CHECK(required > 0);
    CHECK_EQ(required, 64 * 64 * 4);
    std::vector<uint8_t> pixels(static_cast<size_t>(required));
    CHECK_EQ(vultra_sdk_read_capture_pixels(capture.c_str(), 0, pixels.data(),
                                            pixels.size()),
             required);
    bool nonzero = false;
    for (const uint8_t byte : pixels) nonzero = nonzero || byte != 0;
    CHECK(nonzero);
    // A short buffer is filled but still reports the full size.
    std::vector<uint8_t> partial(16, 0);
    CHECK_EQ(vultra_sdk_read_capture_pixels(capture.c_str(), 0, partial.data(),
                                            partial.size()),
             required);
    // Target 3 does not exist in this capture.
    CHECK_EQ(vultra_sdk_read_capture_pixels(capture.c_str(), 3, nullptr, 0), -1);
}

VULTRA_TEST(captured_draw_accepts_non_indexed_strips) {
    namespace fs = std::filesystem;
    const auto directory =
        fs::temp_directory_path() /
        ("vultra-strip-gate-" + std::to_string(GetCurrentProcessId()) + "-" +
         vultra::paths::TimestampForFilename());
    std::error_code ec;
    fs::create_directories(directory, ec);
    CHECK(!ec);
    const std::string manifest =
        "draw_index=1 type=Draw vertex_count=3 start_vertex=0 stride=16 "
        "rtv_format=28 rtv_width=4 rtv_height=4 texture_ok=1 texture_format=28 "
        "texture_width=4 texture_height=4 sampler_ok=1 sampler_filter=20 "
        "address_u=1 address_v=1 address_w=1 write_mask=15 topology=5 "
        "ib_format=0 fill=3 blend=0 src_blend=2 dest_blend=1 blend_op=1 "
        "src_blend_alpha=2 dest_blend_alpha=1 blend_op_alpha=1 cull=1 "
        "depth=0 depth_write=0 depth_func=8 viewport=0,0,4x4 "
        "vs=0x0000000000000001 ps=0x0000000000000002";
    CHECK(vultra::platform::WriteTextFile(directory / "manifest.txt", manifest));
    const std::vector<uint8_t> vertex_bytes(64, 1);
    const std::vector<uint8_t> texture_bytes(64, 255);
    const std::vector<uint8_t> target_bytes(4 * 4 * 4, 0);
    std::ofstream(directory / "vb.bin", std::ios::binary)
        .write(reinterpret_cast<const char*>(vertex_bytes.data()),
               static_cast<std::streamsize>(vertex_bytes.size()));
    std::ofstream(directory / "texture.bin", std::ios::binary)
        .write(reinterpret_cast<const char*>(texture_bytes.data()),
               static_cast<std::streamsize>(texture_bytes.size()));
    std::ofstream(directory / "rtv_before.bin", std::ios::binary)
        .write(reinterpret_cast<const char*>(target_bytes.data()),
               static_cast<std::streamsize>(target_bytes.size()));
    std::ofstream(directory / "rtv_after.bin", std::ios::binary)
        .write(reinterpret_cast<const char*>(target_bytes.data()),
               static_cast<std::streamsize>(target_bytes.size()));
    const auto result =
        vultra::translate::RunCapturedDrawReplay(directory.string(), false);
    // Non-indexed triangle strips must get past the old type/topology gates.
    CHECK(result.error.find("only DrawIndexed") == std::string::npos);
    CHECK(result.error.find("triangle-list") == std::string::npos);
    fs::remove_all(directory, ec);
}

VULTRA_TEST(captured_draw_pixel_comparison) {
    const std::vector<uint8_t> reference = {1, 2, 3, 4, 10, 20, 30, 40};
    const auto same = vultra::translate::CompareCapturedDrawPixels(reference, reference);
    CHECK(same.exact);
    CHECK_EQ(same.max_delta, static_cast<uint32_t>(0));
    CHECK_EQ(same.mismatched_pixels, static_cast<uint32_t>(0));

    std::vector<uint8_t> changed = reference;
    changed[5] = 25;
    const auto one_pixel = vultra::translate::CompareCapturedDrawPixels(reference, changed);
    CHECK(!one_pixel.exact);
    CHECK_EQ(one_pixel.max_delta, static_cast<uint32_t>(5));
    CHECK_EQ(one_pixel.mismatched_pixels, static_cast<uint32_t>(1));

    std::vector<uint8_t> short_buffer(reference.begin(), reference.end() - 4);
    const auto size_mismatch =
        vultra::translate::CompareCapturedDrawPixels(reference, short_buffer);
    CHECK(!size_mismatch.exact);
    CHECK_EQ(size_mismatch.max_delta, static_cast<uint32_t>(255));
}

VULTRA_TEST(captured_draw_replay_report) {
    vultra::translate::CapturedDrawReplayResult result;
    result.success = true;
    result.outcome = "game-draw-replayed";
    result.capture_dir = "C:/capture";
    result.draw_index = 1;
    result.draw_type = "DrawIndexed";
    result.index_count = 6;
    result.start_index = 6;
    result.base_vertex = 768;
    result.width = 1920;
    result.height = 1080;
    result.rtv_samples = 1;
    result.viewport_x = 0.0f;
    result.viewport_y = 0.0f;
    result.viewport_width = 1920.0f;
    result.viewport_height = 1080.0f;
    result.format = "R8G8B8A8_UNORM";
    result.translator = "external-backend";
    result.backend_name = "dxbc_compiler.exe";
    result.backend_path = "C:\\tools\\dxbc_compiler.exe";
    result.shader_dir = "C:/shaders";
    result.validation_requested = true;
    result.validation_enabled = true;
    result.validation_clean = true;
    result.validation_error_count = 0;
    result.denorm_fallback = true;
    result.pixels_match = true;
    result.comparison_ran = true;
    result.rtv_changed = true;
    result.reference_checksum = 0x1234;
    result.rendered_checksum = 0x1234;
    result.perturb_texture = true;
    result.perturbation_detected = true;
    result.perturb_ubo = true;
    result.ubo_perturbation_detected = true;
    result.negative_control_detected = true;
    result.stencil_seeded = true;
    result.stencil_capture_changed = false;
    result.seeded_match = true;
    result.seeded_control_match = true;
    result.seeded_reference_checksum = 0x5678;
    result.seeded_rendered_checksum = 0x5678;
    result.stencil_read_mask = 0x12;
    result.stencil_write_mask = 0x12;
    result.stencil_reference = 16;
    result.stencil_read_only = 0;
    result.stencil_sample_mask = 0xFFFFFFFFu;
    result.stencil_topology = 4;
    result.stencil_scissor = 0;
    result.viewport_width = 1920.0f;
    result.depth_compare_ran = true;
    result.depth_match = true;
    result.depth_mismatched_samples = 0;
    result.depth_max_delta = 0.0f;
    result.depth_reference_checksum = 0x9abc;
    result.depth_rendered_checksum = 0x9abc;
    const auto json = vultra::translate::CapturedDrawReplayToJson(result, "build", "timestamp");
    const std::string text = vultra::json::Serialize(json, true);
    CHECK(text.find("vultra_translation_game_draw_replay") != std::string::npos);
    CHECK(text.find("\"max_delta\": 0") != std::string::npos);
    CHECK(text.find("\"index_count\": 6") != std::string::npos);
    CHECK(text.find("\"start_index\": 6") != std::string::npos);
    CHECK(text.find("\"base_vertex\": 768") != std::string::npos);
    CHECK(text.find("\"viewport_width\": 1920") != std::string::npos);
    CHECK(text.find("\"translator\": \"external-backend\"") != std::string::npos);
    CHECK(text.find("\"backend_name\": \"dxbc_compiler.exe\"") != std::string::npos);
    CHECK(text.find("\"validation_clean\": true") != std::string::npos);
    CHECK(text.find("\"denorm_flush_fallback\": true") != std::string::npos);
    CHECK(text.find("\"rtv_changed\": true") != std::string::npos);
    CHECK(text.find("\"perturbation_detected\": true") != std::string::npos);
    CHECK(text.find("\"ubo_perturbation_detected\": true") != std::string::npos);
    CHECK(text.find("\"negative_control_detected\": true") != std::string::npos);
    CHECK(text.find("\"stencil_seeded\": true") != std::string::npos);
    CHECK(text.find("\"stencil_capture_changed\": false") != std::string::npos);
    CHECK(text.find("\"seeded_match\": true") != std::string::npos);
    CHECK(text.find("\"seeded_control_match\": true") != std::string::npos);
    CHECK(text.find("\"stencil_read_mask\": 18") != std::string::npos);
    CHECK(text.find("\"stencil_reference\": 16") != std::string::npos);
    CHECK(text.find("\"stencil_read_only\": 0") != std::string::npos);
    CHECK(text.find("\"stencil_sample_mask\": 4294967295") != std::string::npos);
    CHECK(text.find("\"stencil_topology\": 4") != std::string::npos);
    CHECK(text.find("0x0000000000001234") != std::string::npos);
    CHECK(text.find("0x0000000000005678") != std::string::npos);
    CHECK(text.find("\"depth_compare_ran\": true") != std::string::npos);
    CHECK(text.find("\"depth_match\": true") != std::string::npos);
    CHECK(text.find("\"depth_mismatched_samples\": 0") != std::string::npos);
    CHECK(text.find("\"depth_max_delta\": 0") != std::string::npos);
    CHECK(text.find("0x0000000000009abc") != std::string::npos);
}

VULTRA_TEST(captured_draw_external_requires_inventory) {
    const auto result = vultra::translate::RunCapturedDrawReplay(
        "C:/nonexistent", true, false, false, false, -1, "", true);
    CHECK(!result.success);
    CHECK_EQ(result.outcome, std::string("setup-failed"));
    CHECK(result.validation_requested);
    CHECK(!result.validation_clean);
    CHECK(result.error.find("shader-dir") != std::string::npos);
}

VULTRA_TEST(captured_draw_depth_attachment_gate) {
    namespace fs = std::filesystem;
    const auto directory =
        fs::temp_directory_path() /
        ("vultra-depth-gate-" + std::to_string(GetCurrentProcessId()) + "-" +
         vultra::paths::TimestampForFilename());
    std::error_code ec;
    fs::create_directories(directory, ec);
    CHECK(!ec);
    const std::string prefix =
        "draw_index=1 type=DrawIndexed index_count=3 start_index=0 stride=16 "
        "rtv_format=28 rtv_width=4 rtv_height=4 texture_ok=1 texture_format=28 "
        "texture_width=4 texture_height=4 sampler_ok=1 sampler_filter=20 "
        "address_u=1 address_v=1 address_w=1 write_mask=15 topology=4 "
        "ib_format=57 fill=3 vs=0x0000000000000001 ps=0x0000000000000002 ";
    const auto run = [&](const std::string& manifest) {
        CHECK(vultra::platform::WriteTextFile(directory / "manifest.txt", manifest));
        return vultra::translate::RunCapturedDrawReplay(
            directory.string(), false, false, false, false, -1, "", false);
    };
    // A real depth test without a captured attachment must fail closed.
    auto result = run(prefix + "depth=1 depth_write=0 depth_func=7");
    CHECK_EQ(result.outcome, std::string("unsupported-capture"));
    CHECK(result.error.find("no captured depth attachment") != std::string::npos);
    // An older ALWAYS/no-write depth test is a no-op and may proceed; the
    // missing viewport proves the depth gate accepted it.
    result = run(prefix + "depth=1 depth_write=0 depth_func=8");
    CHECK_EQ(result.outcome, std::string("unsupported-capture"));
    CHECK(result.error.find("viewport") != std::string::npos);
    fs::remove_all(directory, ec);
}

VULTRA_TEST(captured_draw_rejects_unsupported_render_state) {
    namespace fs = std::filesystem;
    const auto directory =
        fs::temp_directory_path() /
        ("vultra-state-gate-" + std::to_string(GetCurrentProcessId()) + "-" +
         vultra::paths::TimestampForFilename());
    std::error_code ec;
    fs::create_directories(directory, ec);
    CHECK(!ec);
    const std::string prefix =
        "draw_index=1 type=DrawIndexed index_count=3 start_index=0 stride=16 "
        "rtv_format=28 rtv_width=4 rtv_height=4 texture_ok=1 texture_format=28 "
        "texture_width=4 texture_height=4 sampler_ok=1 sampler_filter=20 "
        "address_u=1 address_v=1 address_w=1 write_mask=15 topology=4 "
        "ib_format=57 fill=3 viewport=0,0,4x4 "
        "blend=0 src_blend=2 dest_blend=1 blend_op=1 "
        "src_blend_alpha=2 dest_blend_alpha=1 blend_op_alpha=1 cull=1 "
        "depth=1 depth_write=0 depth_func=8 "
        "vs=0x0000000000000001 ps=0x0000000000000002 ";
    const auto run = [&](const std::string& manifest) {
        CHECK(vultra::platform::WriteTextFile(directory / "manifest.txt", manifest));
        return vultra::translate::RunCapturedDrawReplay(
            directory.string(), false, false, false, false, -1, "", false);
    };
    const auto expect = [&](const std::string& extra, const char* text) {
        const auto result = run(prefix + extra);
        CHECK_EQ(result.outcome, std::string("unsupported-capture"));
        CHECK(result.error.find(text) != std::string::npos);
    };
    expect("rtv_count=2", "disagrees with the captured render-target slots");
    expect("rtv_count=5", "one to four render targets");
    expect("independent_blend=1 rtv_count=3 rtv1_ok=1 rtv2_ok=1",
           "independent blend state for targets 2-3");
    expect("sample_mask=0", "sample-mask");
    expect("scissor=1", "scissor-enabled");
    expect("depth_bias=1", "depth-bias");
    expect("depth_read_only=1", "depth read-only");
    expect("rtv_samples=2", "multisampled");
    fs::remove_all(directory, ec);
}

VULTRA_TEST(captured_frame_temporal_metrics) {
    std::vector<uint32_t> a(16, 0x11223344u);
    std::vector<uint32_t> b = a;
    auto metrics = vultra::bench::AnalyzeCapturedFrames({a, b}, 25, 192);
    CHECK(metrics.compatible);
    CHECK_EQ(metrics.max_changed_pixels, static_cast<uint32_t>(0));

    b[0] = 0x11223345u;
    metrics = vultra::bench::AnalyzeCapturedFrames({a, b}, 25, 192);
    CHECK(metrics.compatible);
    CHECK_EQ(metrics.max_changed_pixels, static_cast<uint32_t>(1));
    CHECK_EQ(metrics.max_delta, static_cast<uint32_t>(1));

    std::vector<uint32_t> cut = a;
    for (size_t i = 0; i < 8; ++i) cut[i] = 0xFFFFFFFFu;
    metrics = vultra::bench::AnalyzeCapturedFrames({a, cut}, 25, 192);
    CHECK(!metrics.compatible);
    CHECK(metrics.max_changed_fraction >= 0.5);

    std::vector<uint32_t> black(16, 0);
    std::vector<uint32_t> white = black;
    white[0] = 0xFFFFFFFFu;
    metrics = vultra::bench::AnalyzeCapturedFrames({black, white}, 25, 192);
    CHECK(!metrics.compatible);
    CHECK_EQ(metrics.max_delta, static_cast<uint32_t>(255));
}

VULTRA_TEST(captured_frame_sequence_load) {
    namespace fs = std::filesystem;
    const auto directory =
        fs::temp_directory_path() /
        ("vultra-captured-frames-" + std::to_string(GetCurrentProcessId()) + "-" +
         vultra::paths::TimestampForFilename());
    std::error_code ec;
    fs::remove_all(directory, ec);
    fs::create_directories(directory, ec);
    CHECK(!ec);
    const auto write_frame = [&](const char* name, uint32_t value) {
        std::ofstream out(directory / name, std::ios::binary);
        for (int i = 0; i < 16; ++i) {
            out.write(reinterpret_cast<const char*>(&value), sizeof(value));
        }
        CHECK(out.good());
    };
    const auto checksum_of = [](uint32_t value) {
        std::vector<uint8_t> bytes(64);
        for (int i = 0; i < 16; ++i) {
            std::memcpy(bytes.data() + i * 4, &value, sizeof(value));
        }
        return vultra::checksum::Fnv1a64(bytes.data(), bytes.size());
    };
    const uint64_t c0 = checksum_of(0x11223344u);
    const uint64_t c1 = checksum_of(0x11223345u);
    write_frame("frame_0000.bin", 0x11223344u);
    write_frame("frame_0001.bin", 0x11223345u);
    char manifest[512] = {};
    std::snprintf(manifest, sizeof(manifest),
                  "frame=0 width=4 height=4 format=28 checksum=0x%016llx "
                  "file=frame_0000.bin\n"
                  "frame=1 width=4 height=4 format=28 checksum=0x%016llx "
                  "file=frame_0001.bin\n",
                  static_cast<unsigned long long>(c0),
                  static_cast<unsigned long long>(c1));
    CHECK(vultra::platform::WriteTextFile(directory / "manifest.txt", manifest));
    std::string error;
    const auto sequence = vultra::bench::LoadCapturedFrameSequence(
        directory.string(), 0, &error);
    CHECK(sequence.frames.size() == 2);
    CHECK_EQ(sequence.width, static_cast<uint32_t>(4));
    CHECK_EQ(sequence.height, static_cast<uint32_t>(4));
    CHECK_EQ(sequence.frames[0][0], static_cast<uint32_t>(0x11223344));
    CHECK_EQ(sequence.frames[1][0], static_cast<uint32_t>(0x11223345));

    const uint64_t c_bgra = checksum_of(0x40102030u);
    write_frame("frame_0000.bin", 0x40102030u);
    std::snprintf(manifest, sizeof(manifest),
                  "frame=0 width=4 height=4 format=87 checksum=0x%016llx "
                  "file=frame_0000.bin\n",
                  static_cast<unsigned long long>(c_bgra));
    CHECK(vultra::platform::WriteTextFile(directory / "manifest.txt", manifest));
    const auto bgra = vultra::bench::LoadCapturedFrameSequence(
        directory.string(), 0, &error);
    CHECK(bgra.frames.size() == 1);
    // BGRA bytes 30 20 10 40 become RGBA bytes 10 20 30 40.
    CHECK_EQ(bgra.frames[0][0], static_cast<uint32_t>(0x40302010));

    std::snprintf(manifest, sizeof(manifest),
                  "frame=0 width=4 height=2 format=28 checksum=0x%016llx "
                  "file=frame_0000.bin\n",
                  static_cast<unsigned long long>(c_bgra));
    CHECK(vultra::platform::WriteTextFile(directory / "manifest.txt", manifest));
    const auto bad_size = vultra::bench::LoadCapturedFrameSequence(
        directory.string(), 0, &error);
    CHECK(bad_size.frames.empty());
    CHECK(error.find("does not match") != std::string::npos);

    write_frame("frame_0002.bin", 0x11223346u);
    std::snprintf(manifest, sizeof(manifest),
                  "frame=0 width=4 height=4 format=28 checksum=0x%016llx "
                  "file=frame_0000.bin\n"
                  "frame=2 width=4 height=4 format=28 checksum=0x%016llx "
                  "file=frame_0002.bin\n",
                  static_cast<unsigned long long>(c_bgra),
                  static_cast<unsigned long long>(checksum_of(0x11223346u)));
    CHECK(vultra::platform::WriteTextFile(directory / "manifest.txt", manifest));
    const auto noncontiguous = vultra::bench::LoadCapturedFrameSequence(
        directory.string(), 0, &error);
    CHECK(noncontiguous.frames.empty());
    CHECK(error.find("not contiguous") != std::string::npos);

    std::snprintf(manifest, sizeof(manifest),
                  "frame=0 width=4 height=4 format=28 checksum=0x%016llx "
                  "file=frame_0000.bin\n",
                  static_cast<unsigned long long>(c_bgra + 1));
    CHECK(vultra::platform::WriteTextFile(directory / "manifest.txt", manifest));
    const auto bad_checksum = vultra::bench::LoadCapturedFrameSequence(
        directory.string(), 0, &error);
    CHECK(bad_checksum.frames.empty());
    CHECK(error.find("checksum mismatch") != std::string::npos);

    std::snprintf(manifest, sizeof(manifest),
                  "frame=0 width=4 height=4 format=28 checksum=0x%016llx "
                  "file=other.bin\n",
                  static_cast<unsigned long long>(c_bgra));
    CHECK(vultra::platform::WriteTextFile(directory / "manifest.txt", manifest));
    const auto bad_name = vultra::bench::LoadCapturedFrameSequence(
        directory.string(), 0, &error);
    CHECK(bad_name.frames.empty());
    CHECK(error.find("does not match its index") != std::string::npos);

    std::snprintf(manifest, sizeof(manifest),
                  "frame=0 width=4 height=4 format=28 checksum=0x0 "
                  "file=frame_0000.bin\n");
    CHECK(vultra::platform::WriteTextFile(directory / "manifest.txt", manifest));
    const auto missing_checksum = vultra::bench::LoadCapturedFrameSequence(
        directory.string(), 0, &error);
    CHECK(missing_checksum.frames.empty());
    CHECK(error.find("missing a checksum") != std::string::npos);

    // A failure after frame 0 must not leak the partially loaded sequence.
    std::snprintf(manifest, sizeof(manifest),
                  "frame=0 width=4 height=4 format=28 checksum=0x%016llx "
                  "file=frame_0000.bin\n"
                  "frame=1 width=4 height=4 format=28 checksum=0x%016llx "
                  "file=frame_0001.bin\n",
                  static_cast<unsigned long long>(c_bgra),
                  static_cast<unsigned long long>(c1 + 1));
    CHECK(vultra::platform::WriteTextFile(directory / "manifest.txt", manifest));
    const auto partial = vultra::bench::LoadCapturedFrameSequence(
        directory.string(), 0, &error);
    CHECK(partial.frames.empty());
    CHECK(partial.checksums.empty());
    CHECK(error.find("checksum mismatch") != std::string::npos);

    CHECK(vultra::platform::WriteTextFile(directory / "manifest.txt",
                                          "not a manifest line\n"));
    const auto malformed = vultra::bench::LoadCapturedFrameSequence(
        directory.string(), 0, &error);
    CHECK(malformed.frames.empty());
    CHECK(error.find("malformed") != std::string::npos);
    fs::remove_all(directory, ec);
}

VULTRA_TEST(afr_frame_assignment) {
    CHECK_EQ(vultra::bench::AfrFrameGpu(0, 2), static_cast<uint32_t>(0));
    CHECK_EQ(vultra::bench::AfrFrameGpu(1, 2), static_cast<uint32_t>(1));
    CHECK_EQ(vultra::bench::AfrFrameGpu(2, 2), static_cast<uint32_t>(0));
    CHECK_EQ(vultra::bench::AfrFrameGpu(5, 3), static_cast<uint32_t>(2));
    CHECK_EQ(vultra::bench::AfrFrameGpu(5, 0), static_cast<uint32_t>(0));
    CHECK(vultra::bench::AfrFrameSeed(0x1337u, 0) !=
          vultra::bench::AfrFrameSeed(0x1337u, 1));
    CHECK_EQ(vultra::bench::AfrFrameSeed(0x1337u, 0),
             static_cast<uint32_t>(0x1337));
}

VULTRA_TEST(captured_draw_gate_policy) {
    vultra::translate::CapturedDrawReplayResult result;
    result.validation_requested = true;
    result.validation_enabled = true;
    result.pipeline_created = true;
    result.render_ok = true;
    result.comparison_ran = true;
    result.pixels_match = true;
    result.rtv_changed = true;
    auto gate = vultra::translate::CheckCapturedDrawReplayGate(result);
    CHECK(gate.passed);
    CHECK(gate.reason.find("exact") != std::string::npos);

    result.rtv_changed = false;
    gate = vultra::translate::CheckCapturedDrawReplayGate(result);
    CHECK(!gate.passed);
    CHECK(gate.reason.find("identical") != std::string::npos);
    result.rtv_changed = true;

    result.validation_error_count = 1;
    gate = vultra::translate::CheckCapturedDrawReplayGate(result);
    CHECK(!gate.passed);
    CHECK(gate.reason.find("validation") != std::string::npos);
    result.validation_error_count = 0;

    result.pixels_match = false;
    result.mismatched_pixels = 7;
    gate = vultra::translate::CheckCapturedDrawReplayGate(result);
    CHECK(!gate.passed);
    CHECK(gate.reason.find("mismatch") != std::string::npos);

    result.pixels_match = true;
    result.mismatched_pixels = 0;
    result.validation_enabled = false;
    gate = vultra::translate::CheckCapturedDrawReplayGate(result);
    CHECK(!gate.passed);
    CHECK(gate.reason.find("not enabled") != std::string::npos);
}

VULTRA_TEST(stencil_replay_gate_policy) {
    vultra::translate::CapturedDrawReplayResult result;
    result.validation_requested = true;
    result.validation_enabled = true;
    result.pipeline_created = true;
    result.render_ok = true;
    result.comparison_ran = true;
    result.pixels_match = true;

    // A static capture without the seeded probe must fail closed.
    result.stencil_capture_changed = false;
    auto gate = vultra::translate::CheckCapturedStencilReplayGate(result);
    CHECK(!gate.passed);
    CHECK(gate.reason.find("identical") != std::string::npos);

    // An unseeded exact replay of a changing capture passes.
    result.stencil_capture_changed = true;
    gate = vultra::translate::CheckCapturedStencilReplayGate(result);
    CHECK(gate.passed);
    CHECK(gate.reason.find("exact") != std::string::npos);

    // The seeded probe cannot pass on the exact captured pass alone.
    result.stencil_seeded = true;
    result.pixels_match = false;
    result.mismatched_pixels = 1;
    result.max_delta = 1;
    gate = vultra::translate::CheckCapturedStencilReplayGate(result);
    CHECK(!gate.passed);
    CHECK(gate.reason.find("captured stencil mismatch") != std::string::npos);
    result.pixels_match = true;
    result.mismatched_pixels = 0;
    result.max_delta = 0;
    result.seeded_match = false;
    result.seeded_mismatched_pixels = 7;
    result.seeded_max_delta = 1;
    gate = vultra::translate::CheckCapturedStencilReplayGate(result);
    CHECK(!gate.passed);
    CHECK(gate.reason.find("seeded stencil mismatch") != std::string::npos);

    result.seeded_match = true;
    result.seeded_mismatched_pixels = 0;
    result.seeded_max_delta = 0;
    result.seeded_control_match = false;
    gate = vultra::translate::CheckCapturedStencilReplayGate(result);
    CHECK(!gate.passed);
    CHECK(gate.reason.find("NEVER") != std::string::npos);

    result.seeded_control_match = true;
    gate = vultra::translate::CheckCapturedStencilReplayGate(result);
    CHECK(gate.passed);
    CHECK(gate.reason.find("seeded") != std::string::npos);

    result.validation_error_count = 1;
    gate = vultra::translate::CheckCapturedStencilReplayGate(result);
    CHECK(!gate.passed);
    CHECK(gate.reason.find("validation") != std::string::npos);

    result.validation_error_count = 0;
    result.outcome = "unsupported-capture";
    result.error = "stencil capture did not change the stencil buffer";
    gate = vultra::translate::CheckCapturedStencilReplayGate(result);
    CHECK(!gate.passed);
    CHECK(gate.reason.find("did not change") != std::string::npos);
}

VULTRA_TEST(seeded_stencil_bands) {
    std::vector<uint8_t> seed;
    std::vector<uint8_t> expected;
    CHECK(vultra::translate::BuildSeededStencilBands(
        1920, 1200, 0x12, 0x12, 16, 0.0f, 0.0f, 1920.0f, 1200.0f, &seed,
        &expected));
    CHECK_EQ(seed.size(), static_cast<size_t>(1920u * 1200u));
    CHECK_EQ(expected.size(), seed.size());
    const auto at = [](const std::vector<uint8_t>& data, uint32_t x, uint32_t y) {
        return data[static_cast<size_t>(y) * 1920 + x];
    };
    CHECK_EQ(at(seed, 100, 600), static_cast<uint8_t>(16));
    CHECK_EQ(at(seed, 800, 600), static_cast<uint8_t>(17));
    CHECK_EQ(at(seed, 1800, 600), static_cast<uint8_t>(1));
    CHECK_EQ(at(expected, 100, 600), static_cast<uint8_t>(0));
    CHECK_EQ(at(expected, 800, 600), static_cast<uint8_t>(1));
    CHECK_EQ(at(expected, 1800, 600), static_cast<uint8_t>(1));

    // A read mask that includes bit 0 makes 17 fail the EQUAL test.
    CHECK(vultra::translate::BuildSeededStencilBands(
        1920, 1200, 0x13, 0x12, 16, 0.0f, 0.0f, 1920.0f, 1200.0f, &seed,
        &expected));
    CHECK_EQ(at(expected, 800, 600), static_cast<uint8_t>(17));

    // Pixels outside the viewport keep the seed value.
    CHECK(vultra::translate::BuildSeededStencilBands(
        1920, 1200, 0x12, 0x12, 16, 0.0f, 0.0f, 640.0f, 1200.0f, &seed,
        &expected));
    CHECK_EQ(at(expected, 100, 600), static_cast<uint8_t>(0));
    CHECK_EQ(at(expected, 800, 600), static_cast<uint8_t>(17));

    CHECK(!vultra::translate::BuildSeededStencilBands(
        0, 1200, 0x12, 0x12, 16, 0.0f, 0.0f, 1920.0f, 1200.0f, &seed,
        &expected));
    CHECK(!vultra::translate::BuildSeededStencilBands(
        1920, 1200, 0x12, 0x12, 16, 0.0f, 0.0f, 20000.0f, 1200.0f, &seed,
        &expected));
}

VULTRA_TEST(stencil_replay_rejects_unsupported_capture) {
    namespace fs = std::filesystem;
    const auto directory =
        fs::temp_directory_path() /
        ("vultra-stencil-reject-" + std::to_string(GetCurrentProcessId()) + "-" +
         vultra::paths::TimestampForFilename());
    std::error_code ec;
    fs::remove_all(directory, ec);
    fs::create_directories(directory, ec);
    CHECK(!ec);
    const std::string manifest =
        "draw_index=1 type=Draw index_count=0 start_index=0 base_vertex=0 "
        "vertex_count=3 start_vertex=0 stride=0 vb_offset=0 vb_bytes=0 "
        "ib_format=0 ib_offset=0 ib_bytes=0 input_elements=0 "
        "viewport=0,0,1920x1200 topology=4 rtv_format=0 rtv_width=0 rtv_height=0 "
        "rtv_samples=0 rtv_ok=0 blend=0 write_mask=15 src_blend=2 dest_blend=1 "
        "blend_op=1 src_blend_alpha=2 dest_blend_alpha=1 blend_op_alpha=1 "
        "blend_factor=1.000,1.000,1.000,1.000 depth=1 depth_write=0 depth_func=8 "
        "dsv_ok=1 depth_format=20 depth_width=1920 depth_height=1200 depth_samples=1 "
        "depth_read_only=0 depth_mip_slice=0 stencil=1 stencil_read=18 "
        "stencil_write=18 stencil_ref=16 stencil_read_only=0 "
        "sample_mask=4294967295 front_func=3 front_pass=2 front_fail=1 "
        "front_zfail=1 back_func=3 back_pass=2 back_fail=1 back_zfail=1 fill=3 "
        "cull=1 front_ccw=1 depth_bias=0 slope_bias=-0.000000 bias_clamp=0.000000 "
        "scissor=0 texture_ok=0 texture_format=0 texture_width=0 texture_height=0 "
        "texture_mips=0 texture_srv_most=0 texture_srv_mips=0 sampler_ok=1 "
        "sampler_filter=20 address_u=3 address_v=3 address_w=3 max_aniso=0 "
        "min_lod=0.000 max_lod=0.000 vs=0x98109168e808bc85 "
        "ps=0x6d792fb83abb726c\n";
    {
        std::vector<char> zeros(static_cast<size_t>(1920) * 1200 * 8, 0);
        std::ofstream before(directory / "depth_before.bin", std::ios::binary);
        before.write(zeros.data(), static_cast<std::streamsize>(zeros.size()));
        std::ofstream after(directory / "depth_after.bin", std::ios::binary);
        after.write(zeros.data(), static_cast<std::streamsize>(zeros.size()));
        CHECK(before.good());
        CHECK(after.good());
    }
    CHECK(vultra::platform::WriteTextFile(directory / "rtv_probe.txt",
                                          "no_render_target\n"));
    const auto write_case = [&](const std::string& text) {
        CHECK(vultra::platform::WriteTextFile(directory / "manifest.txt", text));
    };
    const auto replace = [](std::string text, const std::string& from,
                            const std::string& to) {
        const auto position = text.find(from);
        CHECK(position != std::string::npos);
        if (position != std::string::npos) {
            text.replace(position, from.size(), to);
        }
        return text;
    };
    const auto run = [&](const std::string& text, const std::string& expected) {
        write_case(text);
        const auto result = vultra::translate::RunCapturedStencilClearReplay(
            directory.string(), false, false, -1, true);
        CHECK(result.outcome == "unsupported-capture");
        CHECK(result.error.find(expected) != std::string::npos);
    };
    run(replace(manifest, "topology=4", "topology=5"),
        "triangle-list topology");
    run(replace(manifest, "scissor=0", "scissor=1"), "scissor disabled");
    run(replace(manifest, "viewport=0,0,1920x1200", "viewport=0,0,100x100"),
        "full-target viewport");
    run(replace(manifest, "viewport=0,0,1920x1200", "viewport=0,0,99999x2"),
        "out-of-range viewport");
    run(replace(manifest, "vs=0x98109168e808bc85", "vs=0x1111111111111111"),
        "Lethal Company VS/PS");
    run(replace(manifest, "stencil_read=18", "stencil_read=19"),
        "read/write mask 0x12");
    run(replace(manifest, "stencil_ref=16", "stencil_ref=15"),
        "reference 16");
    run(replace(manifest, "stencil_read_only=0", "stencil_read_only=1"),
        "writable stencil");
    run(replace(manifest, "sample_mask=4294967295", "sample_mask=0"),
        "full sample mask");
    run(replace(replace(manifest, "depth_width=1920", "depth_width=2"),
                "depth_height=1200", "depth_height=2"),
        "1920x1200 target");
    write_case(manifest);
    CHECK(vultra::platform::WriteTextFile(
        directory / "rtv_probe.txt",
        "texture_format=28 rtv_format=28 width=1920 height=1200 samples=1 "
        "bind=0x20 misc=0x0\n"));
    const auto supported_rtv = vultra::translate::RunCapturedStencilClearReplay(
        directory.string(), false, false, -1, true);
    CHECK(supported_rtv.outcome == "unsupported-capture");
    CHECK(supported_rtv.error.find("no color render target") !=
          std::string::npos);
    fs::remove_all(directory, ec);
}

VULTRA_TEST(mrt_replay_gate_policy) {
    vultra::translate::CapturedDrawReplayResult result;
    result.validation_requested = true;
    result.validation_enabled = true;
    result.pipeline_created = true;
    result.render_ok = true;
    result.comparison_ran = true;
    result.mrt_rtv0_changed = true;
    result.mrt_rtv1_changed = true;
    result.mrt_match0 = true;
    result.mrt_match1 = true;
    auto gate = vultra::translate::CheckCapturedMrtReplayGate(result);
    CHECK(gate.passed);
    CHECK(gate.reason.find("both MRT targets exact") != std::string::npos);

    result.mrt_match1 = false;
    result.mrt_mismatched1 = 5;
    result.mrt_max_delta1 = 2;
    gate = vultra::translate::CheckCapturedMrtReplayGate(result);
    CHECK(!gate.passed);
    CHECK(gate.reason.find("target1") != std::string::npos);
    result.mrt_match1 = true;
    result.mrt_mismatched1 = 0;
    result.mrt_max_delta1 = 0;

    result.mrt_rtv1_changed = false;
    gate = vultra::translate::CheckCapturedMrtReplayGate(result);
    CHECK(!gate.passed);
    CHECK(gate.reason.find("did not change") != std::string::npos);
    result.mrt_rtv1_changed = true;

    result.validation_error_count = 1;
    gate = vultra::translate::CheckCapturedMrtReplayGate(result);
    CHECK(!gate.passed);
    CHECK(gate.reason.find("validation") != std::string::npos);
    result.validation_error_count = 0;

    result.outcome = "unsupported-capture";
    result.error = "MRT replay requires four RTV before/after files";
    gate = vultra::translate::CheckCapturedMrtReplayGate(result);
    CHECK(!gate.passed);
    CHECK(gate.reason.find("four RTV") != std::string::npos);
}

VULTRA_TEST(mrt_multi_target_gate_policy) {
    vultra::translate::CapturedDrawReplayResult result;
    result.validation_requested = true;
    result.validation_enabled = true;
    result.pipeline_created = true;
    result.render_ok = true;
    result.comparison_ran = true;
    result.mrt_slot_count = 3;
    result.mrt_slot_changed = {true, true, true};
    result.mrt_slot_match = {true, true, true};
    result.mrt_slot_mismatched = {0, 0, 0};
    result.mrt_slot_max_delta = {0, 0, 0};
    auto gate = vultra::translate::CheckCapturedMrtReplayGate(result);
    CHECK(gate.passed);
    CHECK(gate.reason.find("3 MRT targets exact") != std::string::npos);

    result.mrt_slot_match[2] = false;
    result.mrt_slot_mismatched[2] = 7;
    result.mrt_slot_max_delta[2] = 3;
    gate = vultra::translate::CheckCapturedMrtReplayGate(result);
    CHECK(!gate.passed);
    CHECK(gate.reason.find("target2") != std::string::npos);
    result.mrt_slot_match[2] = true;
    result.mrt_slot_mismatched[2] = 0;
    result.mrt_slot_max_delta[2] = 0;

    result.mrt_slot_changed[1] = false;
    gate = vultra::translate::CheckCapturedMrtReplayGate(result);
    CHECK(!gate.passed);
    CHECK(gate.reason.find("did not change") != std::string::npos);

    auto incomplete = result;
    incomplete.mrt_slot_changed[1] = true;
    incomplete.mrt_slot_match.resize(2);
    gate = vultra::translate::CheckCapturedMrtReplayGate(incomplete);
    CHECK(!gate.passed);
    CHECK(gate.reason.find("incomplete MRT slot results") != std::string::npos);
}

VULTRA_TEST(mrt_multi_target_report_shape) {
    vultra::translate::CapturedDrawReplayResult result;
    result.success = true;
    result.outcome = "mrt-replayed";
    result.mrt_slot_count = 4;
    result.mrt_slot_changed = {true, true, true, true};
    result.mrt_slot_match = {true, true, true, true};
    result.mrt_slot_mismatched = {0, 0, 0, 0};
    result.mrt_slot_max_delta = {0, 0, 0, 0};
    result.mrt_slot_reference = {1, 2, 3, 4};
    result.mrt_slot_rendered = {1, 2, 3, 4};
    const auto json = vultra::translate::CapturedDrawReplayToJson(
        result, "test build", "2026-01-01T00:00:00Z");
    const auto text = vultra::json::Serialize(json, true);
    std::string error;
    const auto parsed = vultra::json::Parse(text, &error);
    CHECK(parsed.has_value());
    CHECK_EQ(parsed->Find("mrt_slot_count")->AsUInt32(), 4u);
    const auto* slots = parsed->Find("mrt_slots");
    CHECK(slots != nullptr && slots->IsArray());
    if (slots != nullptr && slots->IsArray()) {
        CHECK_EQ(slots->AsArray().size(), 4u);
        CHECK_EQ(slots->At(2)->Find("index")->AsUInt32(), 2u);
        CHECK(slots->At(2)->Find("match")->AsBool());
        CHECK_EQ(slots->At(3)->Find("reference")->AsString(),
                 std::string("0x0000000000000004"));
    }
}

VULTRA_TEST(mrt_replay_rejects_unsupported_capture) {
    namespace fs = std::filesystem;
    const auto directory =
        fs::temp_directory_path() /
        ("vultra-mrt-reject-" + std::to_string(GetCurrentProcessId()) + "-" +
         vultra::paths::TimestampForFilename());
    std::error_code ec;
    fs::remove_all(directory, ec);
    fs::create_directories(directory, ec);
    CHECK(!ec);
    const std::string manifest =
        "draw_index=0 type=Draw index_count=0 start_index=0 base_vertex=0 "
        "vertex_count=3 start_vertex=0 stride=0 vb_offset=0 vb_bytes=0 "
        "ib_format=0 ib_offset=0 ib_bytes=0 input_elements=0 "
        "viewport=0,0,640x360 topology=4 rtv_format=28 rtv_width=640 "
        "rtv_height=360 rtv_samples=1 rtv_ok=1 rtv_count=2 rtv1_format=28 "
        "rtv1_width=640 rtv1_height=360 rtv1_samples=1 rtv1_ok=1 blend=0 "
        "write_mask=15 src_blend=2 dest_blend=1 blend_op=1 src_blend_alpha=2 "
        "dest_blend_alpha=1 blend_op_alpha=1 independent_blend=0 blend1=0 "
        "write_mask1=15 src_blend1=2 dest_blend1=1 blend_op1=1 src_blend_alpha1=2 "
        "dest_blend_alpha1=1 blend_op_alpha1=1 "
        "blend_factor=1.000,1.000,1.000,1.000 depth=0 depth_write=0 "
        "depth_func=8 dsv_ok=0 depth_format=0 depth_width=0 depth_height=0 "
        "depth_samples=0 depth_read_only=0 depth_mip_slice=0 stencil=0 "
        "stencil_read=255 stencil_write=255 stencil_ref=0 stencil_read_only=0 "
        "sample_mask=4294967295 front_func=8 front_pass=1 front_fail=1 "
        "front_zfail=1 back_func=8 back_pass=1 back_fail=1 back_zfail=1 fill=3 "
        "cull=1 front_ccw=0 depth_bias=0 slope_bias=0.000000 bias_clamp=0.000000 "
        "scissor=0 texture_ok=0 texture_format=0 texture_width=0 "
        "texture_height=0 texture_mips=0 texture_srv_most=0 texture_srv_mips=0 "
        "sampler_ok=0 sampler_filter=0 address_u=3 address_v=3 address_w=3 "
        "max_aniso=1 min_lod=0.000 max_lod=0.000 vs=0xc24cda9fb6e606e2 "
        "ps=0xa8a7d9a6f76dc561\n";
    const size_t target_bytes = static_cast<size_t>(640) * 360 * 4;
    const auto write_bytes = [&](const char* name, uint8_t value) {
        std::vector<char> bytes(target_bytes, static_cast<char>(value));
        std::ofstream output(directory / name, std::ios::binary);
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        CHECK(output.good());
    };
    CHECK(vultra::platform::WriteTextFile(
        directory / "rtv_probe.txt",
        "texture_format=28 rtv_format=28 width=640 height=360 samples=1 "
        "bind=0x28 misc=0x0\n"));
    CHECK(vultra::platform::WriteTextFile(
        directory / "rtv1_probe.txt",
        "texture_format=28 rtv_format=28 width=640 height=360 samples=1 "
        "bind=0x28 misc=0x0\n"));
    write_bytes("rtv_before.bin", 0x00);
    write_bytes("rtv_after.bin", 0xff);
    write_bytes("rtv1_before.bin", 0x00);
    write_bytes("rtv1_after.bin", 0x7f);
    const auto replace = [](std::string text, const std::string& from,
                            const std::string& to) {
        const auto position = text.find(from);
        CHECK(position != std::string::npos);
        if (position != std::string::npos) {
            text.replace(position, from.size(), to);
        }
        return text;
    };
    const auto run = [&](const std::string& text, const std::string& expected) {
        CHECK(vultra::platform::WriteTextFile(directory / "manifest.txt", text));
        const auto result = vultra::translate::RunCapturedMrtReplay(
            directory.string(), false, false, -1);
        CHECK(result.outcome == "unsupported-capture");
        CHECK(result.error.find(expected) != std::string::npos);
    };
    run(replace(manifest, "rtv_count=2", "rtv_count=1"),
        "two to four render targets");
    run(replace(manifest, "rtv1_format=28", "rtv1_format=29"),
        "single-sample RGBA8 targets");
    run(replace(manifest, "rtv1_width=640", "rtv1_width=320"),
        "single-sample RGBA8 targets");
    run(replace(manifest, "rtv1_ok=1", "rtv1_ok=0"),
        "single-sample RGBA8 targets");
    run(replace(manifest, "write_mask1=15", "write_mask1=0"),
        "two-to-four-target Draw");
    run(replace(manifest, "vs=0xc24cda9fb6e606e2", "vs=0x1111111111111111"),
        "synthetic probe vertex shader");
    run(replace(manifest, "scissor=0", "scissor=1"),
        "two-to-four-target Draw");
    run(replace(manifest, "sample_mask=4294967295", "sample_mask=0"),
        "two-to-four-target Draw");
    run(replace(manifest, "fill=3", "fill=1"),
        "two-to-four-target Draw");
    run(replace(manifest, "cull=1", "cull=3"),
        "two-to-four-target Draw");
    run(replace(manifest, "independent_blend=0", "independent_blend=1"),
        "two-to-four-target Draw");
    CHECK(vultra::platform::WriteTextFile(directory / "manifest.txt", manifest));
    fs::remove(directory / "rtv1_after.bin", ec);
    auto result = vultra::translate::RunCapturedMrtReplay(directory.string(),
                                                          false, false, -1);
    CHECK(result.outcome == "unsupported-capture");
    CHECK(result.error.find("before/after files for every slot") != std::string::npos);
    write_bytes("rtv1_after.bin", 0x7f);
    std::filesystem::copy_file(directory / "rtv1_before.bin",
                               directory / "rtv1_after.bin",
                               fs::copy_options::overwrite_existing, ec);
    CHECK(!ec);
    result = vultra::translate::RunCapturedMrtReplay(directory.string(), false,
                                                     false, -1);
    CHECK(result.outcome == "unsupported-capture");
    CHECK(result.error.find("did not change every target") != std::string::npos);
    write_bytes("rtv1_after.bin", 0x7f);
    std::filesystem::copy_file(directory / "rtv_after.bin",
                               directory / "rtv1_after.bin",
                               fs::copy_options::overwrite_existing, ec);
    CHECK(!ec);
    result = vultra::translate::RunCapturedMrtReplay(directory.string(), false,
                                                     false, -1);
    CHECK(result.outcome == "unsupported-capture");
    CHECK(result.error.find("targets are identical") != std::string::npos);

    write_bytes("rtv2_before.bin", 0x00);
    write_bytes("rtv2_after.bin", 0x3f);
    CHECK(vultra::platform::WriteTextFile(
        directory / "rtv2_probe.txt",
        "texture_format=28 rtv_format=28 width=640 height=360 samples=1 "
        "bind=0x28 misc=0x0\n"));
    const std::string manifest3 =
        replace(replace(replace(manifest, "rtv_count=2", "rtv_count=3"),
                        "ps=0xa8a7d9a6f76dc561",
                        "ps=0x12eccd4ccf645a7b"),
                "blend=0",
                "rtv2_format=28 rtv2_width=640 rtv2_height=360 "
                "rtv2_samples=1 rtv2_ok=1 blend=0");
    run(replace(manifest3, "write_mask1=15", "write_mask1=0"),
        "two-to-four-target Draw");
    run(replace(manifest3, "rtv2_format=28", "rtv2_format=29"),
        "single-sample RGBA8 targets");
    run(replace(manifest3, "rtv2_ok=1", "rtv2_ok=0"),
        "single-sample RGBA8 targets");
    run(replace(manifest3, "rtv_count=3", "rtv_count=5"),
        "two to four render targets");
    run(replace(manifest, "blend=0",
                "rtv2_format=28 rtv2_width=640 rtv2_height=360 "
                "rtv2_samples=1 rtv2_ok=0 blend=0"),
        "unexpected render-target metadata");
    run(replace(manifest3, " rtv2_format=28", ""),
        "missing MRT slot 2 state");
    CHECK(vultra::platform::WriteTextFile(directory / "manifest.txt",
                                           manifest3));
    std::filesystem::copy_file(directory / "rtv_after.bin",
                               directory / "rtv2_after.bin",
                               fs::copy_options::overwrite_existing, ec);
    CHECK(!ec);
    result = vultra::translate::RunCapturedMrtReplay(directory.string(), false,
                                                     false, -1);
    CHECK(result.outcome == "unsupported-capture");
    CHECK(result.error.find("targets are identical") != std::string::npos);
    fs::remove_all(directory, ec);
}

VULTRA_TEST(atlas_text_replay_rejects_missing_texture_slots) {
    namespace fs = std::filesystem;
    const auto directory =
        fs::temp_directory_path() /
        ("vultra-atlas-reject-" + std::to_string(GetCurrentProcessId()) + "-" +
         vultra::paths::TimestampForFilename());
    std::error_code ec;
    fs::remove_all(directory, ec);
    fs::create_directories(directory, ec);
    CHECK(!ec);
    CHECK(vultra::platform::WriteTextFile(
        directory / "manifest.txt",
        "draw_index=10558 type=DrawIndexed index_count=132 start_index=204 "
        "base_vertex=136 vertex_count=0 start_vertex=0 stride=60 vb_offset=0 "
        "vb_bytes=60 ib_format=57 ib_offset=0 ib_bytes=264 input_elements=14 "
        "viewport=0,0,1600x900 topology=4 rtv_format=28 rtv_width=1600 "
        "rtv_height=900 rtv_samples=1 rtv_ok=1 blend=1 write_mask=15 src_blend=5 "
        "dest_blend=6 blend_op=1 src_blend_alpha=5 dest_blend_alpha=6 "
        "blend_op_alpha=1 blend_factor=1.000,1.000,1.000,1.000 depth=1 "
        "depth_write=0 depth_func=7 dsv_ok=1 depth_format=20 depth_width=1600 "
        "depth_height=900 depth_samples=1 depth_read_only=0 depth_mip_slice=0 "
        "stencil=1 stencil_read=255 stencil_write=255 stencil_ref=0 front_func=8 "
        "front_pass=1 front_fail=1 front_zfail=1 back_func=8 back_pass=1 "
        "back_fail=1 back_zfail=1 fill=3 cull=1 texture_ok=1 texture_format=65 "
        "texture_width=1024 texture_height=1024 texture_mips=1 "
        "texture_srv_most=0 texture_srv_mips=1 sampler_ok=1 sampler_filter=0 "
        "address_u=1 address_v=1 address_w=1 max_aniso=0 min_lod=0.000 "
        "max_lod=0.000 vs=0x330ecd09407e1d6d ps=0xc0e1e2447ccea77e\n"));
    CHECK(vultra::platform::WriteTextFile(
        directory / "input_layout.txt",
        "semantic=POSITION semantic_index=0 format=6 slot=0 offset=0 "
        "classification=0 step=0\n"
        "semantic=COLOR semantic_index=0 format=28 slot=0 offset=40 "
        "classification=0 step=0\n"
        "semantic=TEXCOORD semantic_index=0 format=16 slot=0 offset=44 "
        "classification=0 step=0\n"
        "semantic=TEXCOORD semantic_index=1 format=16 slot=0 offset=52 "
        "classification=0 step=0\n"));
    CHECK(vultra::platform::WriteTextFile(
        directory / "vb_slots.txt",
        "slot=0 stride=60 offset=0 bytes=60 file=vb0.bin\n"));
    CHECK(vultra::platform::WriteTextFile(
        directory / "constant_buffers.txt",
        "stage=vs slot=0 bytes=112 file=vs_cb0.bin\n"
        "stage=vs slot=1 bytes=144 file=vs_cb1.bin\n"
        "stage=vs slot=2 bytes=176 file=vs_cb2.bin\n"
        "stage=vs slot=3 bytes=368 file=vs_cb3.bin\n"));
    const auto write_bytes = [&directory](const char* name, size_t size, char fill) {
        std::ofstream out(directory / name, std::ios::binary);
        std::vector<char> bytes(size, fill);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        return out.good();
    };
    CHECK(write_bytes("vb0.bin", 60, 0x00));
    CHECK(write_bytes("vs_cb0.bin", 112, 0x00));
    CHECK(write_bytes("vs_cb1.bin", 144, 0x00));
    CHECK(write_bytes("vs_cb2.bin", 176, 0x00));
    CHECK(write_bytes("vs_cb3.bin", 368, 0x00));
    const auto result =
        vultra::translate::RunCapturedAtlasTextReplay(directory.string(), false);
    CHECK(result.outcome == "unsupported-capture");
    CHECK(result.error.find("texture_slots.txt") != std::string::npos);
    CHECK(vultra::platform::WriteTextFile(
        directory / "texture_slots.txt",
        "slot=0 ok=1 format=65 width=1024 height=1024 mips=1 srv_most=0 "
        "srv_mips=1 file=../escape.bin chain=texture_slot0_chain.bin\n"));
    const auto unsafe =
        vultra::translate::RunCapturedAtlasTextReplay(directory.string(), false);
    CHECK(unsafe.outcome == "unsupported-capture");
    CHECK(unsafe.error.find("unsafe") != std::string::npos);
    CHECK(vultra::platform::WriteTextFile(
        directory / "texture_slots.txt",
        "slot=0 ok=1 format=65 width=1024 height=1024 mips=1 srv_most=0 "
        "srv_mips=1 file=texture_slot0.bin chain=texture_slot0_chain.bin\n"));
    CHECK(write_bytes("texture_slot0.bin", 1024 * 1024, 0x00));
    CHECK(write_bytes("texture_slot0_chain.bin", 1024 * 1024, 0x00));
    const auto missing_slot1 =
        vultra::translate::RunCapturedAtlasTextReplay(directory.string(), false);
    CHECK(missing_slot1.outcome == "unsupported-capture");
    CHECK(missing_slot1.error.find("slots 0 and 1") != std::string::npos);
    CHECK(vultra::platform::WriteTextFile(
        directory / "texture_slots.txt",
        "slot=0 ok=1 format=65 width=1024 height=1024 mips=1 srv_most=0 "
        "srv_mips=1 file=texture_slot0.bin chain=texture_slot0_chain.bin\n"
        "slot=1 ok=1 format=28 width=4 height=4 mips=1 srv_most=0 srv_mips=1 "
        "file=texture_slot1.bin chain=texture_slot1_chain.bin\n"));
    CHECK(write_bytes("texture_slot1.bin", 64, 0x00));
    CHECK(write_bytes("texture_slot1_chain.bin", 32, 0x00));
    const auto truncated =
        vultra::translate::RunCapturedAtlasTextReplay(directory.string(), false);
    CHECK(truncated.outcome == "unsupported-capture");
    CHECK(truncated.error.find("truncated") != std::string::npos);
    const auto manifest_opt =
        vultra::platform::ReadTextFile(directory / "manifest.txt");
    CHECK(manifest_opt.has_value());
    std::string manifest_text = *manifest_opt;
    const auto stencil = manifest_text.find("front_func=8");
    CHECK(stencil != std::string::npos);
    manifest_text.replace(stencil, std::strlen("front_func=8"), "front_func=7");
    CHECK(vultra::platform::WriteTextFile(directory / "manifest.txt", manifest_text));
    const auto bad_stencil =
        vultra::translate::RunCapturedAtlasTextReplay(directory.string(), false);
    CHECK(bad_stencil.outcome == "unsupported-capture");
    CHECK(bad_stencil.error.find("state is not supported") != std::string::npos);
    fs::remove_all(directory, ec);
}

VULTRA_TEST(atlyss_preview_replay_rejects_missing_sixth_cb) {
    namespace fs = std::filesystem;
    const auto directory =
        fs::temp_directory_path() /
        ("vultra-atlyss-reject-" + std::to_string(GetCurrentProcessId()) + "-" +
         vultra::paths::TimestampForFilename());
    std::error_code ec;
    fs::remove_all(directory, ec);
    fs::create_directories(directory, ec);
    CHECK(!ec);
    CHECK(vultra::platform::WriteTextFile(
        directory / "manifest.txt",
        "draw_index=1 type=DrawIndexed index_count=3 start_index=0 base_vertex=0 "
        "vertex_count=0 start_vertex=0 stride=48 vb_offset=0 vb_bytes=1872 "
        "ib_format=57 ib_offset=0 ib_bytes=288 input_elements=4 "
        "viewport=0,0,400x400 topology=4 rtv_format=28 rtv_width=400 "
        "rtv_height=400 rtv_samples=1 rtv_ok=1 blend=0 write_mask=15 "
        "depth=1 depth_write=1 depth_func=7 dsv_ok=1 depth_format=55 "
        "depth_width=400 depth_height=400 depth_samples=1 depth_read_only=0 "
        "depth_mip_slice=0 stencil=0 fill=3 cull=3 texture_ok=1 "
        "texture_format=28 texture_width=4 texture_height=4 texture_mips=1 "
        "texture_srv_most=0 texture_srv_mips=1 sampler_ok=1 sampler_filter=20 "
        "address_u=1 address_v=1 address_w=1 "
        "vs=0xac94ec8c5c0ad3a0 ps=0xdf385a048ecae266\n"));
    CHECK(vultra::platform::WriteTextFile(
        directory / "input_layout.txt",
        "semantic=POSITION semantic_index=0 format=6 slot=0 offset=0 "
        "classification=0 step=0\n"
        "semantic=NORMAL semantic_index=0 format=6 slot=0 offset=12 "
        "classification=0 step=0\n"
        "semantic=TEXCOORD semantic_index=0 format=16 slot=0 offset=40 "
        "classification=0 step=0\n"
        "semantic=COLOR semantic_index=0 format=28 slot=1 offset=4 "
        "classification=0 step=0\n"));
    CHECK(vultra::platform::WriteTextFile(
        directory / "vb_slots.txt",
        "slot=0 stride=48 offset=0 bytes=1872 file=vb0.bin\n"
        "slot=1 stride=0 offset=0 bytes=20 file=vb1.bin\n"));
    CHECK(vultra::platform::WriteTextFile(
        directory / "constant_buffers.txt",
        "stage=vs slot=0 bytes=128 file=vs_cb0.bin\n"
        "stage=vs slot=1 bytes=144 file=vs_cb1.bin\n"
        "stage=vs slot=2 bytes=768 file=vs_cb2.bin\n"
        "stage=vs slot=3 bytes=176 file=vs_cb3.bin\n"
        "stage=vs slot=4 bytes=368 file=vs_cb4.bin\n"
        "stage=vs slot=5 bytes=32 file=vs_cb5.bin\n"
        "stage=ps slot=0 bytes=128 file=ps_cb0.bin\n"
        "stage=ps slot=1 bytes=768 file=ps_cb1.bin\n"
        "stage=ps slot=2 bytes=32 file=ps_cb2.bin\n"));
    CHECK(vultra::platform::WriteTextFile(
        directory / "texture_slots.txt",
        "slot=0 ok=1 format=28 width=4 height=4 mips=1 srv_most=0 srv_mips=1 "
        "file=texture_slot0.bin chain=texture_slot0_chain.bin\n"));
    const auto write_bytes = [&directory](const char* name, size_t size, char fill) {
        std::ofstream out(directory / name, std::ios::binary);
        std::vector<char> bytes(size, fill);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        return out.good();
    };
    CHECK(write_bytes("vb0.bin", 1872, 0x00));
    CHECK(write_bytes("vb1.bin", 20, 0x00));
    CHECK(write_bytes("vs_cb0.bin", 128, 0x00));
    CHECK(write_bytes("vs_cb1.bin", 144, 0x00));
    CHECK(write_bytes("vs_cb2.bin", 768, 0x00));
    CHECK(write_bytes("vs_cb3.bin", 176, 0x00));
    CHECK(write_bytes("vs_cb4.bin", 368, 0x00));
    // vs_cb5.bin is deliberately absent.
    CHECK(write_bytes("ps_cb0.bin", 128, 0x00));
    CHECK(write_bytes("ps_cb1.bin", 768, 0x00));
    CHECK(write_bytes("ps_cb2.bin", 32, 0x00));
    CHECK(write_bytes("texture_slot0.bin", 64, static_cast<char>(0xFF)));
    CHECK(write_bytes("texture_slot0_chain.bin", 64, static_cast<char>(0xFF)));
    CHECK(write_bytes("ib.bin", 288, 0x00));
    CHECK(write_bytes("depth_before.bin", 400 * 400 * 2, 0x00));
    CHECK(write_bytes("rtv_before.bin", 400 * 400 * 4, 0x00));
    CHECK(write_bytes("rtv_after.bin", 400 * 400 * 4, 0x00));
    const auto result =
        vultra::translate::RunCapturedAtlyssPreviewReplay(directory.string(), false);
    CHECK(result.outcome == "unsupported-capture");
    CHECK(result.error.find("VS constant buffer") != std::string::npos);
    fs::remove_all(directory, ec);
}

VULTRA_TEST(captured_draw_replay_rejects_unsupported_state) {
    namespace fs = std::filesystem;
    const auto directory =
        fs::temp_directory_path() /
        ("vultra-draw-reject-" + std::to_string(GetCurrentProcessId()) + "-" +
         vultra::paths::TimestampForFilename());
    std::error_code ec;
    fs::remove_all(directory, ec);
    fs::create_directories(directory, ec);
    CHECK(!ec);
    const std::string manifest =
        "draw_index=1 type=DrawIndexed index_count=6 start_index=0 base_vertex=0 "
        "vertex_count=0 start_vertex=0 stride=88 vb_offset=0 vb_bytes=1 ib_format=57 "
        "ib_offset=0 ib_bytes=1 input_elements=3 viewport=0,0,1920x1080 topology=1 "
        "rtv_format=28 rtv_width=1920 rtv_height=1080 rtv_ok=1 blend=1 write_mask=15 "
        "src_blend=5 dest_blend=6 blend_op=1 src_blend_alpha=2 dest_blend_alpha=2 "
        "blend_op_alpha=1 blend_factor=1.000,1.000,1.000,1.000 depth=1 depth_write=0 "
        "depth_func=8 fill=3 cull=1 texture_ok=1 texture_format=28 texture_width=4 "
        "texture_height=4 texture_mips=1 sampler_ok=1 sampler_filter=20 address_u=1 "
        "address_v=1 address_w=1 max_aniso=0 min_lod=-3.4e38 max_lod=3.4e38 "
        "vs=0x0000000000000001 ps=0x0000000000000002\n";
    CHECK(vultra::platform::WriteTextFile(directory / "manifest.txt", manifest));
    const auto result =
        vultra::translate::RunCapturedDrawReplay(directory.string(), false);
    CHECK_EQ(result.outcome, std::string("unsupported-capture"));
    CHECK(result.error.find("triangle-list") != std::string::npos);
    fs::remove_all(directory, ec);
}

VULTRA_TEST(aperture_sprite_replay_requires_mip_chain) {
    namespace fs = std::filesystem;
    const auto directory =
        fs::temp_directory_path() /
        ("vultra-aperture-reject-" + std::to_string(GetCurrentProcessId()) + "-" +
         vultra::paths::TimestampForFilename());
    std::error_code ec;
    fs::remove_all(directory, ec);
    fs::create_directories(directory, ec);
    CHECK(!ec);
    const std::string manifest =
        "draw_index=10 type=DrawIndexed index_count=6 start_index=0 base_vertex=0 "
        "vertex_count=0 start_vertex=0 stride=24 vb_offset=0 vb_bytes=65536 ib_format=57 "
        "ib_offset=0 ib_bytes=12 input_elements=3 viewport=0,0,1280x720 topology=4 "
        "rtv_format=29 rtv_width=1280 rtv_height=720 rtv_samples=4 rtv_ok=1 blend=1 "
        "write_mask=7 src_blend=5 dest_blend=6 blend_op=1 src_blend_alpha=5 "
        "dest_blend_alpha=6 blend_op_alpha=1 blend_factor=0.000,0.000,0.000,0.000 "
        "depth=0 depth_write=1 depth_func=2 fill=3 cull=1 texture_ok=1 texture_format=72 "
        "texture_width=2048 texture_height=1024 texture_mips=9 texture_srv_most=0 "
        "texture_srv_mips=9 sampler_ok=1 "
        "sampler_filter=21 address_u=1 address_v=1 address_w=1 max_aniso=0 min_lod=0.000 "
        "max_lod=15.000 vs=0x6fcd67ae46a8a71f ps=0x919ce09b6e36b718\n";
    CHECK(vultra::platform::WriteTextFile(directory / "manifest.txt", manifest));
    CHECK(vultra::platform::WriteTextFile(
        directory / "input_layout.txt",
        "semantic=position semantic_index=0 format=6 slot=0 offset=0 classification=0 "
        "step=0\nsemantic=color semantic_index=0 format=28 slot=0 offset=12 "
        "classification=0 step=0\nsemantic=texcoord semantic_index=0 format=16 slot=0 "
        "offset=16 classification=0 step=0\n"));
    const auto result =
        vultra::translate::RunCapturedDrawReplay(directory.string(), false);
    CHECK_EQ(result.outcome, std::string("unsupported-capture"));
    CHECK(result.error.find("binaries are missing") != std::string::npos);
    fs::remove_all(directory, ec);
}

VULTRA_TEST(aperture_sprite_opt_in_flags_require_exact_one) {
    using vultra::translate::detail::LiveRenderApertureSpriteEnabled;
    using vultra::translate::detail::LiveRenderApertureSpritePerFrameEnabled;
    using vultra::translate::detail::LiveRenderApertureSpritePoisonEnabled;
    ScopedEnv sprite("VULTRA_LIVE_RENDER_APERTURE_SPRITE", "1");
    CHECK(LiveRenderApertureSpriteEnabled());
    vultra::platform::SetEnv("VULTRA_LIVE_RENDER_APERTURE_SPRITE", "0");
    CHECK(!LiveRenderApertureSpriteEnabled());
    vultra::platform::SetEnv("VULTRA_LIVE_RENDER_APERTURE_SPRITE", "true");
    CHECK(!LiveRenderApertureSpriteEnabled());
    ScopedEnv poison("VULTRA_LIVE_RENDER_APERTURE_SPRITE_POISON", "1");
    CHECK(LiveRenderApertureSpritePoisonEnabled());
    vultra::platform::SetEnv("VULTRA_LIVE_RENDER_APERTURE_SPRITE_POISON",
                             "2");
    CHECK(!LiveRenderApertureSpritePoisonEnabled());
    ScopedEnv per_frame("VULTRA_LIVE_RENDER_APERTURE_SPRITE_PERFRAME", "1");
    CHECK(LiveRenderApertureSpritePerFrameEnabled());
    vultra::platform::SetEnv("VULTRA_LIVE_RENDER_APERTURE_SPRITE_PERFRAME",
                             "0");
    CHECK(!LiveRenderApertureSpritePerFrameEnabled());
    vultra::platform::SetEnv("VULTRA_LIVE_RENDER_APERTURE_SPRITE_PERFRAME",
                             "true");
    CHECK(!LiveRenderApertureSpritePerFrameEnabled());
}

VULTRA_TEST(aperture_per_frame_match_truth_table) {
    using vultra::translate::detail::UsePerFrameMatch;
    // Default post-draw path (no Aperture flags) keeps per-frame matching.
    CHECK(UsePerFrameMatch(true, true, false, false, false));
    // Default Aperture sprite path keeps the global ordinal.
    CHECK(!UsePerFrameMatch(true, true, false, true, false));
    // Aperture sprite + explicit per-frame flag switches to the frame ordinal.
    CHECK(UsePerFrameMatch(true, true, false, true, true));
    // Preflight always keeps the global ordinal.
    CHECK(!UsePerFrameMatch(true, true, true, false, false));
    CHECK(!UsePerFrameMatch(true, true, true, true, true));
    // Post-draw or live render disabled.
    CHECK(!UsePerFrameMatch(true, false, false, true, true));
    CHECK(!UsePerFrameMatch(false, true, false, true, true));
    // The per-frame flag alone does not affect the non-sprite path.
    CHECK(UsePerFrameMatch(true, true, false, false, true));
}

VULTRA_TEST(frame_events_record_clear_copy_resolve_ids) {
    namespace fs = std::filesystem;
    const auto directory =
        fs::temp_directory_path() /
        ("vultra-frame-events-" + std::to_string(GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(directory, ec);
    fs::create_directories(directory, ec);
    CHECK(!ec);
    const auto event_path = directory / "frame_events.txt";
    ScopedEnv events("VULTRA_FRAME_EVENTS", event_path.string());
    HMODULE d3d11 = LoadLibraryW(L"d3d11.dll");
    CHECK(d3d11 != nullptr);
    if (d3d11 == nullptr) return;
    using CreateDeviceFn = HRESULT(WINAPI*)(
        IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT,
        const D3D_FEATURE_LEVEL*, UINT, UINT, ID3D11Device**,
        D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
    const auto create_device = reinterpret_cast<CreateDeviceFn>(
        GetProcAddress(d3d11, "D3D11CreateDevice"));
    CHECK(create_device != nullptr);
    if (create_device == nullptr) {
        FreeLibrary(d3d11);
        return;
    }
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    const D3D_FEATURE_LEVEL requested_levels[] = {D3D_FEATURE_LEVEL_11_0};
    CHECK(SUCCEEDED(create_device(
        nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, requested_levels,
        ARRAYSIZE(requested_levels), D3D11_SDK_VERSION, &device, &level,
        &context)));
    CHECK(device != nullptr);
    CHECK(context != nullptr);
    if (device == nullptr || context == nullptr) {
        if (context != nullptr) context->Release();
        if (device != nullptr) device->Release();
        FreeLibrary(d3d11);
        return;
    }
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = 4;
    desc.Height = 4;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    ID3D11Texture2D* texture1 = nullptr;
    ID3D11Texture2D* texture2 = nullptr;
    ID3D11RenderTargetView* rtv1 = nullptr;
    ID3D11RenderTargetView* rtv2 = nullptr;
    CHECK(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &texture1)));
    CHECK(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &texture2)));
    if (texture1 != nullptr) {
        CHECK(SUCCEEDED(
            device->CreateRenderTargetView(texture1, nullptr, &rtv1)));
    }
    if (texture2 != nullptr) {
        CHECK(SUCCEEDED(
            device->CreateRenderTargetView(texture2, nullptr, &rtv2)));
    }
    D3D11_TEXTURE2D_DESC msaa_desc = desc;
    msaa_desc.SampleDesc.Count = 2;
    ID3D11Texture2D* msaa = nullptr;
    ID3D11Texture2D* resolved = nullptr;
    CHECK(SUCCEEDED(device->CreateTexture2D(&msaa_desc, nullptr, &msaa)));
    D3D11_TEXTURE2D_DESC resolved_desc = desc;
    resolved_desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    CHECK(SUCCEEDED(
        device->CreateTexture2D(&resolved_desc, nullptr, &resolved)));
    if (rtv1 != nullptr && rtv2 != nullptr && texture1 != nullptr &&
        texture2 != nullptr && msaa != nullptr && resolved != nullptr) {
        const auto draw_log_path = directory / "draw-log.txt";
        ScopedEnv draw_log("VULTRA_DRAW_CAPTURE",
                           draw_log_path.string());
        vultra::translate::detail::ResetDrawLogPathCacheForTests();
        vultra::translate::detail::InstallDrawHooks(context);
        const FLOAT color[4] = {0.25f, 0.5f, 0.75f, 1.0f};
        context->ClearRenderTargetView(rtv1, color);
        context->ClearRenderTargetView(rtv2, color);
        context->ClearRenderTargetView(rtv1, color);
        context->CopyResource(texture2, texture1);
        const D3D11_BOX box{0, 0, 0, 2, 2, 1};
        context->CopySubresourceRegion(texture2, 0, 0, 0, 0, texture1, 0,
                                       &box);
        context->ResolveSubresource(resolved, 0, msaa, 0,
                                    DXGI_FORMAT_R8G8B8A8_UNORM);
        context->Flush();
        const auto text = vultra::platform::ReadTextFile(event_path);
        CHECK(text.has_value());
        if (text) {
            std::printf("frame-events:\n%s\n", text->c_str());
            std::istringstream lines(*text);
            std::string line;
            uint32_t clear_ids[3] = {};
            int clear_count = 0;
            bool copy_resource = false;
            bool copy_subresource = false;
            bool resolve = false;
            while (std::getline(lines, line)) {
                const auto id_pos = line.find("rtv_id=");
                if (line.find("event=clear") != std::string::npos &&
                    id_pos != std::string::npos && clear_count < 3) {
                    clear_ids[clear_count++] = static_cast<uint32_t>(
                        std::strtoul(line.c_str() + id_pos + 7, nullptr, 10));
                }
                copy_resource |= line.find("event=copy_resource") != std::string::npos;
                copy_subresource |=
                    line.find("event=copy_subresource") != std::string::npos;
                resolve |= line.find("event=resolve") != std::string::npos;
            }
            CHECK_EQ(clear_count, 3);
            CHECK(clear_ids[0] != 0);
            CHECK_EQ(clear_ids[0], clear_ids[2]);
            CHECK(clear_ids[1] != clear_ids[0]);
            CHECK(copy_resource);
            CHECK(copy_subresource);
            CHECK(resolve);
        }

        // The draw log now carries stable RTV/resource IDs so a cheap
        // metadata-only run can find consecutive same-resource ranges. Call
        // LogDraw directly so this test does not perturb the draw-hook state.
        context->OMSetRenderTargets(1, &rtv1, nullptr);
        vultra::translate::detail::LogDraw(context, 0, "DrawIndexed", 3, 0, 0,
                                           1);
        vultra::translate::detail::LogDraw(context, 1, "DrawIndexed", 3, 0, 0,
                                           1);
        context->OMSetRenderTargets(1, &rtv2, nullptr);
        vultra::translate::detail::LogDraw(context, 2, "DrawIndexed", 3, 0, 0,
                                           1);
        ID3D11RenderTargetView* hole_slots[2] = {nullptr, rtv2};
        context->OMSetRenderTargets(2, hole_slots, nullptr);
        vultra::translate::detail::LogDraw(context, 3, "DrawIndexed", 3, 0, 0,
                                           1);
        context->Flush();
        const auto draw_text =
            vultra::platform::ReadTextFile(draw_log_path);
        CHECK(draw_text.has_value());
        if (draw_text) {
            std::printf("draw-log:\n%s\n", draw_text->c_str());
            std::istringstream draw_lines(*draw_text);
            std::string line;
            uint32_t rtv_ids[4] = {};
            uint32_t resource_ids[4] = {};
            int draw_count = 0;
            while (std::getline(draw_lines, line)) {
                if (line.rfind("index=", 0) != 0 || draw_count >= 4) continue;
                const auto rtv_pos = line.find("rtv_id=");
                const auto resource_pos = line.find("rtv_resource_id=");
                if (rtv_pos == std::string::npos ||
                    resource_pos == std::string::npos) {
                    continue;
                }
                rtv_ids[draw_count] = static_cast<uint32_t>(
                    std::strtoul(line.c_str() + rtv_pos + 7, nullptr, 10));
                resource_ids[draw_count] = static_cast<uint32_t>(
                    std::strtoul(line.c_str() + resource_pos + 16, nullptr,
                                 10));
                ++draw_count;
            }
            CHECK_EQ(draw_count, 4);
            CHECK(rtv_ids[0] != 0);
            CHECK_EQ(rtv_ids[0], rtv_ids[1]);
            CHECK(rtv_ids[2] != rtv_ids[0]);
            CHECK(resource_ids[0] != 0);
            CHECK_EQ(resource_ids[0], resource_ids[1]);
            CHECK(resource_ids[2] != resource_ids[0]);
            // Slot 0 empty, slot 1 bound: the log records the first non-null
            // target, not slot 0.
            CHECK_EQ(rtv_ids[3], rtv_ids[2]);
            CHECK_EQ(resource_ids[3], resource_ids[2]);
            CHECK(rtv_ids[3] != 0);
            CHECK(resource_ids[3] != 0);
        }
    }
    vultra::translate::detail::ResetDrawLogPathCacheForTests();
    if (resolved != nullptr) resolved->Release();
    if (msaa != nullptr) msaa->Release();
    if (rtv2 != nullptr) rtv2->Release();
    if (rtv1 != nullptr) rtv1->Release();
    if (texture2 != nullptr) texture2->Release();
    if (texture1 != nullptr) texture1->Release();
    context->Release();
    device->Release();
    FreeLibrary(d3d11);
    fs::remove_all(directory, ec);
}

VULTRA_TEST(aperture_sprite_blit_rejects_null_state) {
    std::string error;
    CHECK(!vultra::translate::detail::BlitColorTextureToRtv(
        nullptr, nullptr, nullptr, nullptr, 0, 0, &error));
    CHECK(!error.empty());
    uint64_t luid = 0;
    CHECK(!vultra::translate::detail::ResolveD3D11AdapterLuid(nullptr, &luid));
}

VULTRA_TEST(aperture_sprite_blit_preserves_context_state) {
    HMODULE d3d11 = LoadLibraryW(L"d3d11.dll");
    CHECK(d3d11 != nullptr);
    if (d3d11 == nullptr) return;
    using CreateDeviceFn = HRESULT(WINAPI*)(
        IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT,
        const D3D_FEATURE_LEVEL*, UINT, UINT, ID3D11Device**,
        D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
    const auto create_device = reinterpret_cast<CreateDeviceFn>(
        GetProcAddress(d3d11, "D3D11CreateDevice"));
    CHECK(create_device != nullptr);
    if (create_device == nullptr) {
        FreeLibrary(d3d11);
        return;
    }
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    const D3D_FEATURE_LEVEL requested_levels[] = {D3D_FEATURE_LEVEL_11_0};
    const HRESULT create_hr = create_device(
        nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, requested_levels,
        ARRAYSIZE(requested_levels), D3D11_SDK_VERSION, &device, &level,
        &context);
    CHECK(SUCCEEDED(create_hr));
    CHECK(device != nullptr);
    CHECK(context != nullptr);
    CHECK(level == D3D_FEATURE_LEVEL_11_0);
    if (device == nullptr || context == nullptr) {
        if (context != nullptr) context->Release();
        if (device != nullptr) device->Release();
        FreeLibrary(d3d11);
        return;
    }

    D3D11_TEXTURE2D_DESC target_desc{};
    target_desc.Width = 16;
    target_desc.Height = 16;
    target_desc.MipLevels = 1;
    target_desc.ArraySize = 1;
    target_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    target_desc.SampleDesc.Count = 4;
    target_desc.Usage = D3D11_USAGE_DEFAULT;
    target_desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    ID3D11Texture2D* target = nullptr;
    ID3D11RenderTargetView* target_rtv = nullptr;
    CHECK(SUCCEEDED(
        device->CreateTexture2D(&target_desc, nullptr, &target)));
    CHECK(target != nullptr);
    if (target != nullptr) {
        CHECK(SUCCEEDED(
            device->CreateRenderTargetView(target, nullptr, &target_rtv)));
    }

    D3D11_TEXTURE2D_DESC source_desc = target_desc;
    source_desc.SampleDesc.Count = 1;
    source_desc.BindFlags =
        D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    ID3D11Texture2D* source = nullptr;
    ID3D11RenderTargetView* source_rtv = nullptr;
    CHECK(SUCCEEDED(
        device->CreateTexture2D(&source_desc, nullptr, &source)));
    CHECK(source != nullptr);
    if (source != nullptr) {
        CHECK(SUCCEEDED(
            device->CreateRenderTargetView(source, nullptr, &source_rtv)));
    }

    D3D11_TEXTURE2D_DESC marker_desc = source_desc;
    marker_desc.Width = 4;
    marker_desc.Height = 4;
    ID3D11Texture2D* marker = nullptr;
    ID3D11ShaderResourceView* marker_srv = nullptr;
    CHECK(SUCCEEDED(
        device->CreateTexture2D(&marker_desc, nullptr, &marker)));
    CHECK(marker != nullptr);
    if (marker != nullptr) {
        CHECK(SUCCEEDED(
            device->CreateShaderResourceView(marker, nullptr, &marker_srv)));
    }

    D3D11_TEXTURE2D_DESC uav_desc{};
    uav_desc.Width = 4;
    uav_desc.Height = 4;
    uav_desc.MipLevels = 1;
    uav_desc.ArraySize = 1;
    uav_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    uav_desc.SampleDesc.Count = 1;
    uav_desc.Usage = D3D11_USAGE_DEFAULT;
    uav_desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    ID3D11Texture2D* uav_texture = nullptr;
    ID3D11UnorderedAccessView* uav = nullptr;
    CHECK(SUCCEEDED(
        device->CreateTexture2D(&uav_desc, nullptr, &uav_texture)));
    if (uav_texture != nullptr) {
        CHECK(SUCCEEDED(
            device->CreateUnorderedAccessView(uav_texture, nullptr, &uav)));
    }

    D3D11_TEXTURE2D_DESC depth_desc{};
    depth_desc.Width = 16;
    depth_desc.Height = 16;
    depth_desc.MipLevels = 1;
    depth_desc.ArraySize = 1;
    depth_desc.Format = DXGI_FORMAT_D32_FLOAT;
    depth_desc.SampleDesc.Count = 4;
    depth_desc.Usage = D3D11_USAGE_DEFAULT;
    depth_desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    ID3D11Texture2D* depth_texture = nullptr;
    ID3D11DepthStencilView* dsv = nullptr;
    CHECK(SUCCEEDED(
        device->CreateTexture2D(&depth_desc, nullptr, &depth_texture)));
    if (depth_texture != nullptr) {
        CHECK(SUCCEEDED(
            device->CreateDepthStencilView(depth_texture, nullptr, &dsv)));
    }

    D3D11_QUERY_DESC query_desc{};
    query_desc.Query = D3D11_QUERY_OCCLUSION_PREDICATE;
    ID3D11Predicate* predicate = nullptr;
    CHECK(SUCCEEDED(device->CreatePredicate(&query_desc, &predicate)));

    const auto compile = vultra::translate::detail::LoadD3DCompile();
    CHECK(compile != nullptr);
    ID3D11VertexShader* marker_vs = nullptr;
    ID3D11PixelShader* marker_ps = nullptr;
    if (compile != nullptr) {
        static const char* kMarkerVs =
            "float4 main(uint id : SV_VertexID) : SV_Position {\n"
            "  return float4(0.0f, 0.0f, 0.0f, 1.0f);\n"
            "}\n";
        static const char* kMarkerPs =
            "float4 main() : SV_Target {\n"
            "  return float4(0.0f, 0.0f, 0.0f, 1.0f);\n"
            "}\n";
        ID3DBlob* blob = nullptr;
        ID3DBlob* errors = nullptr;
        HRESULT shader_hr = compile(
            kMarkerVs, std::strlen(kMarkerVs), "marker_vs", nullptr, nullptr,
            "main", "vs_5_0", 0, 0, &blob, &errors);
        if (errors != nullptr) errors->Release();
        errors = nullptr;
        if (SUCCEEDED(shader_hr) && blob != nullptr) {
            shader_hr = device->CreateVertexShader(
                blob->GetBufferPointer(), blob->GetBufferSize(), nullptr,
                &marker_vs);
        }
        if (blob != nullptr) blob->Release();
        blob = nullptr;
        CHECK(SUCCEEDED(shader_hr));
        shader_hr = compile(
            kMarkerPs, std::strlen(kMarkerPs), "marker_ps", nullptr, nullptr,
            "main", "ps_5_0", 0, 0, &blob, &errors);
        if (errors != nullptr) errors->Release();
        errors = nullptr;
        if (SUCCEEDED(shader_hr) && blob != nullptr) {
            shader_hr = device->CreatePixelShader(
                blob->GetBufferPointer(), blob->GetBufferSize(), nullptr,
                &marker_ps);
        }
        if (blob != nullptr) blob->Release();
        CHECK(SUCCEEDED(shader_hr));
    }

    D3D11_BLEND_DESC blend_desc{};
    blend_desc.RenderTarget[0].BlendEnable = TRUE;
    blend_desc.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
    blend_desc.RenderTarget[0].DestBlend = D3D11_BLEND_ZERO;
    blend_desc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    blend_desc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    blend_desc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
    blend_desc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    blend_desc.RenderTarget[0].RenderTargetWriteMask =
        D3D11_COLOR_WRITE_ENABLE_ALL;
    ID3D11BlendState* marker_blend = nullptr;
    CHECK(SUCCEEDED(device->CreateBlendState(&blend_desc, &marker_blend)));
    const FLOAT marker_blend_factor[4] = {0.25f, 0.5f, 0.75f, 1.0f};
    const UINT marker_sample_mask = 0x0F0F0F0Fu;

    D3D11_DEPTH_STENCIL_DESC depth_state_desc{};
    depth_state_desc.DepthEnable = TRUE;
    depth_state_desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    depth_state_desc.DepthFunc = D3D11_COMPARISON_LESS;
    depth_state_desc.StencilEnable = FALSE;
    ID3D11DepthStencilState* marker_depth = nullptr;
    CHECK(SUCCEEDED(
        device->CreateDepthStencilState(&depth_state_desc, &marker_depth)));

    D3D11_RASTERIZER_DESC raster_desc{};
    raster_desc.FillMode = D3D11_FILL_WIREFRAME;
    raster_desc.CullMode = D3D11_CULL_BACK;
    raster_desc.FrontCounterClockwise = TRUE;
    raster_desc.DepthClipEnable = FALSE;
    raster_desc.ScissorEnable = TRUE;
    raster_desc.MultisampleEnable = TRUE;
    ID3D11RasterizerState* marker_raster = nullptr;
    CHECK(SUCCEEDED(
        device->CreateRasterizerState(&raster_desc, &marker_raster)));

    if (target_rtv != nullptr && source_rtv != nullptr &&
        marker_srv != nullptr && uav != nullptr && dsv != nullptr &&
        predicate != nullptr && marker_vs != nullptr && marker_ps != nullptr &&
        marker_blend != nullptr && marker_depth != nullptr &&
        marker_raster != nullptr) {
        const float green[4] = {0.0f, 1.0f, 0.0f, 1.0f};
        const float black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        context->ClearRenderTargetView(source_rtv, green);
        ID3D11RenderTargetView* no_rtv[1] = {nullptr};
        context->OMSetRenderTargets(1, no_rtv, nullptr);
        context->OMSetRenderTargetsAndUnorderedAccessViews(
            1, &target_rtv, dsv, 1, 1, &uav, nullptr);
        context->ClearRenderTargetView(target_rtv, black);
        context->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, 1.0f, 0);
        context->PSSetShaderResources(0, 1, &marker_srv);
        context->VSSetShader(marker_vs, nullptr, 0);
        context->PSSetShader(marker_ps, nullptr, 0);
        context->OMSetBlendState(marker_blend, marker_blend_factor,
                                 marker_sample_mask);
        context->OMSetDepthStencilState(marker_depth, 7);
        context->RSSetState(marker_raster);
        context->SetPredication(predicate, TRUE);
        const D3D11_VIEWPORT viewports[2] = {
            {0.0f, 0.0f, 16.0f, 16.0f, 0.0f, 1.0f},
            {0.0f, 0.0f, 8.0f, 8.0f, 0.0f, 1.0f}};
        context->RSSetViewports(2, viewports);
        const D3D11_RECT scissors[2] = {
            {0, 0, 16, 16}, {0, 0, 8, 8}};
        context->RSSetScissorRects(2, scissors);

        std::string error;
        CHECK(vultra::translate::detail::BlitColorTextureToRtv(
            device, context, target_rtv, source, 16, 16, &error));
        CHECK(error.empty());

        ID3D11ShaderResourceView* restored_srv = nullptr;
        context->PSGetShaderResources(0, 1, &restored_srv);
        CHECK(restored_srv == marker_srv);
        if (restored_srv != nullptr) restored_srv->Release();

        ID3D11RenderTargetView* restored_rtv = nullptr;
        ID3D11DepthStencilView* restored_dsv = nullptr;
        ID3D11UnorderedAccessView* restored_uav = nullptr;
        context->OMGetRenderTargetsAndUnorderedAccessViews(
            1, &restored_rtv, &restored_dsv, 1, 1, &restored_uav);
        CHECK(restored_rtv == target_rtv);
        CHECK(restored_dsv == dsv);
        CHECK(restored_uav == uav);
        if (restored_rtv != nullptr) restored_rtv->Release();
        if (restored_dsv != nullptr) restored_dsv->Release();
        if (restored_uav != nullptr) restored_uav->Release();

        ID3D11BlendState* restored_blend = nullptr;
        FLOAT restored_blend_factor[4] = {};
        UINT restored_sample_mask = 0;
        context->OMGetBlendState(&restored_blend, restored_blend_factor,
                                 &restored_sample_mask);
        CHECK(restored_blend == marker_blend);
        CHECK(restored_blend_factor[0] == 0.25f);
        CHECK_EQ(restored_sample_mask, marker_sample_mask);
        if (restored_blend != nullptr) restored_blend->Release();

        ID3D11DepthStencilState* restored_depth = nullptr;
        UINT restored_stencil_ref = 0;
        context->OMGetDepthStencilState(&restored_depth,
                                        &restored_stencil_ref);
        CHECK(restored_depth == marker_depth);
        CHECK_EQ(restored_stencil_ref, 7u);
        if (restored_depth != nullptr) restored_depth->Release();

        ID3D11RasterizerState* restored_raster = nullptr;
        context->RSGetState(&restored_raster);
        CHECK(restored_raster == marker_raster);
        if (restored_raster != nullptr) restored_raster->Release();

        ID3D11Predicate* restored_predicate = nullptr;
        BOOL restored_predicate_value = FALSE;
        context->GetPredication(&restored_predicate,
                                &restored_predicate_value);
        CHECK(restored_predicate == predicate);
        CHECK(restored_predicate_value == TRUE);
        if (restored_predicate != nullptr) restored_predicate->Release();
        // The predicate was never issued, so leaving it enabled would suppress
        // the resolve and the readback used to inspect the blit result.
        context->SetPredication(nullptr, FALSE);

        UINT viewport_count = 2;
        D3D11_VIEWPORT restored_viewports[2] = {};
        context->RSGetViewports(&viewport_count, restored_viewports);
        CHECK_EQ(viewport_count, 2u);
        CHECK(restored_viewports[0].Width == 16.0f);
        CHECK(restored_viewports[1].Width == 8.0f);

        UINT scissor_count = 2;
        D3D11_RECT restored_scissors[2] = {};
        context->RSGetScissorRects(&scissor_count, restored_scissors);
        CHECK_EQ(scissor_count, 2u);
        CHECK_EQ(restored_scissors[1].right, 8L);

        ID3D11VertexShader* restored_vs = nullptr;
        context->VSGetShader(&restored_vs, nullptr, nullptr);
        CHECK(restored_vs == marker_vs);
        if (restored_vs != nullptr) restored_vs->Release();
        ID3D11PixelShader* restored_ps = nullptr;
        context->PSGetShader(&restored_ps, nullptr, nullptr);
        CHECK(restored_ps == marker_ps);
        if (restored_ps != nullptr) restored_ps->Release();

        D3D11_TEXTURE2D_DESC resolve_desc = target_desc;
        resolve_desc.SampleDesc.Count = 1;
        resolve_desc.BindFlags = 0;
        ID3D11Texture2D* resolved = nullptr;
        CHECK(SUCCEEDED(
            device->CreateTexture2D(&resolve_desc, nullptr, &resolved)));
        D3D11_TEXTURE2D_DESC staging_desc = resolve_desc;
        staging_desc.Usage = D3D11_USAGE_STAGING;
        staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ID3D11Texture2D* staging = nullptr;
        CHECK(SUCCEEDED(
            device->CreateTexture2D(&staging_desc, nullptr, &staging)));
        if (resolved != nullptr && staging != nullptr) {
            context->ResolveSubresource(resolved, 0, target, 0,
                                        target_desc.Format);
            context->CopyResource(staging, resolved);
            context->Flush();
            D3D11_MAPPED_SUBRESOURCE mapped{};
            const HRESULT map_hr =
                context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped);
            CHECK(SUCCEEDED(map_hr));
            if (SUCCEEDED(map_hr)) {
                const auto* pixel =
                    static_cast<const unsigned char*>(mapped.pData);
                CHECK_EQ(pixel[0], 0);
                CHECK_EQ(pixel[1], 255);
                CHECK_EQ(pixel[2], 0);
                CHECK_EQ(pixel[3], 255);
                context->Unmap(staging, 0);
            }
        }
        if (staging != nullptr) staging->Release();
        if (resolved != nullptr) resolved->Release();

        // Zero viewports/scissors is a legal bound state; the blit sets its
        // own during the draw and must restore "none bound".
        context->RSSetViewports(0, nullptr);
        context->RSSetScissorRects(0, nullptr);
        std::string no_viewport_error;
        CHECK(vultra::translate::detail::BlitColorTextureToRtv(
            device, context, target_rtv, source, 16, 16,
            &no_viewport_error));
        CHECK(no_viewport_error.empty());
        UINT restored_viewport_count = 1;
        D3D11_VIEWPORT restored_zero_viewport[1] = {};
        context->RSGetViewports(&restored_viewport_count,
                                restored_zero_viewport);
        CHECK_EQ(restored_viewport_count, 0u);
        UINT restored_scissor_count = 1;
        D3D11_RECT restored_zero_scissor[1] = {};
        context->RSGetScissorRects(&restored_scissor_count,
                                   restored_zero_scissor);
        CHECK_EQ(restored_scissor_count, 0u);
    }

    if (marker_raster != nullptr) marker_raster->Release();
    if (marker_depth != nullptr) marker_depth->Release();
    if (marker_blend != nullptr) marker_blend->Release();
    if (marker_ps != nullptr) marker_ps->Release();
    if (marker_vs != nullptr) marker_vs->Release();
    if (predicate != nullptr) predicate->Release();
    if (dsv != nullptr) dsv->Release();
    if (depth_texture != nullptr) depth_texture->Release();
    if (uav != nullptr) uav->Release();
    if (uav_texture != nullptr) uav_texture->Release();
    if (marker_srv != nullptr) marker_srv->Release();
    if (marker != nullptr) marker->Release();
    if (source_rtv != nullptr) source_rtv->Release();
    if (source != nullptr) source->Release();
    if (target_rtv != nullptr) target_rtv->Release();
    if (target != nullptr) target->Release();
    context->Release();
    device->Release();
    FreeLibrary(d3d11);
}

VULTRA_TEST(aperture_sprite_blit_requires_sole_bound_target) {
    HMODULE d3d11 = LoadLibraryW(L"d3d11.dll");
    CHECK(d3d11 != nullptr);
    if (d3d11 == nullptr) return;
    using CreateDeviceFn = HRESULT(WINAPI*)(
        IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT,
        const D3D_FEATURE_LEVEL*, UINT, UINT, ID3D11Device**,
        D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
    const auto create_device = reinterpret_cast<CreateDeviceFn>(
        GetProcAddress(d3d11, "D3D11CreateDevice"));
    CHECK(create_device != nullptr);
    if (create_device == nullptr) {
        FreeLibrary(d3d11);
        return;
    }
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    const D3D_FEATURE_LEVEL requested_levels[] = {D3D_FEATURE_LEVEL_11_0};
    CHECK(SUCCEEDED(create_device(
        nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, requested_levels,
        ARRAYSIZE(requested_levels), D3D11_SDK_VERSION, &device, &level,
        &context)));
    CHECK(device != nullptr);
    CHECK(context != nullptr);
    if (device == nullptr || context == nullptr) {
        if (context != nullptr) context->Release();
        if (device != nullptr) device->Release();
        FreeLibrary(d3d11);
        return;
    }
    D3D11_TEXTURE2D_DESC target_desc{};
    target_desc.Width = 8;
    target_desc.Height = 8;
    target_desc.MipLevels = 1;
    target_desc.ArraySize = 1;
    target_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    target_desc.SampleDesc.Count = 1;
    target_desc.Usage = D3D11_USAGE_DEFAULT;
    target_desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    ID3D11Texture2D* target = nullptr;
    ID3D11RenderTargetView* target_rtv = nullptr;
    CHECK(SUCCEEDED(device->CreateTexture2D(&target_desc, nullptr, &target)));
    if (target != nullptr) {
        CHECK(SUCCEEDED(
            device->CreateRenderTargetView(target, nullptr, &target_rtv)));
    }
    D3D11_TEXTURE2D_DESC source_desc = target_desc;
    source_desc.BindFlags =
        D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    ID3D11Texture2D* source = nullptr;
    CHECK(SUCCEEDED(device->CreateTexture2D(&source_desc, nullptr, &source)));
    D3D11_TEXTURE2D_DESC uav_desc{};
    uav_desc.Width = 4;
    uav_desc.Height = 4;
    uav_desc.MipLevels = 1;
    uav_desc.ArraySize = 1;
    uav_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    uav_desc.SampleDesc.Count = 1;
    uav_desc.Usage = D3D11_USAGE_DEFAULT;
    uav_desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    ID3D11Texture2D* uav_texture = nullptr;
    ID3D11UnorderedAccessView* uav = nullptr;
    CHECK(SUCCEEDED(
        device->CreateTexture2D(&uav_desc, nullptr, &uav_texture)));
    if (uav_texture != nullptr) {
        CHECK(SUCCEEDED(
            device->CreateUnorderedAccessView(uav_texture, nullptr, &uav)));
    }
    if (target_rtv != nullptr && source != nullptr && uav != nullptr) {
        context->OMSetRenderTargetsAndUnorderedAccessViews(
            0, nullptr, nullptr, 0, 1, &uav, nullptr);
        std::string error;
        CHECK(!vultra::translate::detail::BlitColorTextureToRtv(
            device, context, target_rtv, source, 8, 8, &error));
        CHECK(error.find("sole bound render target") != std::string::npos);
        ID3D11UnorderedAccessView* restored_uav = nullptr;
        context->OMGetRenderTargetsAndUnorderedAccessViews(
            0, nullptr, nullptr, 0, 1, &restored_uav);
        CHECK(restored_uav == uav);
        if (restored_uav != nullptr) restored_uav->Release();
        ID3D11RenderTargetView* restored_rtv = nullptr;
        ID3D11DepthStencilView* restored_dsv = nullptr;
        context->OMGetRenderTargets(1, &restored_rtv, &restored_dsv);
        CHECK(restored_rtv == nullptr);
        if (restored_rtv != nullptr) restored_rtv->Release();
        if (restored_dsv != nullptr) restored_dsv->Release();
    }
    if (uav != nullptr) uav->Release();
    if (uav_texture != nullptr) uav_texture->Release();
    if (source != nullptr) source->Release();
    if (target_rtv != nullptr) target_rtv->Release();
    if (target != nullptr) target->Release();
    context->Release();
    device->Release();
    FreeLibrary(d3d11);
}

VULTRA_TEST(aperture_sprite_blit_rejects_non_slot_zero_states) {
    HMODULE d3d11 = LoadLibraryW(L"d3d11.dll");
    CHECK(d3d11 != nullptr);
    if (d3d11 == nullptr) return;
    using CreateDeviceFn = HRESULT(WINAPI*)(
        IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT,
        const D3D_FEATURE_LEVEL*, UINT, UINT, ID3D11Device**,
        D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
    const auto create_device = reinterpret_cast<CreateDeviceFn>(
        GetProcAddress(d3d11, "D3D11CreateDevice"));
    CHECK(create_device != nullptr);
    if (create_device == nullptr) {
        FreeLibrary(d3d11);
        return;
    }
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    const D3D_FEATURE_LEVEL requested_levels[] = {D3D_FEATURE_LEVEL_11_0};
    CHECK(SUCCEEDED(create_device(
        nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, requested_levels,
        ARRAYSIZE(requested_levels), D3D11_SDK_VERSION, &device, &level,
        &context)));
    CHECK(device != nullptr);
    CHECK(context != nullptr);
    CHECK(level == D3D_FEATURE_LEVEL_11_0);
    if (device == nullptr || context == nullptr) {
        if (context != nullptr) context->Release();
        if (device != nullptr) device->Release();
        FreeLibrary(d3d11);
        return;
    }
    D3D11_TEXTURE2D_DESC target_desc{};
    target_desc.Width = 8;
    target_desc.Height = 8;
    target_desc.MipLevels = 1;
    target_desc.ArraySize = 1;
    target_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    target_desc.SampleDesc.Count = 1;
    target_desc.Usage = D3D11_USAGE_DEFAULT;
    target_desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    ID3D11Texture2D* target = nullptr;
    ID3D11RenderTargetView* target_rtv = nullptr;
    CHECK(SUCCEEDED(device->CreateTexture2D(&target_desc, nullptr, &target)));
    if (target != nullptr) {
        CHECK(SUCCEEDED(
            device->CreateRenderTargetView(target, nullptr, &target_rtv)));
    }
    ID3D11Texture2D* second_target = nullptr;
    ID3D11RenderTargetView* second_rtv = nullptr;
    CHECK(SUCCEEDED(
        device->CreateTexture2D(&target_desc, nullptr, &second_target)));
    if (second_target != nullptr) {
        CHECK(SUCCEEDED(
            device->CreateRenderTargetView(second_target, nullptr, &second_rtv)));
    }
    D3D11_TEXTURE2D_DESC source_desc = target_desc;
    source_desc.BindFlags =
        D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    ID3D11Texture2D* source = nullptr;
    CHECK(SUCCEEDED(device->CreateTexture2D(&source_desc, nullptr, &source)));
    D3D11_TEXTURE2D_DESC uav_desc{};
    uav_desc.Width = 4;
    uav_desc.Height = 4;
    uav_desc.MipLevels = 1;
    uav_desc.ArraySize = 1;
    uav_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    uav_desc.SampleDesc.Count = 1;
    uav_desc.Usage = D3D11_USAGE_DEFAULT;
    uav_desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    ID3D11Texture2D* uav_texture = nullptr;
    ID3D11UnorderedAccessView* uav = nullptr;
    CHECK(SUCCEEDED(
        device->CreateTexture2D(&uav_desc, nullptr, &uav_texture)));
    if (uav_texture != nullptr) {
        CHECK(SUCCEEDED(
            device->CreateUnorderedAccessView(uav_texture, nullptr, &uav)));
    }
    if (target_rtv != nullptr && second_rtv != nullptr && source != nullptr &&
        uav != nullptr) {
        // Two bound RTVs: the blit must fail closed and leave both bound.
        ID3D11RenderTargetView* both[2] = {target_rtv, second_rtv};
        context->OMSetRenderTargets(2, both, nullptr);
        std::string error;
        CHECK(!vultra::translate::detail::BlitColorTextureToRtv(
            device, context, target_rtv, source, 8, 8, &error));
        CHECK(error.find("sole bound render target") != std::string::npos);
        ID3D11RenderTargetView* restored[2] = {};
        ID3D11DepthStencilView* restored_dsv = nullptr;
        context->OMGetRenderTargets(2, restored, &restored_dsv);
        CHECK(restored[0] == target_rtv);
        CHECK(restored[1] == second_rtv);
        if (restored[0] != nullptr) restored[0]->Release();
        if (restored[1] != nullptr) restored[1]->Release();
        if (restored_dsv != nullptr) restored_dsv->Release();

        // A sole non-null RTV in slot 1 must also fail closed.
        ID3D11RenderTargetView* gap[2] = {nullptr, second_rtv};
        context->OMSetRenderTargets(2, gap, nullptr);
        error.clear();
        CHECK(!vultra::translate::detail::BlitColorTextureToRtv(
            device, context, second_rtv, source, 8, 8, &error));
        CHECK(error.find("sole bound render target") != std::string::npos);
        ID3D11RenderTargetView* restored_gap[2] = {};
        ID3D11DepthStencilView* gap_dsv = nullptr;
        context->OMGetRenderTargets(2, restored_gap, &gap_dsv);
        CHECK(restored_gap[0] == nullptr);
        CHECK(restored_gap[1] == second_rtv);
        if (restored_gap[0] != nullptr) restored_gap[0]->Release();
        if (restored_gap[1] != nullptr) restored_gap[1]->Release();
        if (gap_dsv != nullptr) gap_dsv->Release();

        // A high-slot UAV must survive a successful blit unchanged.
        context->OMSetRenderTargetsAndUnorderedAccessViews(
            1, &target_rtv, nullptr, 3, 1, &uav, nullptr);
        error.clear();
        CHECK(vultra::translate::detail::BlitColorTextureToRtv(
            device, context, target_rtv, source, 8, 8, &error));
        CHECK(error.empty());
        ID3D11RenderTargetView* after_rtv = nullptr;
        ID3D11DepthStencilView* after_dsv = nullptr;
        ID3D11UnorderedAccessView* after_uav = nullptr;
        context->OMGetRenderTargetsAndUnorderedAccessViews(
            1, &after_rtv, &after_dsv, 3, 1, &after_uav);
        CHECK(after_rtv == target_rtv);
        CHECK(after_uav == uav);
        if (after_rtv != nullptr) after_rtv->Release();
        if (after_dsv != nullptr) after_dsv->Release();
        if (after_uav != nullptr) after_uav->Release();
    }
    if (uav != nullptr) uav->Release();
    if (uav_texture != nullptr) uav_texture->Release();
    if (source != nullptr) source->Release();
    if (second_rtv != nullptr) second_rtv->Release();
    if (second_target != nullptr) second_target->Release();
    if (target_rtv != nullptr) target_rtv->Release();
    if (target != nullptr) target->Release();
    context->Release();
    device->Release();
    FreeLibrary(d3d11);
}

VULTRA_TEST(texture_readback_reads_the_requested_subresource) {
    HMODULE d3d11 = LoadLibraryW(L"d3d11.dll");
    CHECK(d3d11 != nullptr);
    if (d3d11 == nullptr) return;
    using CreateDeviceFn = HRESULT(WINAPI*)(
        IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT,
        const D3D_FEATURE_LEVEL*, UINT, UINT, ID3D11Device**,
        D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
    const auto create_device = reinterpret_cast<CreateDeviceFn>(
        GetProcAddress(d3d11, "D3D11CreateDevice"));
    CHECK(create_device != nullptr);
    if (create_device == nullptr) {
        FreeLibrary(d3d11);
        return;
    }
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    const D3D_FEATURE_LEVEL requested_levels[] = {D3D_FEATURE_LEVEL_11_0};
    CHECK(SUCCEEDED(create_device(
        nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, requested_levels,
        ARRAYSIZE(requested_levels), D3D11_SDK_VERSION, &device, &level,
        &context)));
    if (device == nullptr || context == nullptr) {
        if (context != nullptr) context->Release();
        if (device != nullptr) device->Release();
        FreeLibrary(d3d11);
        return;
    }
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = 8;
    desc.Height = 8;
    desc.MipLevels = 2;
    desc.ArraySize = 2;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    // Subresource order is mip + slice * MipLevels.
    std::vector<uint8_t> slice0(8 * 8 * 4, 0x11);
    std::vector<uint8_t> slice1(8 * 8 * 4, 0x22);
    std::vector<uint8_t> mip1_slice0(4 * 4 * 4, 0x44);
    std::vector<uint8_t> mip1_slice1(4 * 4 * 4, 0x33);
    const D3D11_SUBRESOURCE_DATA initial[4] = {
        {slice0.data(), 8 * 4, 0},
        {mip1_slice0.data(), 4 * 4, 0},
        {slice1.data(), 8 * 4, 0},
        {mip1_slice1.data(), 4 * 4, 0}};
    ID3D11Texture2D* texture = nullptr;
    CHECK(SUCCEEDED(device->CreateTexture2D(&desc, initial, &texture)));
    if (texture != nullptr) {
        const auto check_readback = [&context, texture](uint32_t mip, uint32_t slice,
                                                        uint8_t expected) {
            vultra::translate::detail::TextureReadback readback;
            if (!vultra::translate::detail::PrepareTextureReadback(
                    context, texture, DXGI_FORMAT_R8G8B8A8_UNORM, &readback, mip,
                    slice)) {
                return false;
            }
            const auto directory =
                std::filesystem::temp_directory_path() /
                ("vultra-readback-" + std::to_string(GetCurrentProcessId()) + "-" +
                 std::to_string(mip) + "-" + std::to_string(slice) + ".bin");
            const bool written = vultra::translate::detail::ReadTextureReadback(
                context, &readback, directory.wstring());
            vultra::translate::detail::ReleaseTextureReadback(&readback);
            if (!written) return false;
            std::ifstream input(directory, std::ios::binary);
            std::vector<uint8_t> bytes(std::istreambuf_iterator<char>(input), {});
            std::error_code ec;
            std::filesystem::remove(directory, ec);
            return !bytes.empty() &&
                   std::all_of(bytes.begin(), bytes.end(),
                               [expected](uint8_t value) { return value == expected; });
        };
        CHECK(check_readback(0, 0, 0x11));
        CHECK(check_readback(0, 1, 0x22));
        CHECK(check_readback(1, 1, 0x33));
    }
    if (texture != nullptr) texture->Release();
    context->Release();
    device->Release();
    FreeLibrary(d3d11);
}

VULTRA_TEST(read_texture_data_captures_array_cube_and_3d_views) {
    HMODULE d3d11 = LoadLibraryW(L"d3d11.dll");
    CHECK(d3d11 != nullptr);
    if (d3d11 == nullptr) return;
    using CreateDeviceFn = HRESULT(WINAPI*)(
        IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT,
        const D3D_FEATURE_LEVEL*, UINT, UINT, ID3D11Device**,
        D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
    const auto create_device = reinterpret_cast<CreateDeviceFn>(
        GetProcAddress(d3d11, "D3D11CreateDevice"));
    CHECK(create_device != nullptr);
    if (create_device == nullptr) {
        FreeLibrary(d3d11);
        return;
    }
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    const D3D_FEATURE_LEVEL requested_levels[] = {D3D_FEATURE_LEVEL_11_0};
    CHECK(SUCCEEDED(create_device(
        nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, requested_levels,
        ARRAYSIZE(requested_levels), D3D11_SDK_VERSION, &device, &level,
        &context)));
    if (device == nullptr || context == nullptr) {
        if (context != nullptr) context->Release();
        if (device != nullptr) device->Release();
        FreeLibrary(d3d11);
        return;
    }
    const auto solid_slice = [](std::vector<uint8_t>* bytes, uint8_t value) {
        bytes->assign(4 * 4 * 4, value);
    };
    // 2D array: two slices, captured slice-major.
    {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = 4;
        desc.Height = 4;
        desc.MipLevels = 1;
        desc.ArraySize = 2;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        std::vector<uint8_t> slice0;
        std::vector<uint8_t> slice1;
        solid_slice(&slice0, 0x11);
        solid_slice(&slice1, 0x22);
        const D3D11_SUBRESOURCE_DATA initial[2] = {
            {slice0.data(), 16, 0}, {slice1.data(), 16, 0}};
        ID3D11Texture2D* texture = nullptr;
        CHECK(SUCCEEDED(device->CreateTexture2D(&desc, initial, &texture)));
        ID3D11ShaderResourceView* srv = nullptr;
        if (texture != nullptr) {
            D3D11_SHADER_RESOURCE_VIEW_DESC srv_desc{};
            srv_desc.Format = desc.Format;
            srv_desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
            srv_desc.Texture2DArray.MostDetailedMip = 0;
            srv_desc.Texture2DArray.MipLevels = 1;
            srv_desc.Texture2DArray.ArraySize = 2;
            CHECK(SUCCEEDED(device->CreateShaderResourceView(texture, &srv_desc, &srv)));
        }
        if (srv != nullptr) {
            vultra::translate::detail::CapturedTextureData data;
            CHECK(vultra::translate::detail::ReadTextureData(context, srv, &data));
            CHECK_EQ(data.width, 4u);
            CHECK_EQ(data.height, 4u);
            CHECK_EQ(data.mips, 1u);
            CHECK_EQ(data.pixels.size(), static_cast<size_t>(2 * 4 * 4 * 4));
            CHECK_EQ(data.chain.size(), static_cast<size_t>(2 * 4 * 4 * 4));
            CHECK(data.chain[0] == 0x11);
            CHECK(data.chain[4 * 4 * 4] == 0x22);
        }
        if (srv != nullptr) srv->Release();
        if (texture != nullptr) texture->Release();
    }
    // Cube: six faces, captured face-major.
    {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = 4;
        desc.Height = 4;
        desc.MipLevels = 1;
        desc.ArraySize = 6;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        desc.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE;
        std::vector<std::vector<uint8_t>> faces(6);
        D3D11_SUBRESOURCE_DATA initial[6] = {};
        for (size_t face = 0; face < faces.size(); ++face) {
            solid_slice(&faces[face], static_cast<uint8_t>(0x30 + face));
            initial[face] = {faces[face].data(), 16, 0};
        }
        ID3D11Texture2D* texture = nullptr;
        CHECK(SUCCEEDED(device->CreateTexture2D(&desc, initial, &texture)));
        ID3D11ShaderResourceView* srv = nullptr;
        if (texture != nullptr) {
            D3D11_SHADER_RESOURCE_VIEW_DESC srv_desc{};
            srv_desc.Format = desc.Format;
            srv_desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
            srv_desc.TextureCube.MostDetailedMip = 0;
            srv_desc.TextureCube.MipLevels = 1;
            CHECK(SUCCEEDED(device->CreateShaderResourceView(texture, &srv_desc, &srv)));
        }
        if (srv != nullptr) {
            vultra::translate::detail::CapturedTextureData data;
            CHECK(vultra::translate::detail::ReadTextureData(context, srv, &data));
            CHECK_EQ(data.chain.size(), static_cast<size_t>(6 * 4 * 4 * 4));
            for (size_t face = 0; face < 6; ++face) {
                CHECK(data.chain[face * 4 * 4 * 4] == static_cast<uint8_t>(0x30 + face));
            }
        }
        if (srv != nullptr) srv->Release();
        if (texture != nullptr) texture->Release();
    }
    // 3D: two depth slices, captured slice-major.
    {
        D3D11_TEXTURE3D_DESC desc{};
        desc.Width = 4;
        desc.Height = 4;
        desc.Depth = 2;
        desc.MipLevels = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        std::vector<uint8_t> slice0;
        std::vector<uint8_t> slice1;
        solid_slice(&slice0, 0x33);
        solid_slice(&slice1, 0x44);
        std::vector<uint8_t> volume = slice0;
        volume.insert(volume.end(), slice1.begin(), slice1.end());
        const D3D11_SUBRESOURCE_DATA initial = {volume.data(), 16, 64};
        ID3D11Texture3D* texture = nullptr;
        CHECK(SUCCEEDED(device->CreateTexture3D(&desc, &initial, &texture)));
        ID3D11ShaderResourceView* srv = nullptr;
        if (texture != nullptr) {
            D3D11_SHADER_RESOURCE_VIEW_DESC srv_desc{};
            srv_desc.Format = desc.Format;
            srv_desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE3D;
            srv_desc.Texture3D.MostDetailedMip = 0;
            srv_desc.Texture3D.MipLevels = 1;
            CHECK(SUCCEEDED(device->CreateShaderResourceView(texture, &srv_desc, &srv)));
        }
        if (srv != nullptr) {
            vultra::translate::detail::CapturedTextureData data;
            CHECK(vultra::translate::detail::ReadTextureData(context, srv, &data));
            CHECK_EQ(data.chain.size(), static_cast<size_t>(2 * 4 * 4 * 4));
            CHECK(data.chain[0] == 0x33);
            CHECK(data.chain[4 * 4 * 4] == 0x44);
        }
        if (srv != nullptr) srv->Release();
        if (texture != nullptr) texture->Release();
    }
    context->Release();
    device->Release();
    FreeLibrary(d3d11);
}

VULTRA_TEST(depth_background_replay_requires_captured_streams) {
    namespace fs = std::filesystem;
    const auto directory =
        fs::temp_directory_path() /
        ("vultra-depth-reject-" + std::to_string(GetCurrentProcessId()) + "-" +
         vultra::paths::TimestampForFilename());
    std::error_code ec;
    fs::remove_all(directory, ec);
    fs::create_directories(directory, ec);
    CHECK(!ec);
    const std::string manifest =
        "draw_index=2 type=DrawIndexed index_count=6 start_index=0 base_vertex=0 "
        "vertex_count=0 start_vertex=0 stride=12 vb_offset=0 vb_bytes=48 ib_format=57 "
        "ib_offset=0 ib_bytes=12 input_elements=14 viewport=0,0,1920x1080 topology=4 "
        "rtv_format=28 rtv_width=1920 rtv_height=1080 rtv_samples=1 rtv_ok=1 blend=1 "
        "write_mask=15 src_blend=2 dest_blend=6 blend_op=1 src_blend_alpha=2 "
        "dest_blend_alpha=6 blend_op_alpha=1 blend_factor=1.000,1.000,1.000,1.000 "
        "depth=1 depth_write=0 depth_func=7 dsv_ok=1 depth_format=20 depth_width=1920 "
        "depth_height=1080 depth_samples=1 depth_read_only=0 depth_mip_slice=0 stencil=0 fill=3 cull=1 texture_ok=1 "
        "texture_format=77 texture_width=2048 texture_height=1024 texture_mips=12 "
        "texture_srv_most=0 texture_srv_mips=12 "
        "sampler_ok=1 sampler_filter=21 address_u=3 address_v=3 address_w=3 max_aniso=0 "
        "min_lod=0.000 max_lod=15.000 vs=0x9d5a11256c26965a ps=0xd8e97a3256713781\n";
    CHECK(vultra::platform::WriteTextFile(directory / "manifest.txt", manifest));
    CHECK(vultra::platform::WriteTextFile(
        directory / "input_layout.txt",
        "semantic=POSITION semantic_index=0 format=6 slot=0 offset=0 classification=0 "
        "step=0\nsemantic=COLOR semantic_index=0 format=28 slot=2 offset=4 "
        "classification=0 step=0\nsemantic=TEXCOORD semantic_index=0 format=16 slot=1 "
        "offset=0 classification=0 step=0\n"));
    const auto result =
        vultra::translate::RunCapturedDrawReplay(directory.string(), false);
    CHECK_EQ(result.outcome, std::string("unsupported-capture"));
    CHECK(result.error.find("vb_slots.txt") != std::string::npos);
    fs::remove_all(directory, ec);
}

VULTRA_TEST(color_replay_rejects_foreign_shaders) {
    namespace fs = std::filesystem;
    const auto directory =
        fs::temp_directory_path() /
        ("vultra-color-shaders-" + std::to_string(GetCurrentProcessId()) + "-" +
         vultra::paths::TimestampForFilename());
    std::error_code ec;
    fs::remove_all(directory, ec);
    fs::create_directories(directory, ec);
    CHECK(!ec);
    const std::string manifest =
        "draw_index=0 type=DrawIndexed index_count=3 start_index=0 base_vertex=0 "
        "stride=28 vb_offset=0 vb_bytes=56 ib_format=57 ib_offset=0 ib_bytes=6 "
        "input_elements=2 viewport=0,0,4x2 topology=4 rtv_format=29 rtv_width=4 "
        "rtv_height=2 rtv_samples=1 rtv_ok=1 blend=0 write_mask=15 src_blend=2 "
        "dest_blend=1 blend_op=1 src_blend_alpha=2 dest_blend_alpha=1 blend_op_alpha=1 "
        "depth=0 depth_write=1 depth_func=2 fill=3 cull=1 texture_ok=0 "
        "vs=0x0000000000000011 ps=0x0000000000000022\n";
    CHECK(vultra::platform::WriteTextFile(directory / "manifest.txt", manifest));
    CHECK(vultra::platform::WriteTextFile(
        directory / "input_layout.txt",
        "semantic=position semantic_index=0 format=6 slot=0 offset=0 classification=0 "
        "step=0\nsemantic=color semantic_index=0 format=2 slot=0 offset=12 "
        "classification=0 step=0\n"));
    const auto write_bytes = [&directory](const char* name, size_t size, char fill) {
        std::ofstream out(directory / name, std::ios::binary);
        std::vector<char> bytes(size, fill);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        return out.good();
    };
    CHECK(write_bytes("vb.bin", 56, 0x00));
    CHECK(write_bytes("ib.bin", 6, 0x00));
    CHECK(write_bytes("rtv_before.bin", 4 * 2 * 4, 0x00));
    CHECK(write_bytes("rtv_after.bin", 4 * 2 * 4, 0x00));
    const auto result =
        vultra::translate::RunCapturedDrawReplay(directory.string(), false);
    CHECK_EQ(result.outcome, std::string("unsupported-shaders"));
    CHECK(result.error.find("hashes") != std::string::npos);
    fs::remove_all(directory, ec);
}

VULTRA_TEST(draw_replay_accepts_array_cube_and_3d_texture_slots) {
    namespace fs = std::filesystem;
    const auto directory =
        fs::temp_directory_path() /
        ("vultra-slot-dims-" + std::to_string(GetCurrentProcessId()) + "-" +
         vultra::paths::TimestampForFilename());
    std::error_code ec;
    fs::remove_all(directory, ec);
    fs::create_directories(directory, ec);
    CHECK(!ec);
    const std::string manifest =
        "draw_index=0 type=DrawIndexed index_count=3 start_index=0 base_vertex=0 "
        "stride=36 vb_offset=0 vb_bytes=72 ib_format=57 ib_offset=0 ib_bytes=6 "
        "input_elements=3 viewport=0,0,4x2 topology=4 rtv_format=29 rtv_width=4 "
        "rtv_height=2 rtv_samples=1 rtv_ok=1 blend=0 write_mask=15 src_blend=2 "
        "dest_blend=1 blend_op=1 src_blend_alpha=2 dest_blend_alpha=1 blend_op_alpha=1 "
        "depth=0 depth_write=1 depth_func=2 fill=3 cull=1 texture_ok=1 "
        "texture_format=28 texture_width=4 texture_height=4 texture_mips=1 "
        "texture_srv_most=0 texture_srv_mips=1 sampler_ok=1 sampler_filter=20 "
        "address_u=1 address_v=1 address_w=1 max_aniso=0 min_lod=0.000 max_lod=16.000 "
        "vs=0x0000000000000011 ps=0x0000000000000022\n";
    CHECK(vultra::platform::WriteTextFile(directory / "manifest.txt", manifest));
    CHECK(vultra::platform::WriteTextFile(
        directory / "input_layout.txt",
        "semantic=position semantic_index=0 format=6 slot=0 offset=0 classification=0 "
        "step=0\nsemantic=color semantic_index=0 format=2 slot=0 offset=12 "
        "classification=0 step=0\nsemantic=texcoord semantic_index=0 format=16 slot=0 "
        "offset=28 classification=0 step=0\n"));
    const auto write_bytes = [&directory](const char* name, size_t size, char fill) {
        std::ofstream out(directory / name, std::ios::binary);
        std::vector<char> bytes(size, fill);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        return out.good();
    };
    CHECK(write_bytes("vb.bin", 72, 0x00));
    CHECK(write_bytes("ib.bin", 6, 0x00));
    CHECK(write_bytes("rtv_before.bin", 4 * 2 * 4, 0x00));
    CHECK(write_bytes("rtv_after.bin", 4 * 2 * 4, 0x00));
    CHECK(write_bytes("texture_slot0.bin", 4 * 4 * 4, 0x00));
    CHECK(write_bytes("texture_slot1.bin", 6 * 4 * 4 * 4, 0x00));
    CHECK(write_bytes("texture_slot2.bin", 2 * 4 * 4 * 4, 0x00));
    CHECK(write_bytes("texture_slot3.bin", 2 * 4 * 4 * 4, 0x00));
    const std::string slots =
        "slot=0 ok=1 format=28 width=4 height=4 mips=1 srv_most=0 srv_mips=1 dim=4 "
        "array=1 samples=1 file=texture_slot0.bin chain=texture_slot0_chain.bin\n"
        "slot=1 ok=1 format=28 width=4 height=4 mips=1 srv_most=0 srv_mips=1 dim=9 "
        "array=6 samples=1 file=texture_slot1.bin chain=texture_slot1_chain.bin\n"
        "slot=2 ok=1 format=28 width=4 height=4 mips=1 srv_most=0 srv_mips=1 dim=8 "
        "array=1 samples=1 depth=2 file=texture_slot2.bin chain=texture_slot2_chain.bin\n"
        "slot=3 ok=1 format=28 width=4 height=4 mips=1 srv_most=0 srv_mips=1 dim=5 "
        "array=2 samples=1 file=texture_slot3.bin chain=texture_slot3_chain.bin\n";
    CHECK(vultra::platform::WriteTextFile(directory / "texture_slots.txt", slots));
    const auto accepted =
        vultra::translate::RunCapturedDrawReplay(directory.string(), false);
    CHECK_EQ(accepted.outcome, std::string("unsupported-shaders"));
    std::string no_depth = slots;
    const auto depth_token = no_depth.find(" depth=2");
    CHECK(depth_token != std::string::npos);
    no_depth.replace(depth_token, std::strlen(" depth=2"), "");
    CHECK(vultra::platform::WriteTextFile(directory / "texture_slots.txt", no_depth));
    const auto missing_depth =
        vultra::translate::RunCapturedDrawReplay(directory.string(), false);
    CHECK_EQ(missing_depth.outcome, std::string("unsupported-capture"));
    CHECK(missing_depth.error.find("3D texture slot") != std::string::npos);
    CHECK(vultra::platform::WriteTextFile(directory / "texture_slots.txt", slots));
    CHECK(write_bytes("texture_slot1.bin", 6 * 4 * 4 * 4 - 1, 0x00));
    const auto short_cube =
        vultra::translate::RunCapturedDrawReplay(directory.string(), false);
    CHECK_EQ(short_cube.outcome, std::string("unsupported-capture"));
    CHECK(short_cube.error.find("wrong size") != std::string::npos);
    fs::remove_all(directory, ec);
}

VULTRA_TEST(vgir_single_draw_dependency_graph) {
    namespace fs = std::filesystem;
    const auto directory =
        fs::temp_directory_path() /
        ("vultra-vgir-" + std::to_string(GetCurrentProcessId()) + "-" +
         vultra::paths::TimestampForFilename());
    std::error_code ec;
    fs::remove_all(directory, ec);
    fs::create_directories(directory, ec);
    CHECK(!ec);

    const std::string manifest =
        "draw_index=2 type=DrawIndexed index_count=6 start_index=0 base_vertex=0 "
        "vertex_count=0 start_vertex=0 stride=32 vb_offset=0 vb_bytes=64 ib_format=57 "
        "ib_offset=0 ib_bytes=12 input_elements=2 viewport=0,0,8x4 topology=4 "
        "rtv_format=29 rtv_width=8 rtv_height=4 rtv_ok=1 blend=0 write_mask=15 "
        "src_blend=2 dest_blend=1 blend_op=1 src_blend_alpha=2 dest_blend_alpha=1 "
        "blend_op_alpha=1 blend_factor=0.000,0.000,0.000,0.000 depth=1 depth_write=0 "
        "depth_func=8 dsv_ok=1 depth_format=20 depth_width=8 depth_height=4 "
        "depth_samples=1 stencil=0 fill=3 cull=1 texture_ok=1 texture_format=28 texture_width=4 "
        "texture_height=4 texture_mips=1 sampler_ok=1 sampler_filter=20 address_u=1 "
        "address_v=1 address_w=1 max_aniso=0 min_lod=0.000 max_lod=16.000 "
        "rtv_samples=4 vs=0x0000000000000011 ps=0x0000000000000022\n";
    CHECK(vultra::platform::WriteTextFile(directory / "manifest.txt", manifest));
    CHECK(vultra::platform::WriteTextFile(
        directory / "input_layout.txt",
        "semantic=position semantic_index=0 format=6 slot=0 offset=0 classification=0 "
        "step=0\nsemantic=color semantic_index=0 format=2 slot=0 offset=12 "
        "classification=0 step=0\n"));
    CHECK(vultra::platform::WriteTextFile(
        directory / "constant_buffers.txt",
        "stage=vs slot=0 bytes=48 file=vs_cb0.bin\n"));

    const auto write_bytes = [&directory](const char* name, size_t size, char fill) {
        std::ofstream out(directory / name, std::ios::binary);
        std::vector<char> bytes(size, fill);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        return out.good();
    };
    CHECK(write_bytes("vb.bin", 64, 0x5a));
    CHECK(write_bytes("ib.bin", 12, 0x5a));
    CHECK(write_bytes("texture.bin", 64, 0x5a));
    CHECK(write_bytes("vs_cb0.bin", 48, 0x5a));
    CHECK(write_bytes("rtv_before.bin", 8 * 4 * 4, 0x5a));
    CHECK(write_bytes("rtv_after.bin", 8 * 4 * 4, 0x33));
    CHECK(write_bytes("depth_before.bin", 8 * 4 * 8, 0x5a));
    CHECK(write_bytes("depth_after.bin", 8 * 4 * 8, 0x5a));

    const auto graph = vultra::translate::BuildVgirFromCapture(directory.string());
    CHECK(graph.valid);
    CHECK(graph.error.empty());
    CHECK_EQ(graph.passes.size(), static_cast<size_t>(1));
    CHECK_EQ(graph.resources.size(), static_cast<size_t>(6));
    CHECK_EQ(graph.passes[0].draw_type, std::string("DrawIndexed"));
    CHECK_EQ(graph.passes[0].topology, std::string("triangle-list"));
    CHECK(graph.passes[0].depth_test);
    CHECK(!graph.passes[0].depth_write);
    CHECK_EQ(graph.passes[0].depth_func, std::string("always"));
    CHECK_EQ(graph.passes[0].reads.size(), static_cast<size_t>(6));
    CHECK_EQ(graph.passes[0].writes.size(), static_cast<size_t>(1));
    CHECK_EQ(graph.passes[0].writes[0], std::string("rtv0"));
    CHECK_EQ(graph.passes[0].input_layout.size(), static_cast<size_t>(2));
    CHECK_EQ(graph.passes[0].input_layout[0].semantic, std::string("position"));

    const auto rtv = std::find_if(
        graph.resources.begin(), graph.resources.end(),
        [](const vultra::translate::VgirResource& resource) {
            return resource.id == "rtv0";
        });
    CHECK(rtv != graph.resources.end());
    CHECK_EQ(rtv->format, std::string("R8G8B8A8_UNORM_SRGB"));
    CHECK_EQ(rtv->samples, static_cast<uint32_t>(4));
    CHECK(rtv->resolved_on_capture);
    CHECK(rtv->changed);
    CHECK_EQ(rtv->bytes, static_cast<uint64_t>(8 * 4 * 4));
    CHECK(!rtv->before_checksum.empty());
    CHECK(rtv->before_checksum != rtv->after_checksum);

    const auto depth = std::find_if(
        graph.resources.begin(), graph.resources.end(),
        [](const vultra::translate::VgirResource& resource) {
            return resource.id == "depth0";
        });
    CHECK(depth != graph.resources.end());
    CHECK_EQ(depth->format, std::string("D32_FLOAT_S8X24_UINT"));
    CHECK_EQ(depth->width, static_cast<uint32_t>(8));
    CHECK_EQ(depth->height, static_cast<uint32_t>(4));
    CHECK_EQ(depth->bytes, static_cast<uint64_t>(8 * 4 * 8));
    CHECK(!depth->changed);
    CHECK_EQ(depth->before_checksum, depth->after_checksum);

    const auto vertex = std::find_if(
        graph.resources.begin(), graph.resources.end(),
        [](const vultra::translate::VgirResource& resource) {
            return resource.id == "vb0";
        });
    CHECK(vertex != graph.resources.end());
    CHECK_EQ(vertex->stride, static_cast<uint32_t>(32));
    CHECK_EQ(vertex->bytes, static_cast<uint64_t>(64));

    const std::string text = vultra::json::Serialize(
        vultra::translate::VgirToJson(graph, "build", "timestamp"), true);
    CHECK(text.find("vultra_vgir") != std::string::npos);
    CHECK(text.find("\"resolved_on_capture\": true") != std::string::npos);
    CHECK(text.find("\"changed\": true") != std::string::npos);
    CHECK(text.find("\"depth_test\": true") != std::string::npos);
    CHECK(text.find("\"cb_vs_0\"") != std::string::npos);
    CHECK(text.find("\"rtv0\"") != std::string::npos);
    CHECK(text.find("\"depth0\"") != std::string::npos);
    CHECK(text.find("\"access\": \"write\"") != std::string::npos);
    CHECK(text.find("0x") != std::string::npos);

    fs::remove_all(directory, ec);
}

VULTRA_TEST(vgir_rejects_missing_manifest) {
    namespace fs = std::filesystem;
    const auto directory =
        fs::temp_directory_path() /
        ("vultra-vgir-missing-" + std::to_string(GetCurrentProcessId()) + "-" +
         vultra::paths::TimestampForFilename());
    std::error_code ec;
    fs::remove_all(directory, ec);
    fs::create_directories(directory, ec);
    CHECK(!ec);
    const auto graph = vultra::translate::BuildVgirFromCapture(directory.string());
    CHECK(!graph.valid);
    CHECK(graph.error.find("manifest.txt") != std::string::npos);
    CHECK(graph.passes.empty());
    CHECK(graph.resources.empty());
    fs::remove_all(directory, ec);
}

VULTRA_TEST(vgir_rejects_incomplete_capture) {
    namespace fs = std::filesystem;
    const auto directory =
        fs::temp_directory_path() /
        ("vultra-vgir-incomplete-" + std::to_string(GetCurrentProcessId()) + "-" +
         vultra::paths::TimestampForFilename());
    std::error_code ec;
    fs::remove_all(directory, ec);
    fs::create_directories(directory, ec);
    CHECK(!ec);
    CHECK(vultra::platform::WriteTextFile(
        directory / "manifest.txt",
        "draw_index=1 type=DrawIndexed index_count=6 start_index=0 base_vertex=0 "
        "stride=24 vb_bytes=64 ib_format=57 ib_bytes=12 viewport=0,0,8x4 topology=4 "
        "rtv_format=28 rtv_width=8 rtv_height=4 rtv_ok=1 depth=0 depth_write=0 "
        "texture_ok=0 write_mask=15 vs=0x1 ps=0x2\n"));
    const auto graph = vultra::translate::BuildVgirFromCapture(directory.string());
    CHECK(!graph.valid);
    CHECK(graph.error.find("missing") != std::string::npos);
    fs::remove_all(directory, ec);
}

VULTRA_TEST(vgir_rejects_truncated_rtv) {
    namespace fs = std::filesystem;
    const auto directory =
        fs::temp_directory_path() /
        ("vultra-vgir-truncated-" + std::to_string(GetCurrentProcessId()) + "-" +
         vultra::paths::TimestampForFilename());
    std::error_code ec;
    fs::remove_all(directory, ec);
    fs::create_directories(directory, ec);
    CHECK(!ec);
    CHECK(vultra::platform::WriteTextFile(
        directory / "manifest.txt",
        "draw_index=1 type=DrawIndexed index_count=3 start_index=0 base_vertex=0 "
        "stride=24 vb_bytes=64 ib_format=57 ib_bytes=6 viewport=0,0,8x4 topology=4 "
        "rtv_format=28 rtv_width=8 rtv_height=4 rtv_ok=1 depth=0 depth_write=0 "
        "texture_ok=0 write_mask=15 vs=0x1 ps=0x2\n"));
    const auto write_bytes = [&directory](const char* name, size_t size, char fill) {
        std::ofstream out(directory / name, std::ios::binary);
        std::vector<char> bytes(size, fill);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        return out.good();
    };
    CHECK(write_bytes("vb.bin", 64, 0x00));
    CHECK(write_bytes("ib.bin", 6, 0x00));
    CHECK(write_bytes("rtv_before.bin", 1, 0x00));
    CHECK(write_bytes("rtv_after.bin", 8 * 4 * 4, 0x00));
    const auto graph = vultra::translate::BuildVgirFromCapture(directory.string());
    CHECK(!graph.valid);
    CHECK(graph.error.find("rtv_before.bin") != std::string::npos);
    fs::remove_all(directory, ec);
}

VULTRA_TEST(frame_capture_validation_checks_rtv_chain) {
    namespace fs = std::filesystem;
    const auto directory =
        fs::temp_directory_path() /
        ("vultra-frame-validate-" + std::to_string(GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(directory, ec);
    fs::create_directories(directory / "draw_2", ec);
    fs::create_directories(directory / "draw_3", ec);
    CHECK(!ec);
    const std::string manifest2 =
        "draw_index=2 type=DrawIndexed index_count=6 start_index=0 "
        "base_vertex=0 rtv_format=29 rtv_width=4 rtv_height=4 rtv_samples=4 "
        "rtv_ok=1 vs=0x6fcd67ae46a8a71f ps=0x919ce09b6e36b718\n";
    const std::string manifest3 =
        "draw_index=3 type=DrawIndexed index_count=6 start_index=0 "
        "base_vertex=0 rtv_format=29 rtv_width=4 rtv_height=4 rtv_samples=4 "
        "rtv_ok=1 vs=0x6fcd67ae46a8a71f ps=0x919ce09b6e36b718\n";
    CHECK(vultra::platform::WriteTextFile(
        directory / "frame.txt",
        "range=2-3\ndraw=2 dir=draw_2\ndraw=3 dir=draw_3\n"));
    CHECK(vultra::platform::WriteTextFile(
        directory / "draw_2" / "manifest.txt", manifest2));
    CHECK(vultra::platform::WriteTextFile(
        directory / "draw_3" / "manifest.txt", manifest3));
    const std::string before2(64, '\0');
    const std::string after2(64, '\x11');
    const std::string before3 = after2;
    const std::string after3(64, '\x22');
    CHECK(vultra::platform::WriteTextFile(
        directory / "draw_2" / "rtv_before.bin", before2));
    CHECK(vultra::platform::WriteTextFile(
        directory / "draw_2" / "rtv_after.bin", after2));
    CHECK(vultra::platform::WriteTextFile(
        directory / "draw_3" / "rtv_before.bin", before3));
    CHECK(vultra::platform::WriteTextFile(
        directory / "draw_3" / "rtv_after.bin", after3));

    auto result =
        vultra::translate::ValidateCapturedFrame(directory.string());
    CHECK(result.valid);
    CHECK_EQ(result.range_start, 2u);
    CHECK_EQ(result.range_end, 3u);
    CHECK_EQ(result.draw_count, 2u);
    CHECK_EQ(result.target_groups, 1u);
    CHECK_EQ(result.chained_pairs, 1u);
    CHECK_EQ(result.chain_mismatches, 0u);
    CHECK(result.first_before_checksum != 0);
    CHECK(result.last_after_checksum != 0);
    CHECK_EQ(result.draws[0].before_checksum,
             vultra::checksum::Fnv1a64(before2.data(), before2.size()));
    CHECK_EQ(result.draws[1].after_checksum,
             vultra::checksum::Fnv1a64(after3.data(), after3.size()));

    CHECK(vultra::platform::WriteTextFile(
        directory / "draw_3" / "rtv_before.bin", std::string(64, '\x33')));
    result = vultra::translate::ValidateCapturedFrame(directory.string());
    CHECK(!result.valid);
    CHECK_EQ(result.chain_mismatches, 1u);
    CHECK(result.error.find("chain mismatch") != std::string::npos);

    // A missing middle draw must not validate across the gap.
    CHECK(vultra::platform::WriteTextFile(
        directory / "frame.txt",
        "range=2-4\ndraw=2 dir=draw_2\ndraw=3 dir=draw_3\n"));
    result = vultra::translate::ValidateCapturedFrame(directory.string());
    CHECK(!result.valid);
    CHECK(result.error.find("expected 3") != std::string::npos);

    // Duplicate ordinals must not validate.
    CHECK(vultra::platform::WriteTextFile(
        directory / "frame.txt",
        "range=2-3\ndraw=2 dir=draw_2\ndraw=2 dir=draw_2\n"));
    result = vultra::translate::ValidateCapturedFrame(directory.string());
    CHECK(!result.valid);
    CHECK(result.error.find("not contiguous") != std::string::npos);

    // A draw without a captured render target must fail closed.
    CHECK(vultra::platform::WriteTextFile(
        directory / "frame.txt",
        "range=2-3\ndraw=2 dir=draw_2\ndraw=3 dir=draw_3\n"));
    CHECK(vultra::platform::WriteTextFile(
        directory / "draw_3" / "manifest.txt",
        "draw_index=3 type=DrawIndexed index_count=6 start_index=0 "
        "base_vertex=0 rtv_format=29 rtv_width=4 rtv_height=4 rtv_samples=4 "
        "rtv_ok=0 vs=0x6fcd67ae46a8a71f ps=0x919ce09b6e36b718\n"));
    result = vultra::translate::ValidateCapturedFrame(directory.string());
    CHECK(!result.valid);
    CHECK(result.error.find("no captured render target") != std::string::npos);
    fs::remove_all(directory, ec);
}

VULTRA_TEST(frame_validation_explains_chain_breaks_from_events) {
    namespace fs = std::filesystem;
    const auto directory =
        fs::temp_directory_path() /
        ("vultra-frame-events-" + std::to_string(GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(directory, ec);
    for (int draw = 0; draw < 3; ++draw) {
        fs::create_directories(directory / ("draw_" + std::to_string(draw)), ec);
    }
    CHECK(!ec);
    const auto manifest = [](int draw) {
        return "draw_index=" + std::to_string(draw) +
               " type=DrawIndexed index_count=6 start_index=0 base_vertex=0 "
               "rtv_format=28 rtv_width=4 rtv_height=4 rtv_samples=1 rtv_ok=1 "
               "rtv_id=7 rtv_resource_id=5 vs=0x0000000000000011 "
               "ps=0x0000000000000022\n";
    };
    CHECK(vultra::platform::WriteTextFile(
        directory / "frame.txt",
        "range=0-2\ndraw=0 dir=draw_0\ndraw=1 dir=draw_1\ndraw=2 dir=draw_2\n"));
    for (int draw = 0; draw < 3; ++draw) {
        CHECK(vultra::platform::WriteTextFile(
            directory / ("draw_" + std::to_string(draw)) / "manifest.txt",
            manifest(draw)));
    }
    // draw 0 -> draw 1 chains; draw 1 -> draw 2 breaks.
    CHECK(vultra::platform::WriteTextFile(directory / "draw_0" / "rtv_before.bin",
                                          std::string(64, '\0')));
    CHECK(vultra::platform::WriteTextFile(directory / "draw_0" / "rtv_after.bin",
                                          std::string(64, '\x11')));
    CHECK(vultra::platform::WriteTextFile(directory / "draw_1" / "rtv_before.bin",
                                          std::string(64, '\x11')));
    CHECK(vultra::platform::WriteTextFile(directory / "draw_1" / "rtv_after.bin",
                                          std::string(64, '\x22')));
    CHECK(vultra::platform::WriteTextFile(directory / "draw_2" / "rtv_before.bin",
                                          std::string(64, '\x33')));
    CHECK(vultra::platform::WriteTextFile(directory / "draw_2" / "rtv_after.bin",
                                          std::string(64, '\x44')));

    auto result = vultra::translate::ValidateCapturedFrame(directory.string());
    CHECK(!result.valid);
    CHECK_EQ(result.chained_pairs, 1u);
    CHECK_EQ(result.chain_mismatches, 1u);
    CHECK_EQ(result.explained_breaks, 0u);

    // A copy into the target between the draws explains the break.
    CHECK(vultra::platform::WriteTextFile(
        directory / "frame_events.txt",
        "at_draw=2 event=copy_resource dst_id=5 src_id=4\n"));
    result = vultra::translate::ValidateCapturedFrame(directory.string());
    CHECK(result.valid);
    CHECK_EQ(result.chained_pairs, 1u);
    CHECK_EQ(result.chain_mismatches, 0u);
    CHECK_EQ(result.explained_breaks, 1u);

    // A copy into another resource does not.
    CHECK(vultra::platform::WriteTextFile(
        directory / "frame_events.txt",
        "at_draw=2 event=copy_resource dst_id=9 src_id=4\n"));
    result = vultra::translate::ValidateCapturedFrame(directory.string());
    CHECK(!result.valid);
    CHECK_EQ(result.chain_mismatches, 1u);
    CHECK_EQ(result.explained_breaks, 0u);

    // A clear of the same RTV explains it too.
    CHECK(vultra::platform::WriteTextFile(
        directory / "frame_events.txt",
        "at_draw=2 event=clear rtv_id=7 color=0.000000,0.000000,0.000000,1.000000\n"));
    result = vultra::translate::ValidateCapturedFrame(directory.string());
    CHECK(result.valid);
    CHECK_EQ(result.explained_breaks, 1u);
    fs::remove_all(directory, ec);
}

VULTRA_TEST(frame_capture_groups_by_resource_id) {
    namespace fs = std::filesystem;
    const auto directory =
        fs::temp_directory_path() /
        ("vultra-frame-res-group-" + std::to_string(GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(directory, ec);
    for (int i = 2; i <= 4; ++i) {
        fs::create_directories(directory / ("draw_" + std::to_string(i)), ec);
    }
    CHECK(!ec);
    const uint32_t resources[] = {32, 29, 32};
    for (int i = 0; i < 3; ++i) {
        const int ordinal = 2 + i;
        const std::string manifest =
            "draw_index=" + std::to_string(ordinal) +
            " type=DrawIndexed index_count=6 start_index=0 base_vertex=0 "
            "rtv_format=28 rtv_width=4 rtv_height=4 rtv_samples=1 rtv_ok=1 "
            "rtv_id=" + std::to_string(resources[i]) +
            " rtv_resource_id=" + std::to_string(resources[i]) +
            " vs=0x6fcd67ae46a8a71f ps=0x919ce09b6e36b718\n";
        CHECK(vultra::platform::WriteTextFile(
            directory / ("draw_" + std::to_string(ordinal)) / "manifest.txt",
            manifest));
        CHECK(vultra::platform::WriteTextFile(
            directory / ("draw_" + std::to_string(ordinal)) / "rtv_before.bin",
            std::string(64, '\x11')));
        CHECK(vultra::platform::WriteTextFile(
            directory / ("draw_" + std::to_string(ordinal)) / "rtv_after.bin",
            std::string(64, '\x11')));
    }
    CHECK(vultra::platform::WriteTextFile(
        directory / "frame.txt",
        "range=2-4\ndraw=2 dir=draw_2\ndraw=3 dir=draw_3\ndraw=4 dir=draw_4\n"));
    auto result =
        vultra::translate::ValidateCapturedFrame(directory.string());
    CHECK(result.valid);
    CHECK_EQ(result.draw_count, 3u);
    CHECK_EQ(result.target_groups, 2u);
    CHECK_EQ(result.chained_pairs, 1u);
    CHECK_EQ(result.chain_mismatches, 0u);
    const std::string json = vultra::json::Serialize(
        vultra::translate::FrameValidationToJson(result, "test",
                                                 "2026-12-10"),
        false);
    CHECK(json.find("stable rtv_resource_id") != std::string::npos);

    // The same resource ID group must chain on its own pixels; a mismatch in
    // that group invalidates the capture even though the shapes match.
    CHECK(vultra::platform::WriteTextFile(
        directory / "draw_4" / "rtv_before.bin", std::string(64, '\x22')));
    result = vultra::translate::ValidateCapturedFrame(directory.string());
    CHECK(!result.valid);
    CHECK_EQ(result.chain_mismatches, 1u);
    CHECK(result.error.find("chain mismatch") != std::string::npos);

    // Mixed ID coverage splits the draw without an ID into a shape group.
    CHECK(vultra::platform::WriteTextFile(
        directory / "draw_4" / "rtv_before.bin", std::string(64, '\x11')));
    const auto manifest3_path = directory / "draw_3" / "manifest.txt";
    auto manifest3 = vultra::platform::ReadTextFile(manifest3_path);
    CHECK(manifest3.has_value());
    std::string mixed = *manifest3;
    const size_t id_pos = mixed.find(" rtv_resource_id=29");
    CHECK(id_pos != std::string::npos);
    mixed.erase(id_pos, std::string(" rtv_resource_id=29").size());
    CHECK(vultra::platform::WriteTextFile(manifest3_path, mixed));
    result = vultra::translate::ValidateCapturedFrame(directory.string());
    CHECK(result.valid);
    CHECK_EQ(result.target_groups, 2u);
    CHECK_EQ(result.chained_pairs, 1u);

    // A malformed resource ID must fail closed rather than falling back to
    // shape grouping.
    mixed = *manifest3;
    mixed += " rtv_resource_id=x\n";
    CHECK(vultra::platform::WriteTextFile(manifest3_path, mixed));
    result = vultra::translate::ValidateCapturedFrame(directory.string());
    CHECK(!result.valid);
    CHECK(result.error.find("malformed rtv_resource_id") !=
          std::string::npos);
    fs::remove_all(directory, ec);
}

namespace {

bool WriteFrameSequenceFixture(const std::filesystem::path& directory,
                               uint32_t format, bool with_rtv_id,
                               bool with_resource_id, uint32_t samples = 1) {
    std::error_code ec;
    std::filesystem::remove_all(directory, ec);
    std::filesystem::create_directories(directory / "draw_1", ec);
    std::filesystem::create_directories(directory / "draw_2", ec);
    if (ec) return false;
    auto write_draw = [&](int index, char before_byte, char after_byte) {
        std::string manifest =
            "draw_index=" + std::to_string(index) +
            " type=DrawIndexed index_count=6 start_index=0 base_vertex=0 "
            "rtv_format=" + std::to_string(format) +
            " rtv_width=4 rtv_height=4 rtv_samples=" +
            std::to_string(samples) + " rtv_ok=1 "
            "vs=0x6fcd67ae46a8a71f ps=0x919ce09b6e36b718";
        if (with_rtv_id) manifest += " rtv_id=1";
        if (with_resource_id) manifest += " rtv_resource_id=14";
        manifest += "\n";
        const auto draw_dir =
            directory / ("draw_" + std::to_string(index));
        return vultra::platform::WriteTextFile(draw_dir / "manifest.txt",
                                               manifest) &&
               vultra::platform::WriteTextFile(draw_dir / "rtv_before.bin",
                                               std::string(64, before_byte)) &&
               vultra::platform::WriteTextFile(draw_dir / "rtv_after.bin",
                                               std::string(64, after_byte));
    };
    return write_draw(1, '\0', '\x11') && write_draw(2, '\x11', '\x22') &&
           vultra::platform::WriteTextFile(
               directory / "frame.txt",
               "range=1-2\ndraw=1 dir=draw_1\ndraw=2 dir=draw_2\n");
}

} // namespace

VULTRA_TEST(bmp32_export_header_and_pixels) {
    namespace fs = std::filesystem;
    const auto path =
        fs::temp_directory_path() /
        ("vultra-bmp-" + std::to_string(GetCurrentProcessId()) + ".bmp");
    const std::vector<uint8_t> rgba = {
        255, 0,   0,   255, // top-left red
        0,   255, 0,   255, // top-right green
        0,   0,   255, 255, // bottom-left blue
        255, 255, 255, 255, // bottom-right white
    };
    std::string error;
    CHECK(vultra::translate::WriteBmp32(path, 2, 2, rgba, &error));
    std::ifstream file(path, std::ios::binary);
    const std::vector<uint8_t> bytes(
        (std::istreambuf_iterator<char>(file)),
        std::istreambuf_iterator<char>());
    CHECK_EQ(bytes.size(), 54u + 16u);
    CHECK_EQ(bytes[0], static_cast<uint8_t>('B'));
    CHECK_EQ(bytes[1], static_cast<uint8_t>('M'));
    const auto u32 = [&bytes](size_t offset) {
        return static_cast<uint32_t>(bytes[offset]) |
               (static_cast<uint32_t>(bytes[offset + 1]) << 8) |
               (static_cast<uint32_t>(bytes[offset + 2]) << 16) |
               (static_cast<uint32_t>(bytes[offset + 3]) << 24);
    };
    CHECK_EQ(u32(2), 70u);
    CHECK_EQ(u32(10), 54u);
    CHECK_EQ(u32(14), 40u);
    CHECK_EQ(u32(18), 2u);
    CHECK_EQ(u32(22), 2u);
    CHECK_EQ(bytes[26], 1);
    CHECK_EQ(bytes[27], 0);
    CHECK_EQ(bytes[28], 32);
    CHECK_EQ(bytes[29], 0);
    CHECK_EQ(u32(30), 0u);
    CHECK_EQ(u32(34), 16u);
    CHECK_EQ(u32(38), 2835u);
    CHECK_EQ(u32(42), 2835u);
    CHECK_EQ(u32(46), 0u);
    CHECK_EQ(u32(50), 0u);
    // Bottom-up: the first pixel row is the source's bottom row (blue, white).
    CHECK_EQ(bytes[54 + 0], 255);
    CHECK_EQ(bytes[54 + 1], 0);
    CHECK_EQ(bytes[54 + 2], 0);
    CHECK_EQ(bytes[54 + 3], 255);
    CHECK_EQ(bytes[54 + 4], 255);
    CHECK_EQ(bytes[54 + 5], 255);
    CHECK_EQ(bytes[54 + 6], 255);
    CHECK_EQ(bytes[54 + 7], 255);
    // Top row is written last: red has B=0, R=255.
    CHECK_EQ(bytes[54 + 8 + 0], 0);
    CHECK_EQ(bytes[54 + 8 + 2], 255);
    CHECK_EQ(bytes[54 + 8 + 3], 255);
    CHECK(!vultra::translate::WriteBmp32(path, 2, 2,
                                         std::vector<uint8_t>(15), &error));
    std::error_code ec;
    fs::remove(path, ec);
}

VULTRA_TEST(frame_sequence_replays_opt_in_chain) {
    namespace fs = std::filesystem;
    const auto directory =
        vultra::platform::GetEnv("VULTRA_FRAME_SEQUENCE_TEST_DIR");
    if (!directory || directory->empty()) return;
    const auto result = vultra::translate::RunCapturedFrameSequence(
        *directory, false, -1, false);
    std::printf("frame-sequence outcome=%s error=%s draws=%zu\n",
                result.outcome.c_str(), result.error.c_str(),
                result.draws.size());
    for (const auto& draw : result.draws) {
        std::printf(
            "  draw %u outcome=%s error=%s success=%d match=%d delta=%u mism=%u\n",
            draw.ordinal, draw.outcome.c_str(), draw.error.c_str(),
            draw.success ? 1 : 0, draw.pixels_match ? 1 : 0, draw.max_delta,
            draw.mismatched_pixels);
    }
    CHECK(result.success);
    CHECK(result.final_match);
    CHECK_EQ(result.draw_count, 2u);
    CHECK_EQ(result.matched_draws, 2u);
    CHECK(result.final_mismatched_pixels == 0);
    CHECK(result.final_rendered_checksum == result.final_reference_checksum);
    CHECK_EQ(result.draws.size(), 2u);
    CHECK_EQ(result.draws[0].translator, std::string("hand-written"));
    CHECK_EQ(result.draws[1].translator, std::string("hand-written"));

    const auto external_missing = vultra::translate::RunCapturedFrameSequence(
        *directory, false, -1, false, {}, {}, true);
    std::printf(
        "frame-sequence-external-missing outcome=%s error=%s\n",
        external_missing.outcome.c_str(), external_missing.error.c_str());
    CHECK(!external_missing.success);
    CHECK_EQ(external_missing.outcome, std::string("replay-failed"));
    CHECK(external_missing.error.find("draw-replay-shader-dir") !=
          std::string::npos);

    const auto shader_dir =
        vultra::platform::GetEnv("VULTRA_FRAME_SEQUENCE_SHADER_DIR");
    if (shader_dir && !shader_dir->empty()) {
        const auto external = vultra::translate::RunCapturedFrameSequence(
            *directory, false, -1, false, {}, *shader_dir, true);
        std::printf(
            "frame-sequence-external outcome=%s error=%s translator=%s "
            "final_match=%d checksum=%016llx\n",
            external.outcome.c_str(), external.error.c_str(),
            external.draws.empty() ? "" : external.draws.front().translator.c_str(),
            external.final_match ? 1 : 0,
            static_cast<unsigned long long>(
                external.final_rendered_checksum));
        // External mode either fails at draw 1 when the backend is unavailable
        // or reaches draw 2 and rejects the depth path.
        CHECK(!external.success);
        CHECK_EQ(external.outcome, std::string("replay-failed"));
        const bool backend_unavailable =
            external.error.find("unsupported-backend") != std::string::npos ||
            external.error.find("external vertex shader translation failed") !=
                std::string::npos;
        const bool unity_only =
            external.error.find("textured Unity draw only") !=
            std::string::npos;
        CHECK(backend_unavailable || unity_only);
        CHECK_EQ(external.draws.size(), 1u + (backend_unavailable ? 0u : 1u));
        CHECK_EQ(external.draws[0].translator, std::string("external-backend"));
    }

    const auto image_path =
        fs::temp_directory_path() /
        ("vultra-seq-" + std::to_string(GetCurrentProcessId()) + ".bmp");
    const auto with_image = vultra::translate::RunCapturedFrameSequence(
        *directory, false, -1, false, image_path.string());
    std::printf(
        "frame-sequence-image exported=%d width=%u height=%u checksum=%016llx "
        "error=%s\n",
        with_image.image_exported ? 1 : 0, with_image.image_width,
        with_image.image_height,
        static_cast<unsigned long long>(with_image.image_checksum),
        with_image.image_error.c_str());
    CHECK(with_image.success);
    CHECK(with_image.image_exported);
    CHECK_EQ(with_image.image_width, 1920u);
    CHECK_EQ(with_image.image_height, 1080u);
    CHECK_EQ(with_image.image_checksum, with_image.final_rendered_checksum);
    CHECK_EQ(fs::file_size(image_path),
             54ull + 1920ull * 1080ull * 4ull);
    std::ifstream image_file(image_path, std::ios::binary);
    const std::vector<uint8_t> image_bytes(
        (std::istreambuf_iterator<char>(image_file)),
        std::istreambuf_iterator<char>());
    CHECK_EQ(image_bytes.size(), 54ull + 1920ull * 1080ull * 4ull);
    std::vector<uint8_t> exported_rgba(1920ull * 1080ull * 4ull);
    for (uint32_t y = 0; y < 1080; ++y) {
        const uint32_t source_y = 1080u - 1u - y;
        const uint8_t* row =
            image_bytes.data() + 54u + static_cast<size_t>(y) * 1920u * 4u;
        for (uint32_t x = 0; x < 1920; ++x) {
            const size_t target =
                (static_cast<size_t>(source_y) * 1920u + x) * 4u;
            exported_rgba[target + 0] = row[x * 4u + 2];
            exported_rgba[target + 1] = row[x * 4u + 1];
            exported_rgba[target + 2] = row[x * 4u + 0];
            exported_rgba[target + 3] = row[x * 4u + 3];
        }
    }
    CHECK_EQ(vultra::checksum::Fnv1a64(exported_rgba.data(),
                                       exported_rgba.size()),
             with_image.image_checksum);
    std::error_code image_ec;
    fs::remove(image_path, image_ec);

    {
    // A failed final draw must export its own attempted image (or none), never
    // an earlier draw's image as the final frame.
    const auto after2_path =
        fs::path(*directory) / "draw_2" / "rtv_after.bin";
    std::ifstream after2_file(after2_path, std::ios::binary);
    const std::string after2_bytes(
        (std::istreambuf_iterator<char>(after2_file)),
        std::istreambuf_iterator<char>());
    CHECK(!after2_bytes.empty());
    struct BinaryRestore {
        fs::path path;
        std::string bytes;
        ~BinaryRestore() {
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            out.write(bytes.data(),
                      static_cast<std::streamsize>(bytes.size()));
        }
    } restore_after{after2_path, after2_bytes};
    std::string corrupted = after2_bytes;
    corrupted[0] ^= 0xFF;
    {
        std::ofstream out(after2_path,
                          std::ios::binary | std::ios::trunc);
        out.write(corrupted.data(),
                  static_cast<std::streamsize>(corrupted.size()));
    }
    const auto failed_image_path =
        fs::temp_directory_path() /
        ("vultra-seq-failed-" + std::to_string(GetCurrentProcessId()) +
         ".bmp");
    const auto failed_final = vultra::translate::RunCapturedFrameSequence(
        *directory, false, -1, false, failed_image_path.string());
    std::printf(
        "frame-sequence-failed-final success=%d outcome=%s image_exported=%d "
        "image_checksum=%016llx final_rendered=%016llx first_rendered=%016llx "
        "error=%s\n",
        failed_final.success ? 1 : 0, failed_final.outcome.c_str(),
        failed_final.image_exported ? 1 : 0,
        static_cast<unsigned long long>(failed_final.image_checksum),
        static_cast<unsigned long long>(failed_final.final_rendered_checksum),
        failed_final.draws.empty()
            ? 0ull
            : static_cast<unsigned long long>(
                  failed_final.draws.front().rendered_checksum),
        failed_final.image_error.c_str());
    CHECK(!failed_final.success);
    CHECK_EQ(failed_final.outcome, std::string("replay-failed"));
    CHECK(failed_final.image_exported);
    CHECK_EQ(failed_final.image_checksum, failed_final.final_rendered_checksum);
    CHECK(!failed_final.draws.empty());
    CHECK(failed_final.image_checksum !=
          failed_final.draws.front().rendered_checksum);
    fs::remove(failed_image_path, image_ec);
    }

    // An early copy/setup failure after draw 1 must not export draw 1 either.
    {
        const auto lock_path =
            fs::path(*directory) / "draw_2" / "texture_chain.bin";
        HANDLE lock = CreateFileW(lock_path.c_str(), GENERIC_READ, 0, nullptr,
                                  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
                                  nullptr);
        CHECK(lock != INVALID_HANDLE_VALUE);
        const auto early_image_path =
            fs::temp_directory_path() /
            ("vultra-seq-early-" + std::to_string(GetCurrentProcessId()) +
             ".bmp");
        const auto early = vultra::translate::RunCapturedFrameSequence(
            *directory, false, -1, false, early_image_path.string());
        std::printf(
            "frame-sequence-early-fail success=%d outcome=%s "
            "image_exported=%d image_checksum=%016llx image_error=%s\n",
            early.success ? 1 : 0, early.outcome.c_str(),
            early.image_exported ? 1 : 0,
            static_cast<unsigned long long>(early.image_checksum),
            early.image_error.c_str());
        CHECK(!early.success);
        CHECK(!early.image_exported);
        CHECK_EQ(early.image_checksum, 0ull);
        CHECK(!early.image_error.empty());
        CHECK(!fs::exists(early_image_path));
        CloseHandle(lock);
        fs::remove(early_image_path, image_ec);
    }

    // The control inverts the first replay's output before feeding the second
    // draw. If the second draw consumes the feed, its final comparison must
    // fail; this distinguishes a real composite from a captured-before no-op.
    const auto perturbed = vultra::translate::RunCapturedFrameSequence(
        *directory, false, -1, true);
    std::printf(
        "frame-sequence-perturbed outcome=%s error=%s final_match=%d mism=%u\n",
        perturbed.outcome.c_str(), perturbed.error.c_str(),
        perturbed.final_match ? 1 : 0, perturbed.final_mismatched_pixels);
    CHECK(!perturbed.success);
    CHECK(!perturbed.final_match);
    CHECK_EQ(perturbed.final_mismatched_pixels, 2073600u);

    // A between-draw clear must be applied to the intermediate feed. The
    // captured draw-2 after image does not contain this clear, so the final
    // comparison must fail. The older fixture manifests omit rtv_id; add the
    // same stable ID the event uses, restoring the files on exit.
    const auto manifest1 = fs::path(*directory) / "draw_1" / "manifest.txt";
    const auto manifest2 = fs::path(*directory) / "draw_2" / "manifest.txt";
    const auto event_path = fs::path(*directory) / "frame_events.txt";
    struct FileRestore {
        fs::path path;
        std::optional<std::string> original;
        ~FileRestore() {
            if (original) {
                vultra::platform::WriteTextFile(path, *original);
            } else {
                std::error_code ec;
                fs::remove(path, ec);
            }
        }
    } restore_manifest1{manifest1,
                         vultra::platform::ReadTextFile(manifest1)},
        restore_manifest2{manifest2,
                          vultra::platform::ReadTextFile(manifest2)},
        restore_events{event_path, vultra::platform::ReadTextFile(event_path)};
    const auto ensure_field = [](const fs::path& path, const char* key,
                                 const char* value) {
        const auto text = vultra::platform::ReadTextFile(path);
        if (!text) return;
        if (text->find(std::string(key) + "=") != std::string::npos) return;
        std::string patched = *text;
        if (!patched.empty() && patched.back() != '\n') patched += ' ';
        patched += std::string(key) + "=" + value + "\n";
        vultra::platform::WriteTextFile(path, patched);
    };
    ensure_field(manifest1, "rtv_id", "1");
    ensure_field(manifest1, "rtv_resource_id", "14");
    ensure_field(manifest2, "rtv_id", "1");
    ensure_field(manifest2, "rtv_resource_id", "14");
    CHECK(vultra::platform::WriteTextFile(
        event_path,
        "at_draw=2 event=clear rtv_id=1 "
        "color=1.000000,0.000000,1.000000,1.000000\n"));
    const auto cleared = vultra::translate::RunCapturedFrameSequence(
        *directory, false, -1, false);
    std::printf(
        "frame-sequence-clear outcome=%s error=%s applied=%u skipped=%u "
        "final_match=%d mism=%u\n",
        cleared.outcome.c_str(), cleared.error.c_str(), cleared.applied_clears,
        cleared.skipped_clears, cleared.final_match ? 1 : 0,
        cleared.final_mismatched_pixels);
    CHECK(!cleared.success);
    CHECK(!cleared.final_match);
    CHECK_EQ(cleared.applied_clears, 1u);
    CHECK_EQ(cleared.skipped_clears, 0u);
    CHECK_EQ(cleared.final_mismatched_pixels, 2073600u);

    // A clear for a different RTV ID must not be applied; the normal sequence
    // still matches, applied_clears stays zero and the clear is counted as
    // skipped.
    CHECK(vultra::platform::WriteTextFile(
        event_path,
        "at_draw=2 event=clear rtv_id=2 "
        "color=1.000000,0.000000,1.000000,1.000000\n"));
    const auto nonmatching = vultra::translate::RunCapturedFrameSequence(
        *directory, false, -1, false);
    std::printf(
        "frame-sequence-clear-other outcome=%s applied=%u skipped=%u "
        "final_match=%d\n",
        nonmatching.outcome.c_str(), nonmatching.applied_clears,
        nonmatching.skipped_clears, nonmatching.final_match ? 1 : 0);
    CHECK(nonmatching.success);
    CHECK(nonmatching.final_match);
    CHECK_EQ(nonmatching.applied_clears, 0u);
    CHECK_EQ(nonmatching.skipped_clears, 1u);
    const std::string nonmatching_json = vultra::json::Serialize(
        vultra::translate::FrameSequenceToJson(nonmatching, "test",
                                               "2026-12-10"),
        false);
    CHECK(nonmatching_json.find("\"skipped_clears\":1") !=
          std::string::npos);
    CHECK(nonmatching_json.find("\"unhandled_events\":0") !=
          std::string::npos);

    // A clear at the first captured ordinal is already in the captured before
    // image and must be skipped, not applied.
    CHECK(vultra::platform::WriteTextFile(
        event_path,
        "at_draw=1 event=clear rtv_id=1 "
        "color=1.000000,0.000000,1.000000,1.000000\n"));
    const auto prefirst = vultra::translate::RunCapturedFrameSequence(
        *directory, false, -1, false);
    std::printf(
        "frame-sequence-clear-prefirst outcome=%s applied=%u skipped=%u "
        "final_match=%d\n",
        prefirst.outcome.c_str(), prefirst.applied_clears,
        prefirst.skipped_clears, prefirst.final_match ? 1 : 0);
    CHECK(prefirst.success);
    CHECK(prefirst.final_match);
    CHECK_EQ(prefirst.applied_clears, 0u);
    CHECK_EQ(prefirst.skipped_clears, 1u);

    // A read-only copy of the replayed resource does not change the target and
    // is left to the per-draw capture.
    CHECK(vultra::platform::WriteTextFile(
        event_path, "at_draw=2 event=copy_resource dst_id=1 src_id=14\n"));
    const auto read_only_copy = vultra::translate::RunCapturedFrameSequence(
        *directory, false, -1, false);
    std::printf(
        "frame-sequence-copy-read outcome=%s unhandled=%u final_match=%d\n",
        read_only_copy.outcome.c_str(), read_only_copy.unhandled_events,
        read_only_copy.final_match ? 1 : 0);
    CHECK(read_only_copy.success);
    CHECK(read_only_copy.final_match);
    CHECK_EQ(read_only_copy.unhandled_events, 0u);

    // A copy that writes the replayed resource is not replayed and must fail
    // closed rather than silently producing a wrong final image.
    CHECK(vultra::platform::WriteTextFile(
        event_path, "at_draw=2 event=copy_resource dst_id=14 src_id=1\n"));
    const auto writing_copy = vultra::translate::RunCapturedFrameSequence(
        *directory, false, -1, false);
    std::printf(
        "frame-sequence-copy-write outcome=%s error=%s unhandled=%u\n",
        writing_copy.outcome.c_str(), writing_copy.error.c_str(),
        writing_copy.unhandled_events);
    CHECK(!writing_copy.success);
    CHECK_EQ(writing_copy.outcome, std::string("unsupported-event"));
    CHECK_EQ(writing_copy.unhandled_events, 1u);

    // A resolve that writes the replayed resource is likewise unhandled.
    CHECK(vultra::platform::WriteTextFile(
        event_path,
        "at_draw=2 event=resolve dst_id=14 dst_sub=0 src_id=3 src_sub=0 "
        "format=28\n"));
    const auto writing_resolve = vultra::translate::RunCapturedFrameSequence(
        *directory, false, -1, false);
    std::printf(
        "frame-sequence-resolve-write outcome=%s error=%s unhandled=%u\n",
        writing_resolve.outcome.c_str(), writing_resolve.error.c_str(),
        writing_resolve.unhandled_events);
    CHECK(!writing_resolve.success);
    CHECK_EQ(writing_resolve.outcome, std::string("unsupported-event"));
    CHECK_EQ(writing_resolve.unhandled_events, 1u);
}

VULTRA_TEST(frame_sequence_clear_requires_rtv_id) {
    namespace fs = std::filesystem;
    const auto directory =
        fs::temp_directory_path() /
        ("vultra-frame-seq-no-rtv-" + std::to_string(GetCurrentProcessId()));
    CHECK(WriteFrameSequenceFixture(directory, 28, false, false));
    CHECK(vultra::platform::WriteTextFile(
        directory / "frame_events.txt",
        "at_draw=2 event=clear rtv_id=1 "
        "color=1.000000,0.000000,1.000000,1.000000\n"));
    const auto result = vultra::translate::RunCapturedFrameSequence(
        directory.string(), false, -1, false);
    CHECK(!result.success);
    CHECK_EQ(result.outcome, std::string("unsupported-capture"));
    CHECK(result.error.find("rtv_id") != std::string::npos);
    std::error_code ec;
    fs::remove_all(directory, ec);
}

VULTRA_TEST(frame_sequence_clear_rejects_unsupported_format) {
    namespace fs = std::filesystem;
    const auto directory =
        fs::temp_directory_path() /
        ("vultra-frame-seq-format-" + std::to_string(GetCurrentProcessId()));
    CHECK(WriteFrameSequenceFixture(directory, 87, true, true));
    CHECK(vultra::platform::WriteTextFile(
        directory / "frame_events.txt",
        "at_draw=2 event=clear rtv_id=1 "
        "color=1.000000,0.000000,1.000000,1.000000\n"));
    const auto result = vultra::translate::RunCapturedFrameSequence(
        directory.string(), false, -1, false);
    std::printf("frame-sequence-clear-format outcome=%s error=%s\n",
                result.outcome.c_str(), result.error.c_str());
    CHECK(!result.success);
    CHECK_EQ(result.outcome, std::string("unsupported-format"));
    CHECK(result.error.find("format 87") != std::string::npos);
    std::error_code ec;
    fs::remove_all(directory, ec);
}

VULTRA_TEST(frame_sequence_copy_requires_resource_id) {
    namespace fs = std::filesystem;
    const auto directory =
        fs::temp_directory_path() /
        ("vultra-frame-seq-no-res-" + std::to_string(GetCurrentProcessId()));
    CHECK(WriteFrameSequenceFixture(directory, 28, true, false));
    CHECK(vultra::platform::WriteTextFile(
        directory / "frame_events.txt",
        "at_draw=2 event=copy_resource dst_id=14 src_id=1\n"));
    const auto result = vultra::translate::RunCapturedFrameSequence(
        directory.string(), false, -1, false);
    std::printf("frame-sequence-copy-no-res outcome=%s error=%s\n",
                result.outcome.c_str(), result.error.c_str());
    CHECK(!result.success);
    CHECK_EQ(result.outcome, std::string("unsupported-capture"));
    CHECK(result.error.find("rtv_resource_id") != std::string::npos);
    std::error_code ec;
    fs::remove_all(directory, ec);
}

VULTRA_TEST(frame_sequence_rejects_multi_group_capture) {
    namespace fs = std::filesystem;
    const auto directory =
        fs::temp_directory_path() /
        ("vultra-frame-seq-multi-group-" +
         std::to_string(GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(directory, ec);
    for (int i = 1; i <= 3; ++i) {
        fs::create_directories(directory / ("draw_" + std::to_string(i)), ec);
    }
    CHECK(!ec);
    const uint32_t rtv_ids[] = {10, 11, 12};
    const uint32_t resources[] = {32, 29, 32};
    for (int i = 0; i < 3; ++i) {
        const int ordinal = 1 + i;
        const std::string manifest =
            "draw_index=" + std::to_string(ordinal) +
            " type=DrawIndexed index_count=6 start_index=0 base_vertex=0 "
            "rtv_format=28 rtv_width=4 rtv_height=4 rtv_samples=1 rtv_ok=1 "
            "rtv_id=" + std::to_string(rtv_ids[i]) +
            " rtv_resource_id=" + std::to_string(resources[i]) +
            " vs=0x6fcd67ae46a8a71f ps=0x919ce09b6e36b718\n";
        CHECK(vultra::platform::WriteTextFile(
            directory / ("draw_" + std::to_string(ordinal)) / "manifest.txt",
            manifest));
        CHECK(vultra::platform::WriteTextFile(
            directory / ("draw_" + std::to_string(ordinal)) / "rtv_before.bin",
            std::string(64, '\x11')));
        CHECK(vultra::platform::WriteTextFile(
            directory / ("draw_" + std::to_string(ordinal)) / "rtv_after.bin",
            std::string(64, '\x11')));
    }
    CHECK(vultra::platform::WriteTextFile(
        directory / "frame.txt",
        "range=1-3\ndraw=1 dir=draw_1\ndraw=2 dir=draw_2\ndraw=3 dir=draw_3\n"));
    const auto validation =
        vultra::translate::ValidateCapturedFrame(directory.string());
    CHECK(validation.valid);
    CHECK_EQ(validation.target_groups, 2u);
    CHECK_EQ(validation.chained_pairs, 1u);
    const std::string validation_json = vultra::json::Serialize(
        vultra::translate::FrameValidationToJson(validation, "test",
                                                 "2026-12-10"),
        false);
    CHECK(validation_json.find("\"rtv_resource_id\":32") !=
          std::string::npos);
    const auto result = vultra::translate::RunCapturedFrameSequence(
        directory.string(), false, -1, false);
    std::printf("frame-sequence-multi-group outcome=%s error=%s\n",
                result.outcome.c_str(), result.error.c_str());
    CHECK(!result.success);
    CHECK_EQ(result.outcome, std::string("unsupported-capture"));
    CHECK(result.error.find("one target group") != std::string::npos);
    fs::remove_all(directory, ec);
}

VULTRA_TEST(frame_sequence_rejects_malformed_events) {
    namespace fs = std::filesystem;
    const auto directory =
        fs::temp_directory_path() /
        ("vultra-frame-seq-malformed-" + std::to_string(GetCurrentProcessId()));
    CHECK(WriteFrameSequenceFixture(directory, 28, true, true));
    struct Case {
        const char* line;
        const char* outcome;
        const char* error;
    };
    const Case cases[] = {
        {"at_draw=2 event=clear rtv_id=1 color=1.0,0.0\n",
         "unsupported-event", "malformed"},
        {"at_draw=2 event=clear color=1.0,0.0,0.0,1.0\n",
         "unsupported-event", "malformed"},
        {"at_draw=-1 event=clear rtv_id=1 color=1.0,0.0,0.0,1.0\n",
         "unsupported-event", "malformed"},
        {"at_draw=2 event=clear rtv_id=1 color=1.0,0.0,0.0,1.0,0.5\n",
         "unsupported-event", "malformed"},
        {"event=clear rtv_id=1 color=1.0,0.0,0.0,1.0\n",
         "unsupported-event", "malformed"},
        {"at_draw=2 rtv_id=1 color=1.0,0.0,0.0,1.0\n", "unsupported-event",
         "malformed"},
        {"at_draw=2 event=bogus rtv_id=1 color=1.0,0.0,0.0,1.0\n",
         "unsupported-event", "unknown"},
        {"at_draw=x event=clear rtv_id=1 color=1.0,0.0,0.0,1.0\n",
         "unsupported-event", "malformed"},
        {"at_draw=2 event=copy_resource dst_id=14\n",
         "unsupported-capture", "lacks dst_id/src_id"},
        {"at_draw=2 event=copy_resource dst_id=x src_id=1\n",
         "unsupported-event", "malformed"},
    };
    for (const auto& test : cases) {
        CHECK(vultra::platform::WriteTextFile(
            directory / "frame_events.txt", test.line));
        const auto result = vultra::translate::RunCapturedFrameSequence(
            directory.string(), false, -1, false);
        std::printf("frame-sequence-malformed outcome=%s error=%s line=%s\n",
                    result.outcome.c_str(), result.error.c_str(), test.line);
        CHECK(!result.success);
        CHECK_EQ(result.outcome, std::string(test.outcome));
        CHECK(result.error.find(test.error) != std::string::npos);
    }
    std::error_code ec;
    fs::remove_all(directory, ec);
}

VULTRA_TEST(frame_sequence_rejects_multisampled_clear) {
    namespace fs = std::filesystem;
    const auto directory =
        fs::temp_directory_path() /
        ("vultra-frame-seq-msaa-" + std::to_string(GetCurrentProcessId()));
    CHECK(WriteFrameSequenceFixture(directory, 28, true, true, 2));
    CHECK(vultra::platform::WriteTextFile(
        directory / "frame_events.txt",
        "at_draw=2 event=clear rtv_id=1 "
        "color=1.000000,0.000000,1.000000,1.000000\n"));
    const auto result = vultra::translate::RunCapturedFrameSequence(
        directory.string(), false, -1, false);
    std::printf("frame-sequence-clear-msaa outcome=%s error=%s\n",
                result.outcome.c_str(), result.error.c_str());
    CHECK(!result.success);
    CHECK_EQ(result.outcome, std::string("unsupported-format"));
    CHECK(result.error.find("samples 2") != std::string::npos);
    std::error_code ec;
    fs::remove_all(directory, ec);
}

VULTRA_TEST(frame_sequence_rejects_invalid_or_multi_target) {
    namespace fs = std::filesystem;
    const auto directory =
        fs::temp_directory_path() /
        ("vultra-frame-seq-reject-" + std::to_string(GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(directory, ec);
    for (int i = 0; i < 3; ++i) {
        fs::create_directories(directory / ("draw_" + std::to_string(i)), ec);
    }
    CHECK(!ec);
    auto write_draw = [&](int index, uint32_t format, char before_byte,
                          char after_byte) {
        const std::string manifest =
            "draw_index=" + std::to_string(index) +
            " type=DrawIndexed index_count=6 start_index=0 base_vertex=0 "
            "rtv_format=" + std::to_string(format) +
            " rtv_width=4 rtv_height=4 rtv_samples=1 rtv_ok=1 "
            "vs=0x6fcd67ae46a8a71f ps=0x919ce09b6e36b718\n";
        CHECK(vultra::platform::WriteTextFile(
            directory / ("draw_" + std::to_string(index)) / "manifest.txt",
            manifest));
        CHECK(vultra::platform::WriteTextFile(
            directory / ("draw_" + std::to_string(index)) / "rtv_before.bin",
            std::string(64, before_byte)));
        CHECK(vultra::platform::WriteTextFile(
            directory / ("draw_" + std::to_string(index)) / "rtv_after.bin",
            std::string(64, after_byte)));
    };
    write_draw(0, 28, '\0', '\x11');
    write_draw(1, 27, '\x22', '\x33');
    write_draw(2, 28, '\x11', '\x44');
    CHECK(vultra::platform::WriteTextFile(
        directory / "frame.txt",
        "range=0-2\ndraw=0 dir=draw_0\ndraw=1 dir=draw_1\ndraw=2 dir=draw_2\n"));
    const auto multi = vultra::translate::RunCapturedFrameSequence(
        directory.string(), false, -1, false);
    CHECK(!multi.success);
    CHECK_EQ(multi.outcome, std::string("unsupported-capture"));
    CHECK(multi.error.find("one target group") != std::string::npos);

    CHECK(vultra::platform::WriteTextFile(
        directory / "frame.txt",
        "draw=0 dir=draw_0\ndraw=1 dir=draw_1\ndraw=2 dir=draw_2\n"));
    const auto missing_range = vultra::translate::RunCapturedFrameSequence(
        directory.string(), false, -1, false);
    CHECK(!missing_range.success);
    CHECK_EQ(missing_range.outcome, std::string("unsupported-capture"));
    CHECK(missing_range.error.find("range=") != std::string::npos);
    fs::remove_all(directory, ec);
}

VULTRA_TEST(vgir_validates_each_vertex_slot_size) {
    namespace fs = std::filesystem;
    const auto directory =
        fs::temp_directory_path() /
        ("vultra-vgir-vbslots-" + std::to_string(GetCurrentProcessId()) + "-" +
         vultra::paths::TimestampForFilename());
    std::error_code ec;
    fs::remove_all(directory, ec);
    fs::create_directories(directory, ec);
    CHECK(!ec);
    CHECK(vultra::platform::WriteTextFile(
        directory / "manifest.txt",
        "draw_index=1 type=DrawIndexed index_count=3 start_index=0 base_vertex=0 "
        "stride=24 vb_bytes=64 ib_format=57 ib_bytes=6 viewport=0,0,8x4 topology=4 "
        "rtv_format=28 rtv_width=8 rtv_height=4 rtv_ok=1 depth=0 depth_write=0 "
        "texture_ok=0 write_mask=15 vs=0x1 ps=0x2\n"));
    CHECK(vultra::platform::WriteTextFile(
        directory / "vb_slots.txt",
        "slot=0 stride=24 offset=0 bytes=64 file=vb0.bin\n"
        "slot=1 stride=8 offset=0 bytes=32 file=vb1.bin\n"));
    const auto write_bytes = [&directory](const char* name, size_t size, char fill) {
        std::ofstream out(directory / name, std::ios::binary);
        std::vector<char> bytes(size, fill);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        return out.good();
    };
    CHECK(write_bytes("vb.bin", 64, 0x00));
    CHECK(write_bytes("vb0.bin", 64, 0x00));
    CHECK(write_bytes("vb1.bin", 32, 0x00));
    CHECK(write_bytes("ib.bin", 6, 0x00));
    CHECK(write_bytes("rtv_before.bin", 8 * 4 * 4, 0x00));
    CHECK(write_bytes("rtv_after.bin", 8 * 4 * 4, 0x00));
    const auto valid = vultra::translate::BuildVgirFromCapture(directory.string());
    CHECK(valid.valid);
    CHECK(std::any_of(valid.resources.begin(), valid.resources.end(),
                      [](const vultra::translate::VgirResource& resource) {
                          return resource.id == "vb1" && resource.stride == 8 &&
                                 resource.bytes == 32;
                      }));
    fs::remove(directory / "vb1.bin", ec);
    CHECK(!ec);
    const auto missing = vultra::translate::BuildVgirFromCapture(directory.string());
    CHECK(!missing.valid);
    CHECK(missing.error.find("truncated") != std::string::npos);
    fs::remove_all(directory, ec);
}

VULTRA_TEST(live_renderer_abi_errors) {
    wchar_t module_path[MAX_PATH] = {};
    const DWORD length = GetModuleFileNameW(nullptr, module_path, MAX_PATH);
    CHECK(length > 0 && length < MAX_PATH);
    std::filesystem::path directory(module_path);
    directory = directory.parent_path();
    const auto dll = directory / L"vultra_live_render.dll";
    HMODULE module = LoadLibraryW(dll.c_str());
    CHECK(module != nullptr);
    if (module != nullptr) {
        using VersionFn = unsigned (*)();
        using RenderFn = int (*)(const char*, unsigned char*, size_t, size_t*, char*, size_t);
        using SharedFn = int (*)(const char*, void*, unsigned, unsigned, unsigned,
                                 unsigned long long, int, int, unsigned long long*,
                                 char*, size_t);
        using SharedGpuFn = int (*)(const char*, void*, unsigned, unsigned, unsigned,
                                    unsigned long long, int, int, unsigned*, char*,
                                    size_t);
        using SharedFlaggedFn = int (*)(const char*, void*, void*, unsigned, unsigned,
                                        unsigned, unsigned long long, int, int,
                                        const unsigned*, char*, size_t);
        using SharedFlaggedLiveBeforeFn =
            int (*)(const char*, void*, void*, void*, unsigned, unsigned, unsigned,
                    unsigned long long, int, int, const unsigned*, char*, size_t);
        using SharedFlaggedLiveResourcesFn =
            int (*)(const char*, void*, void*, void*, void*, unsigned, unsigned,
                    unsigned, unsigned, unsigned, unsigned, unsigned, unsigned,
                    unsigned, unsigned, unsigned, unsigned, unsigned, unsigned,
                    unsigned, unsigned long long, int, int, const unsigned*, char*,
                    size_t);
        using SharedFlaggedLiveDepthFn =
            int (*)(const char*, void*, void*, void*, void*, unsigned, unsigned,
                    unsigned, unsigned long long, int, const unsigned*, char*,
                    size_t);
        using SharedFlaggedLiveDepthResourcesFn =
            int (*)(const char*, void*, void*, void*, void*, void*, unsigned,
                    unsigned, const unsigned*, const unsigned*, const unsigned*,
                    unsigned, unsigned, const unsigned*, const unsigned*, unsigned,
                    unsigned, unsigned, unsigned long long, int, const unsigned*,
                    char*, size_t);
        using SharedFlaggedLiveDepthReferenceFn =
            int (*)(const char*, void*, void*, void*, void*, void*, void*,
                    unsigned, unsigned, const unsigned*, const unsigned*,
                    const unsigned*, unsigned, unsigned, const unsigned*,
                    const unsigned*, unsigned, unsigned, unsigned,
                    unsigned long long, int, char*, size_t);
        using ProbeColorKmtFn = int (*)(void*, unsigned, unsigned, unsigned,
                                        unsigned long long, int, unsigned*, char*,
                                        size_t);
        using ApertureSpriteFn = int (*)(const char*, void*, unsigned, unsigned,
                                         unsigned, unsigned long long, int,
                                         unsigned*, char*, size_t);
        using ValidationFn = int (*)();
        using ValidationCountFn = unsigned (*)();
        using TextFn = const char* (*)();
        const auto version =
            reinterpret_cast<VersionFn>(GetProcAddress(module, "VultraLiveRenderAbiVersion"));
        const auto render =
            reinterpret_cast<RenderFn>(GetProcAddress(module, "VultraLiveRender"));
        const auto shared =
            reinterpret_cast<SharedFn>(GetProcAddress(module, "VultraLiveRenderShared"));
        const auto shared_gpu =
            reinterpret_cast<SharedGpuFn>(GetProcAddress(module, "VultraLiveRenderSharedGpu"));
        const auto shared_flagged = reinterpret_cast<SharedFlaggedFn>(
            GetProcAddress(module, "VultraLiveRenderSharedFlagged"));
        const auto shared_flagged_live_before =
            reinterpret_cast<SharedFlaggedLiveBeforeFn>(
                GetProcAddress(module, "VultraLiveRenderSharedFlaggedLiveBefore"));
        const auto shared_flagged_live_resources =
            reinterpret_cast<SharedFlaggedLiveResourcesFn>(
                GetProcAddress(module,
                               "VultraLiveRenderSharedFlaggedLiveResources"));
        const auto shared_flagged_live_depth =
            reinterpret_cast<SharedFlaggedLiveDepthFn>(
                GetProcAddress(module,
                               "VultraLiveRenderSharedFlaggedLiveDepth"));
        const auto shared_flagged_live_depth_resources =
            reinterpret_cast<SharedFlaggedLiveDepthResourcesFn>(
                GetProcAddress(module,
                               "VultraLiveRenderSharedFlaggedLiveDepthResourcesStrided"));
        const auto shared_flagged_live_depth_reference =
            reinterpret_cast<SharedFlaggedLiveDepthReferenceFn>(
                GetProcAddress(module,
                               "VultraLiveRenderSharedFlaggedLiveDepthReference"));
        const auto probe_color = reinterpret_cast<ProbeColorKmtFn>(
            GetProcAddress(module, "VultraLiveRenderProbeColorKmt"));
        const auto aperture_sprite = reinterpret_cast<ApertureSpriteFn>(
            GetProcAddress(module, "VultraLiveRenderApertureSpriteToKmt"));
        const auto validation = reinterpret_cast<ValidationFn>(
            GetProcAddress(module, "VultraLiveRenderLastValidationEnabled"));
        const auto validation_count = reinterpret_cast<ValidationCountFn>(
            GetProcAddress(module, "VultraLiveRenderLastValidationErrorCount"));
        const auto translator = reinterpret_cast<TextFn>(
            GetProcAddress(module, "VultraLiveRenderLastTranslator"));
        const auto backend = reinterpret_cast<TextFn>(
            GetProcAddress(module, "VultraLiveRenderLastBackendPath"));
        const auto denorm = reinterpret_cast<ValidationFn>(
            GetProcAddress(module, "VultraLiveRenderLastDenormFallback"));
        CHECK(version != nullptr);
        CHECK(render != nullptr);
        CHECK(shared != nullptr);
        CHECK(shared_gpu != nullptr);
        CHECK(shared_flagged != nullptr);
        CHECK(shared_flagged_live_before != nullptr);
        CHECK(shared_flagged_live_resources != nullptr);
        CHECK(shared_flagged_live_depth != nullptr);
        CHECK(shared_flagged_live_depth_resources != nullptr);
        CHECK(shared_flagged_live_depth_reference != nullptr);
        CHECK(probe_color != nullptr);
        CHECK(aperture_sprite != nullptr);
        CHECK(validation != nullptr);
        CHECK(validation_count != nullptr);
        CHECK(translator != nullptr);
        CHECK(backend != nullptr);
        CHECK(denorm != nullptr);
        if (version != nullptr) CHECK_EQ(version(), 10u);
        if (probe_color != nullptr) {
            CHECK_EQ(probe_color(nullptr, 0, 0, 0, 0, 0, nullptr, nullptr, 0), 0);
        }
        if (aperture_sprite != nullptr) {
            CHECK_EQ(aperture_sprite(nullptr, nullptr, 0, 0, 0, 0, 0, nullptr,
                                     nullptr, 0),
                     0);
        }
        if (shared_flagged_live_depth != nullptr) {
            const unsigned expected[4] = {};
            char error[128] = {};
            CHECK_EQ(shared_flagged_live_depth(
                         nullptr, nullptr, nullptr, nullptr, nullptr, 0, 0, 0, 0, 0,
                         expected, error, sizeof(error)),
                     0);
        }
        if (shared_flagged_live_depth_resources != nullptr) {
            const unsigned expected[4] = {};
            const unsigned offsets[4] = {};
            const unsigned sizes[4] = {};
            char error[128] = {};
            CHECK_EQ(shared_flagged_live_depth_resources(
                         nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0, 0,
                         offsets, sizes, sizes, 0, 0, offsets, sizes, 0, 0, 0, 0,
                         0, expected, error, sizeof(error)),
                     0);
        }
        if (shared_flagged_live_depth_reference != nullptr) {
            const unsigned offsets[4] = {};
            const unsigned sizes[4] = {};
            char error[128] = {};
            CHECK_EQ(shared_flagged_live_depth_reference(
                         nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
                         nullptr, 0, 0, offsets, sizes, sizes, 0, 0, offsets,
                         sizes, 0, 0, 0, 0, 0, error, sizeof(error)),
                     0);
        }
        if (validation != nullptr) {
            const int state = validation();
            CHECK(state == 0 || state == 1);
        }
        if (validation_count != nullptr) CHECK_EQ(validation_count(), 0u);
        if (denorm != nullptr) {
            const int state = denorm();
            CHECK(state == 0 || state == 1);
        }
        if (translator != nullptr) {
            const char* name = translator();
            CHECK(name != nullptr);
            if (name != nullptr) CHECK(std::string(name) != "external-backend");
        }
        if (backend != nullptr) CHECK(backend() != nullptr);
        if (shared != nullptr) {
            unsigned long long checksum = 0;
            char error[256] = {};
            CHECK_EQ(shared(nullptr, nullptr, 0, 0, 0, 0, 0, 0, &checksum, error,
                            sizeof(error)),
                     0);
            CHECK_EQ(shared("Z:\\vultra-missing-capture", reinterpret_cast<void*>(1), 1920,
                            1080, 28, 0, 0, 1, &checksum, error, sizeof(error)),
                     0);
        }
        if (shared_gpu != nullptr) {
            unsigned checksum[4] = {};
            char error[256] = {};
            CHECK_EQ(shared_gpu(nullptr, nullptr, 0, 0, 0, 0, 0, 0, checksum, error,
                                sizeof(error)),
                     0);
            CHECK_EQ(shared_gpu("Z:\\vultra-missing-capture", reinterpret_cast<void*>(1),
                                1920, 1080, 28, 0, 0, 1, checksum, error, sizeof(error)),
                     0);
        }
        if (shared_flagged != nullptr) {
            unsigned expected[4] = {};
            char error[256] = {};
            CHECK_EQ(shared_flagged(nullptr, nullptr, nullptr, 0, 0, 0, 0, 0, 0,
                                    expected, error, sizeof(error)),
                     0);
            CHECK_EQ(shared_flagged("Z:\\vultra-missing-capture",
                                    reinterpret_cast<void*>(1),
                                    reinterpret_cast<void*>(2), 1920, 1080, 28, 0, 0,
                                    1, expected, error, sizeof(error)),
                     0);
        }
        if (shared_flagged_live_before != nullptr) {
            unsigned expected[4] = {};
            char error[256] = {};
            CHECK_EQ(shared_flagged_live_before(nullptr, nullptr, nullptr, nullptr,
                                                0, 0, 0, 0, 0, 0, expected, error,
                                                sizeof(error)),
                     0);
            CHECK_EQ(shared_flagged_live_before(
                         "Z:\\vultra-missing-capture", reinterpret_cast<void*>(1),
                         reinterpret_cast<void*>(2), reinterpret_cast<void*>(3), 1920,
                         1080, 28, 0, 0, 1, expected, error, sizeof(error)),
                     0);
        }
        if (shared_flagged_live_resources != nullptr) {
            unsigned expected[4] = {};
            char error[256] = {};
            CHECK_EQ(shared_flagged_live_resources(
                         nullptr, nullptr, nullptr, nullptr, nullptr, 0, 0, 0, 0,
                         0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, expected,
                         error, sizeof(error)),
                     0);
            CHECK_EQ(shared_flagged_live_resources(
                         "Z:\\vultra-missing-capture", reinterpret_cast<void*>(1),
                         reinterpret_cast<void*>(2), reinterpret_cast<void*>(3),
                         reinterpret_cast<void*>(4), 1, 1, 0, 0, 0, 0, 0, 0, 0,
                         0, 0, 0, 1920, 1080, 28, 0, 0, 1, expected, error,
                         sizeof(error)),
                     0);
        }
        if (render != nullptr) {
            unsigned char buffer[16] = {};
            size_t written = 0;
            char error[256] = {};
            CHECK_EQ(render(nullptr, buffer, sizeof(buffer), &written, error, sizeof(error)), 0);
            CHECK_EQ(render("Z:\\vultra-missing-capture", buffer, sizeof(buffer), &written, error,
                            sizeof(error)),
                     0);
            CHECK_EQ(render("Z:\\vultra-missing-capture", buffer, 1, &written, error,
                            sizeof(error)),
                     0);
        }
        FreeLibrary(module);
    }
}

VULTRA_TEST(live_renderer_external_rejects_stale_abi3) {
    const auto mock = vultra::paths::ExecutableDir() /
                      "vultra_mock_live_render_stale_abi3.dll";
    CHECK(vultra::platform::FileExists(mock));
    const auto directory =
        std::filesystem::temp_directory_path() /
        ("vultra-live-stale-abi3-" + std::to_string(GetCurrentProcessId()) +
         "-" + vultra::paths::TimestampForFilename());
    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    CHECK(!ec);
    const auto dll = directory / "vultra_live_render.dll";
    std::filesystem::copy_file(
        mock, dll, std::filesystem::copy_options::overwrite_existing, ec);
    CHECK(!ec);
    const std::string renderer_path =
        vultra::platform::Utf8FromWide(dll.wstring());
    {
        const ScopedEnv renderer("VULTRA_LIVE_RENDERER", renderer_path);
        const ScopedEnv external("VULTRA_LIVE_RENDER_EXTERNAL", "1");
        vultra::translate::detail::LiveRendererState state;
        std::string error;
        CHECK(!vultra::translate::detail::EnsureLiveRendererLoaded(state,
                                                                   &error));
        CHECK(error.find("external") != std::string::npos);
        CHECK(!state.ready);
        if (state.module != nullptr) FreeLibrary(state.module);
    }
    {
        const ScopedEnv renderer("VULTRA_LIVE_RENDERER", renderer_path);
        const ScopedEnv external("VULTRA_LIVE_RENDER_EXTERNAL", "0");
        vultra::translate::detail::LiveRendererState state;
        std::string error;
        CHECK(vultra::translate::detail::EnsureLiveRendererLoaded(state,
                                                                   &error));
        CHECK(state.ready);
        CHECK_EQ(state.abi_version, 3u);
        CHECK(!vultra::translate::detail::ExternalLiveAbiSupported(
            state.abi_version, state.translator != nullptr,
            state.validation != nullptr, state.validation_errors != nullptr));
        if (state.module != nullptr) FreeLibrary(state.module);
    }
    std::filesystem::remove_all(directory, ec);
}

VULTRA_TEST(live_helper_abi_and_color_format_mapping) {
    CHECK(!vultra::bench::LiveSharedHelperAbiSupported(2));
    CHECK(vultra::bench::LiveSharedHelperAbiSupported(3));
    CHECK(vultra::bench::LiveSharedHelperAbiSupported(9));
    CHECK(vultra::bench::LiveSharedHelperAbiSupported(10));
    CHECK(!vultra::bench::LiveSharedHelperAbiSupported(11));

    uint32_t vk_format = 0;
    CHECK(vultra::translate::DxgiColorFormatToVk(28, &vk_format));
    CHECK_EQ(vk_format, static_cast<uint32_t>(VK_FORMAT_R8G8B8A8_UNORM));
    CHECK(vultra::translate::DxgiColorFormatToVk(29, &vk_format));
    CHECK_EQ(vk_format, static_cast<uint32_t>(VK_FORMAT_R8G8B8A8_SRGB));
    CHECK(vultra::translate::DxgiColorFormatToVk(87, &vk_format));
    CHECK_EQ(vk_format, static_cast<uint32_t>(VK_FORMAT_B8G8R8A8_UNORM));
    CHECK(vultra::translate::DxgiColorFormatToVk(88, &vk_format));
    CHECK_EQ(vk_format, static_cast<uint32_t>(VK_FORMAT_B8G8R8A8_SRGB));
    CHECK(!vultra::translate::DxgiColorFormatToVk(99, &vk_format));
    CHECK(!vultra::translate::DxgiColorFormatToVk(29, nullptr));
}

VULTRA_TEST(live_renderer_bad_abi_stays_failed) {
    const auto mock = vultra::paths::ExecutableDir() /
                      "vultra_mock_live_render_bad_abi.dll";
    CHECK(vultra::platform::FileExists(mock));
    const auto directory =
        std::filesystem::temp_directory_path() /
        ("vultra-live-bad-abi-" + std::to_string(GetCurrentProcessId()) +
         "-" + vultra::paths::TimestampForFilename());
    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    CHECK(!ec);
    const auto dll = directory / "vultra_live_render.dll";
    std::filesystem::copy_file(
        mock, dll, std::filesystem::copy_options::overwrite_existing, ec);
    CHECK(!ec);
    {
        const ScopedEnv renderer(
            "VULTRA_LIVE_RENDERER",
            vultra::platform::Utf8FromWide(dll.wstring()));
        vultra::translate::detail::LiveRendererState state;
        std::string error;
        CHECK(!vultra::translate::detail::EnsureLiveRendererLoaded(state,
                                                                   &error));
        CHECK(error.find("ABI") != std::string::npos);
        CHECK(state.module != nullptr);
        CHECK(!state.ready);
        error.clear();
        CHECK(!vultra::translate::detail::EnsureLiveRendererLoaded(state,
                                                                   &error));
        CHECK(!state.ready);
        if (state.module != nullptr) FreeLibrary(state.module);
    }
    {
        const ScopedEnv renderer(
            "VULTRA_LIVE_RENDERER",
            std::string(static_cast<size_t>(MAX_PATH) * 2, 'A'));
        vultra::translate::detail::LiveRendererState state;
        std::string error;
        CHECK(!vultra::translate::detail::EnsureLiveRendererLoaded(state,
                                                                   &error));
        CHECK(error.find("too long") != std::string::npos);
    }
    std::filesystem::remove_all(directory, ec);
}

VULTRA_TEST(live_frame_ordinal_resets_on_present_signal) {
    using namespace vultra::translate::detail;
    SetEnvironmentVariableW(L"VULTRA_LIVE_RENDER_FRAME_LOG", L"1");
    ResetFrameDrawOrdinal();
    (void)ConsumeFrameReset();
    CHECK_EQ(NextFrameDrawOrdinal(nullptr), 0u);
    CHECK_EQ(NextFrameDrawOrdinal(nullptr), 1u);
    SignalFrameReset();
    CHECK_EQ(NextFrameDrawOrdinal(nullptr), 0u);
    CHECK_EQ(NextFrameDrawOrdinal(nullptr), 1u);
}

VULTRA_TEST(live_depth_bundle_layout) {
    using namespace vultra::translate::detail;
    const uint32_t vb_sizes[3] = {48, 32, 20};
    const uint32_t cb_sizes[4] = {48, 176, 368, 32};
    LiveDepthBundleLayout layout;
    CHECK(ComputeLiveDepthBundleLayout(vb_sizes, 12, cb_sizes, &layout));
    CHECK_EQ(layout.vb_offset[0], 0u);
    CHECK_EQ(layout.vb_offset[1], 256u);
    CHECK_EQ(layout.vb_offset[2], 512u);
    CHECK_EQ(layout.ib_offset, 768u);
    CHECK_EQ(layout.cb_offset[0], 1024u);
    CHECK_EQ(layout.cb_offset[1], 1280u);
    CHECK_EQ(layout.cb_offset[2], 1536u);
    CHECK_EQ(layout.cb_offset[3], 2048u);
    CHECK_EQ(layout.width, 2304u);
    CHECK_EQ(layout.height, 1u);
    CHECK_EQ(layout.packed_size, 2304u);
    CHECK_EQ(layout.dispatch_groups, 9u);
    CHECK(ComputeLiveDepthBundleLayout(nullptr, 12, cb_sizes, &layout) == false);
    CHECK(ComputeLiveDepthBundleLayout(vb_sizes, 12, nullptr, &layout) == false);
    CHECK(ComputeLiveDepthBundleLayout(vb_sizes, 12, cb_sizes, nullptr) == false);
    const uint32_t huge_vb[3] = {UINT32_MAX, UINT32_MAX, UINT32_MAX};
    CHECK(ComputeLiveDepthBundleLayout(huge_vb, UINT32_MAX, cb_sizes, &layout) ==
          false);
    const uint32_t huge_cb[4] = {UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX};
    const uint32_t small_vb[3] = {0, 0, 0};
    CHECK(ComputeLiveDepthBundleLayout(small_vb, 0, huge_cb, &layout) == false);
    // Zero total size is rejected, not treated as a valid empty dispatch.
    const uint32_t zero_cb[4] = {0, 0, 0, 0};
    CHECK(ComputeLiveDepthBundleLayout(small_vb, 0, zero_cb, &layout) == false);
    // Largest single-buffer bundle that still fits the dispatch dimension.
    const uint32_t max_vb[3] = {16760832, 0, 0};
    CHECK(ComputeLiveDepthBundleLayout(max_vb, 0, zero_cb, &layout));
    CHECK_EQ(layout.width, 16384u);
    CHECK_EQ(layout.height, 1023u);
    CHECK_EQ(layout.dispatch_groups, 65472u);
    const uint32_t over_vb[3] = {16777216, 0, 0};
    CHECK(ComputeLiveDepthBundleLayout(over_vb, 0, zero_cb, &layout) == false);
}

VULTRA_TEST(live_bundle_layout_bounds) {
    vultra::translate::detail::LiveBundleLayout layout;
    CHECK(vultra::translate::detail::ComputeLiveBundleLayout(
        1048576, 131072, 48, 176, 368, &layout));
    CHECK_EQ(layout.vb_offset, 0u);
    CHECK_EQ(layout.ib_offset, 1048576u);
    CHECK_EQ(layout.width, 16384u);
    CHECK_EQ(layout.dispatch_groups,
             (layout.width * layout.height + 255u) / 256u);
    CHECK(layout.packed_size >= 1048576u + 131072u + 48u + 176u + 368u);
    CHECK(vultra::translate::detail::ComputeLiveBundleLayout(
        16760832, 0, 0, 0, 0, &layout));
    CHECK_EQ(layout.height, 1023u);
    CHECK_EQ(layout.dispatch_groups, 65472u);
    CHECK(vultra::translate::detail::ComputeLiveBundleLayout(
        16777216, 0, 0, 0, 0, &layout) == false);
    CHECK(vultra::translate::detail::ComputeLiveBundleLayout(
        20000000, 131072, 48, 176, 368, &layout) == false);
    CHECK(vultra::translate::detail::ComputeLiveBundleLayout(
        UINT32_MAX, UINT32_MAX, 1, 1, 1, &layout) == false);
    CHECK(vultra::translate::detail::ComputeLiveBundleLayout(
        0, 0, 0, 0, 0, &layout) == false);
}

VULTRA_TEST(live_renderer_rejects_malformed_capture) {
    wchar_t module_path[MAX_PATH] = {};
    const DWORD length = GetModuleFileNameW(nullptr, module_path, MAX_PATH);
    CHECK(length > 0 && length < MAX_PATH);
    std::filesystem::path directory(module_path);
    directory = directory.parent_path();
    const auto dll = directory / L"vultra_live_render.dll";
    HMODULE module = LoadLibraryW(dll.c_str());
    CHECK(module != nullptr);
    if (module == nullptr) return;
    using SharedGpuFn = int (*)(const char*, void*, unsigned, unsigned, unsigned,
                                unsigned long long, int, int, unsigned*, char*, size_t);
    const auto shared_gpu = reinterpret_cast<SharedGpuFn>(
        GetProcAddress(module, "VultraLiveRenderSharedGpu"));
    CHECK(shared_gpu != nullptr);
    if (shared_gpu != nullptr) {
        const auto capture =
            std::filesystem::temp_directory_path() /
            ("vultra-live-malformed-" + std::to_string(GetCurrentProcessId()) +
             "-" + vultra::paths::TimestampForFilename());
        std::error_code ec;
        std::filesystem::create_directories(capture, ec);
        CHECK(!ec);
        CHECK(vultra::platform::WriteTextFile(capture / "manifest.txt",
                                              "draw_index=1\n"));
        unsigned checksum[4] = {};
        char error[256] = {};
        const auto capture_text =
            vultra::platform::Utf8FromWide(capture.wstring());
        CHECK_EQ(shared_gpu(capture_text.c_str(), reinterpret_cast<void*>(1),
                            1920, 1080, 28, 0, 0, 1, checksum, error,
                            sizeof(error)),
                 0);
        CHECK(std::string(error).find(
                  "manifest.txt is missing required draw fields") !=
              std::string::npos);
        std::filesystem::remove_all(capture, ec);
    }
    FreeLibrary(module);
}

} // namespace

int main() {
    size_t failed = 0;
    for (const auto& test : Registry()) {
        try {
            test.function();
            std::printf("[ PASS ] %s\n", test.name.c_str());
            std::fflush(stdout);
        } catch (const std::exception& error) {
            ++failed;
            std::printf("[ FAIL ] %s\n         %s\n", test.name.c_str(), error.what());
            std::fflush(stdout);
        } catch (...) {
            ++failed;
            std::printf("[ FAIL ] %s\n         unknown exception\n", test.name.c_str());
            std::fflush(stdout);
        }
    }
    std::printf("\n%zu test(s), %zu failure(s)\n", Registry().size(), failed);
    return failed == 0 ? 0 : 1;
}
