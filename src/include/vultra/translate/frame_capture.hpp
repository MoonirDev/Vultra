#pragma once

#include "vultra/core/json.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace vultra::translate {

// One captured draw in a frame-range capture (VULTRA_DRAW_FULL_RANGE). The
// proxy writes each draw to base\draw_<ordinal> and appends a line to
// base\frame.txt.
struct FrameDrawSummary {
    uint32_t ordinal = 0;
    uint32_t rtv_format = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t samples = 0;
    uint32_t rtv_id = 0;
    uint32_t rtv_resource_id = 0;
    uint32_t depth = 0;
    std::string vs_hash;
    std::string ps_hash;
    bool has_before = false;
    bool has_after = false;
    uint64_t before_checksum = 0;
    uint64_t after_checksum = 0;
};

// Validation of a frame-range capture. It checks that the frame manifest is
// present, every draw manifest parses, and draws on the same target chain
// within that target group (draw N's rtv_after equals the next draw's
// rtv_before). Targets are grouped by stable rtv_resource_id when present and
// by format/extent/samples otherwise. This is capture coverage, not a Vulkan
// replay of the frame; `valid` does not imply a single replayable target.
struct FrameCaptureValidation {
    bool valid = false;
    std::string error;
    std::string capture_dir;
    uint32_t range_start = 0;
    uint32_t range_end = 0;
    uint32_t draw_count = 0;
    uint32_t target_groups = 0;
    uint32_t chained_pairs = 0;
    uint32_t chain_mismatches = 0;
    // Breaks explained by an intervening copy into or clear of the target.
    uint32_t explained_breaks = 0;
    uint64_t first_before_checksum = 0;
    uint64_t last_after_checksum = 0;
    std::vector<FrameDrawSummary> draws;
};

FrameCaptureValidation ValidateCapturedFrame(const std::string& capture_dir);

json::Value FrameValidationToJson(const FrameCaptureValidation& result,
                                  const std::string& build,
                                  const std::string& timestamp);

} // namespace vultra::translate
