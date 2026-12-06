#include "vultra/benchmark/harness.hpp"
#include "benchmark/common.hpp"
#include "benchmark/internal.hpp"
#include "vultra/core/logging.hpp"
#include "vultra/core/version.hpp"

namespace vultra::bench {

BenchmarkHarness::BenchmarkHarness(vk::Loader& loader, vk::Instance& instance) : loader_(loader), instance_(instance) {}

SuiteResult BenchmarkHarness::List(std::string* error, bool validation_requested) {
    SuiteResult suite;
    suite.tool_version = std::string(VersionString());
    suite.build = BuildInfoSummary();
    suite.timestamp_utc = UtcTimestamp();
    suite.host_name = HostName();
    suite.cpu = HostCpu();
    suite.os = HostOs();
    suite.validation_requested = validation_requested;
    suite.validation_enabled = instance_.validation_enabled();
    suite.validation_note = std::string(instance_.validation_note());

    std::string enumerate_error;
    const auto gpus = instance_.EnumerateGpus(&enumerate_error);
    if (gpus.empty()) {
        if (error) *error = enumerate_error.empty() ? "no Vulkan devices found" : enumerate_error;
        return suite;
    }
    for (const auto& gpu : gpus) {
        suite.gpus.push_back(MakeGpuRunInfo(gpu, gpu.usable_for_benchmark(), false));
    }
    return suite;
}

SuiteResult BenchmarkHarness::Run(const BenchmarkOptions& options, std::string* error,
                                  const ProgressCallback& progress) {
    SuiteResult suite;
    suite.tool_version = std::string(VersionString());
    suite.build = BuildInfoSummary();
    suite.timestamp_utc = UtcTimestamp();
    suite.host_name = HostName();
    suite.cpu = HostCpu();
    suite.os = HostOs();
    suite.validation_requested = options.validation;
    suite.validation_enabled = instance_.validation_enabled();
    suite.validation_note = std::string(instance_.validation_note());
    suite.width = options.width;
    suite.height = options.height;
    suite.iterations = options.iterations;
    suite.compute_passes = options.compute_passes;
    suite.render_passes = options.render_passes;
    suite.render_layers = options.render_layers;
    suite.seed = options.seed;
    suite.multi_gpu_requested = options.multi_gpu;

    std::string enumerate_error;
    const auto gpus = instance_.EnumerateGpus(&enumerate_error);
    if (gpus.empty()) {
        if (error) *error = enumerate_error.empty() ? "no Vulkan devices found" : enumerate_error;
        return suite;
    }

    for (const uint32_t requested : options.gpu_indices) {
        const bool found = std::any_of(gpus.begin(), gpus.end(),
                                       [&](const gpu::GpuInfo& gpu) { return gpu.index == requested; });
        if (!found) {
            if (error) *error = "requested GPU index " + std::to_string(requested) + " was not enumerated";
            return suite;
        }
    }

    const auto is_selected = [&](const gpu::GpuInfo& gpu) {
        if (!gpu.usable_for_benchmark()) return false;
        if (options.gpu_indices.empty()) return true;
        return std::find(options.gpu_indices.begin(), options.gpu_indices.end(), gpu.index) !=
               options.gpu_indices.end();
    };
    std::vector<gpu::GpuInfo> selected_gpus;
    for (const auto& gpu : gpus) {
        if (is_selected(gpu)) selected_gpus.push_back(gpu);
    }
    SortGpusForBenchmark(selected_gpus);
    const uint32_t reference_index =
        selected_gpus.empty() ? UINT32_MAX : selected_gpus.front().index;

    uint32_t selected_count = 0;
    for (const auto& gpu : gpus) {
        const bool selected = is_selected(gpu) && (options.multi_gpu || gpu.index == reference_index);
        if (selected) ++selected_count;
        suite.gpus.push_back(MakeGpuRunInfo(gpu, gpu.usable_for_benchmark(), selected));
    }
    if (selected_count == 0) {
        if (error) *error = "no usable GPU selected (graphics+compute queue and timestamps required)";
        return suite;
    }

    if (progress) {
        progress(std::to_string(gpus.size()) + " GPU(s) detected, " + std::to_string(selected_count) + " selected");
    }

    const bool run_compute = options.benchmark == "all" || options.benchmark == "compute";
    const bool run_render = options.benchmark == "all" || options.benchmark == "render";
    if (!run_compute && !run_render) {
        if (error) *error = "unknown benchmark '" + options.benchmark + "' (expected all, compute or render)";
        return suite;
    }

    const auto mark_participation = [&](const BenchmarkResult& result) {
        for (const uint32_t index : result.participating_gpus) {
            for (auto& gpu : suite.gpus) {
                if (gpu.index == index) gpu.participated = true;
            }
        }
    };
    if (run_compute) {
        auto result = RunComputeBenchmark(loader_, gpus, options, progress);
        mark_participation(result);
        suite.benchmarks.push_back(std::move(result));
    }
    if (run_render) {
        auto result = RunRenderBenchmark(loader_, gpus, options, progress);
        mark_participation(result);
        suite.benchmarks.push_back(std::move(result));
    }
    return suite;
}

} // namespace vultra::bench
