#pragma once

#include <cstdint>
#include <string>

#include "vultra/core/json.hpp"

namespace vultra::translate {

// Clears a synthetic D32_FLOAT_S8X24 texture to depth 1.0 and a caller-chosen
// stencil value, then runs the same CaptureDepthStencil copy/staging helper
// used by the draw proxy. It verifies that the D3D11 readback exposes the
// nonzero stencil byte at texel offset 4 and the 1.0 float depth word. This is
// a capture-path self-test, not a game capture or a Vulkan replay.
struct StencilReadbackProbeResult {
    bool success = false;
    std::string error;
    std::string device_name;
    std::string capture_dir;
    bool warp = false;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t requested_stencil = 0;
    uint32_t observed_stencil = 0;
    uint32_t mismatched_texels = 0;
    uint32_t depth_mismatched_texels = 0;
    uint32_t distinct_stencil_values = 0;
    uint64_t checksum = 0;
    std::string note;
};

StencilReadbackProbeResult RunD3D11StencilReadbackProbe(uint32_t width,
                                                        uint32_t height,
                                                        uint32_t stencil_value,
                                                        bool warp);

json::Value StencilReadbackProbeToJson(const StencilReadbackProbeResult& result,
                                       const std::string& build,
                                       const std::string& timestamp);

} // namespace vultra::translate
