#pragma once

#include "vultra/benchmark/report.hpp"
#include "vultra/vulkan/instance.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace vultra::bench {

struct BenchmarkOptions {
    std::string benchmark = "all"; // compute | render | all
    uint32_t width = 3840;
    uint32_t height = 2160;
    uint32_t iterations = 5;
    uint32_t compute_passes = 128;
    uint32_t render_layers = 48;
    uint32_t render_passes = 32;
    uint32_t seed = 0x1337;
    bool multi_gpu = true;
    bool validation = false;
    std::vector<uint32_t> gpu_indices; // empty = all usable
    // Optional synchronous output. Render benchmarks fill this with the
    // composed distributed frame, or the single-GPU reference when the
    // distributed path did not run.
    std::vector<uint32_t>* composed_output = nullptr;
};

using ProgressCallback = std::function<void(const std::string&)>;

class BenchmarkHarness {
public:
    BenchmarkHarness(vk::Loader& loader, vk::Instance& instance);

    // Enumerates GPUs and runs the requested benchmark(s). Never throws for
    // expected failures; the result records them.
    SuiteResult Run(const BenchmarkOptions& options, std::string* error,
                    const ProgressCallback& progress = {});

    // Enumerates GPUs without running a workload (used by --list-gpus and the UI).
    SuiteResult List(std::string* error, bool validation_requested = false);

    vk::Loader& loader() { return loader_; }
    vk::Instance& instance() { return instance_; }

private:
    vk::Loader& loader_;
    vk::Instance& instance_;
};

} // namespace vultra::bench
