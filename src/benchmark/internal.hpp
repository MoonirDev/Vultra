#pragma once

#include "vultra/benchmark/harness.hpp"

namespace vultra::bench {

BenchmarkResult RunComputeBenchmark(vk::Loader& loader,
                                    const std::vector<gpu::GpuInfo>& gpus,
                                    const BenchmarkOptions& options,
                                    const ProgressCallback& progress);

BenchmarkResult RunRenderBenchmark(vk::Loader& loader,
                                   const std::vector<gpu::GpuInfo>& gpus,
                                   const BenchmarkOptions& options,
                                   const ProgressCallback& progress);

} // namespace vultra::bench
