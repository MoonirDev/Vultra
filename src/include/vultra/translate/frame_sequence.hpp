#pragma once

#include "vultra/core/json.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace vultra::translate {

struct FrameSequenceDrawResult {
    uint32_t ordinal = 0;
    std::string outcome;
    std::string error;
    std::string translator;
    int gpu_index = -1;
    std::string vulkan_gpu;
    bool success = false;
    bool pixels_match = false;
    bool validation_clean = false;
    uint32_t validation_error_count = 0;
    uint32_t max_delta = 0;
    uint32_t mismatched_pixels = 0;
    uint64_t rendered_checksum = 0;
    uint64_t reference_checksum = 0;
    double replay_ms = 0.0;
    bool depth_carried = false;
    uint64_t carried_depth_checksum = 0;
    uint64_t rendered_depth_checksum = 0;
};

// Replays a validated frame-range capture draw by draw through the existing
// per-draw Vulkan replay paths. The first draw uses its captured before image;
// each later draw receives the previous replay's rendered pixels as its before
// image. The final comparison is the last draw's captured after image.
struct FrameSequenceReplayResult {
    bool success = false;
    bool perturbed_feed = false;
    std::string outcome;
    std::string error;
    std::string capture_dir;
    uint32_t range_start = 0;
    uint32_t range_end = 0;
    uint32_t target_groups = 0;
    uint32_t chained_pairs = 0;
    bool validation_requested = false;
    bool validation_clean = true;
    uint32_t validation_error_count = 0;
    int gpu_index = -1;
    bool external_backend = false;
    bool multi_group = false;
    std::string shader_dir;
    uint32_t draw_count = 0;
    uint32_t matched_draws = 0;
    uint32_t applied_clears = 0;
    uint32_t skipped_clears = 0;
    uint32_t unhandled_events = 0;
    bool final_match = false;
    uint32_t final_max_delta = 0;
    uint32_t final_mismatched_pixels = 0;
    uint64_t final_rendered_checksum = 0;
    uint64_t final_reference_checksum = 0;
    bool image_exported = false;
    std::string image_path;
    std::string image_error;
    uint32_t image_width = 0;
    uint32_t image_height = 0;
    uint64_t image_checksum = 0;
    std::vector<FrameSequenceDrawResult> draws;
};

FrameSequenceReplayResult RunCapturedFrameSequence(
    const std::string& capture_dir, bool validation, int gpu_index,
    bool perturb_intermediate = false, const std::string& image_path = {},
    const std::string& shader_dir = {}, bool external_backend = false,
    const std::vector<int>& gpu_assignment = {}, bool multi_group = false);

json::Value FrameSequenceToJson(const FrameSequenceReplayResult& result,
                                const std::string& build,
                                const std::string& timestamp);

} // namespace vultra::translate
