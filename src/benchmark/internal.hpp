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

struct AfrRenderOptions {
    uint32_t width = 1280;
    uint32_t height = 720;
    uint32_t unique_frames = 8;
    uint32_t layers = 8;
    uint32_t passes = 8;
    uint32_t seed = 0x1337;
    std::vector<uint32_t> gpu_indices;
    // Test hook: corrupt one pixel of each secondary frame so the primary
    // reference comparison and fallback substitution path is exercised.
    bool force_secondary_mismatch = false;
};

struct AfrFrameSet {
    bool success = false;
    std::string error;
    std::vector<std::vector<uint32_t>> frames;
    std::vector<uint32_t> frame_gpu_slots;
    std::vector<uint32_t> frame_assigned_gpu_indices;
    std::vector<uint32_t> frame_gpu_indices; // effective GPU after fallback
    std::vector<bool> fallback;
    std::vector<uint64_t> checksums;
    std::vector<uint32_t> gpu_indices;
    std::vector<std::string> gpu_names;
    uint32_t fallback_frames = 0;
    bool single_gpu_fallback = false;
};

// Deterministic AFR helpers, exposed for unit tests.
uint32_t AfrFrameGpu(uint32_t frame, uint32_t gpu_count);
uint32_t AfrFrameSeed(uint32_t seed, uint32_t frame);

// Renders a set of unique frames on alternating GPUs. Every frame assigned to
// a secondary GPU is compared byte-for-byte with the same seed rendered on the
// primary GPU; a mismatch or failure substitutes the primary frame and counts a
// fallback. Fewer than two usable GPUs is an explicit single-GPU fallback.
AfrFrameSet RenderAfrFrames(vk::Loader& loader,
                            const std::vector<gpu::GpuInfo>& gpus,
                            const AfrRenderOptions& options);

} // namespace vultra::bench
