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
    bool success = false;
    bool pixels_match = false;
    uint32_t max_delta = 0;
    uint32_t mismatched_pixels = 0;
    uint64_t rendered_checksum = 0;
    uint64_t reference_checksum = 0;
};

// Replays a validated frame-range capture draw by draw through the existing
// per-draw Vulkan replay paths. The first draw uses its captured before image;
// each later draw receives the previous replay's rendered pixels as its before
// image. The final comparison is the last draw's captured after image.
struct FrameSequenceReplayResult {
    bool success = false;
    std::string outcome;
    std::string error;
    std::string capture_dir;
    uint32_t draw_count = 0;
    uint32_t matched_draws = 0;
    bool final_match = false;
    uint32_t final_max_delta = 0;
    uint32_t final_mismatched_pixels = 0;
    uint64_t final_rendered_checksum = 0;
    uint64_t final_reference_checksum = 0;
    std::vector<FrameSequenceDrawResult> draws;
};

FrameSequenceReplayResult RunCapturedFrameSequence(
    const std::string& capture_dir, bool validation, int gpu_index);

json::Value FrameSequenceToJson(const FrameSequenceReplayResult& result,
                                const std::string& build,
                                const std::string& timestamp);

} // namespace vultra::translate
