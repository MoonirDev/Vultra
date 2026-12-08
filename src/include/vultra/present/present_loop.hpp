#pragma once

#include "vultra/core/json.hpp"
#include "vultra/gpu/gpu_info.hpp"
#include "vultra/vulkan/instance.hpp"
#include "vultra/vulkan/loader.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace vultra::present {

struct LoopOptions {
    uint32_t width = 1280;
    uint32_t height = 720;
    const std::vector<uint32_t>* base_pixels = nullptr;
    // Optional precomputed frame sequence (for example AFR output). When set,
    // each loop iteration presents frames[frame % frames->size()] instead of
    // animating base_pixels. Every frame must be width*height uint32 pixels.
    const std::vector<std::vector<uint32_t>>* frame_sequence = nullptr;
    uint32_t frames = 120;
    uint32_t target_fps = 60;
    uint32_t recreate_every = 0; // 0 = only on resize/out-of-date
    // Optional deterministic resize diagnostics for the loop.
    uint32_t resize_at_frame = 0;
    uint32_t resize_back_at_frame = 0;
    uint32_t resize_width = 0;
    uint32_t resize_height = 0;
};

struct LoopResult {
    bool success = false;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t swapchain_width = 0;
    uint32_t swapchain_height = 0;
    uint32_t recreate_every = 0;
    uint32_t resize_at_frame = 0;
    uint32_t resize_back_at_frame = 0;
    uint32_t resize_width = 0;
    uint32_t resize_height = 0;
    std::string format;
    std::string present_mode;
    bool readback_supported = false;
    uint32_t frames_requested = 0;
    uint32_t frames_presented = 0;
    uint32_t frames_validated = 0;
    uint32_t readback_mismatches = 0;
    uint32_t unvalidated_frames = 0;
    uint32_t paused_frames = 0;
    uint32_t recreations = 0;
    uint32_t explicit_recreations = 0;
    uint32_t out_of_date_recreations = 0;
    uint32_t suboptimal_recreations = 0;
    uint32_t resize_events = 0;
    uint32_t resize_recreations = 0;
    uint32_t resized_frames = 0; // compatibility alias for resize_events
    double target_fps = 0.0;
    double average_fps = 0.0;
    double average_paced_ms = 0.0;
    double p95_paced_ms = 0.0;
    double average_work_ms = 0.0;
    double p95_work_ms = 0.0;
    uint64_t base_checksum = 0;
    std::string outcome;
    std::string error;
};

// Persistent-window continuous presentation. The base frame is validated by
// the caller; this loop animates it deterministically, presents N frames at a
// target FPS, recreates the swapchain on resize/out-of-date/explicit intervals,
// and validates each presented image by readback when the extent permits it.
LoopResult PresentLoop(vk::Loader& loader, vk::Instance& instance, const gpu::GpuInfo& gpu,
                       const LoopOptions& options);

json::Value LoopResultToJson(const LoopResult& result, const std::string& build,
                             const std::string& timestamp);

} // namespace vultra::present
