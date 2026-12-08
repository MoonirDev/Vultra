#pragma once

#include "vultra/core/json.hpp"
#include "vultra/gpu/gpu_info.hpp"
#include "vultra/vulkan/loader.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace vultra::bench {

// A real consecutive-frame sequence captured by the DXGI swapchain proxy at
// Present. Frames are stored as packed RGBA8 uint32 values (R in the low byte)
// regardless of whether the captured swapchain format was RGBA or BGRA.
struct CapturedFrameSequence {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t dxgi_format = 0;
    std::string capture_dir;
    std::vector<std::vector<uint32_t>> frames;
    std::vector<uint64_t> checksums;
};

CapturedFrameSequence LoadCapturedFrameSequence(const std::string& directory,
                                                uint32_t max_frames,
                                                std::string* error);

struct CapturedFrameTemporalMetrics {
    bool compatible = true;
    std::string reason;
    uint32_t max_changed_pixels = 0;
    double max_changed_fraction = 0.0;
    uint32_t max_delta = 0;
    double mean_delta = 0.0;
};

// Conservative proxy for temporal-effect compatibility. It measures the
// maximum inter-frame changed-pixel fraction and channel delta; it is not a
// TAA/motion-vector detector. A large cut or discontinuity disables AFR.
CapturedFrameTemporalMetrics AnalyzeCapturedFrames(
    const std::vector<std::vector<uint32_t>>& frames,
    uint32_t max_changed_percent, uint32_t max_delta_threshold);

struct CapturedAfrOptions {
    std::vector<uint32_t> gpu_indices;
    uint32_t max_changed_percent = 25;
    uint32_t max_delta_threshold = 192;
    bool force_temporal_fallback = false;
    bool force_secondary_roundtrip_failure = false;
    bool validation = false;
};

struct CapturedAfrResult {
    bool success = false;
    std::string error;
    CapturedFrameSequence sequence;
    CapturedFrameTemporalMetrics temporal;
    bool temporal_compatible = true;
    bool single_gpu_fallback = false;
    std::string fallback_reason;
    std::vector<uint32_t> gpu_indices;
    std::vector<std::string> gpu_names;
    std::vector<uint32_t> assigned_gpu_indices;
    std::vector<uint32_t> effective_gpu_indices;
    std::vector<bool> fallback;
    std::vector<uint64_t> frame_checksums;
    uint32_t fallback_frames = 0;
};

// Loads the captured frames, checks temporal compatibility, and executes each
// frame through a GPU upload/copy/readback round-trip on its assigned GPU. A
// secondary mismatch/failure or an incompatible sequence falls back to the
// primary GPU. The returned sequence is suitable for PresentLoop.
CapturedAfrResult RunCapturedAfr(vk::Loader& loader,
                                 const std::vector<gpu::GpuInfo>& gpus,
                                 const std::string& capture_dir,
                                 const CapturedAfrOptions& options);

json::Value CapturedAfrToJson(const CapturedAfrResult& result,
                              const std::string& build,
                              const std::string& timestamp);

} // namespace vultra::bench
