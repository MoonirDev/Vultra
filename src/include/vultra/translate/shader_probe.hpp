#pragma once

#include "vultra/core/json.hpp"

#include <cstdint>
#include <string>

namespace vultra::translate {

struct ShaderProbeResult {
    bool success = false;
    std::string outcome;
    std::string error;
    bool app_capture_ok = false;
    uint32_t shaders_captured = 0;
    uint32_t vs_dxbc_bytes = 0;
    uint32_t ps_dxbc_bytes = 0;
    uint32_t vs_spirv_bytes = 0;
    uint32_t ps_spirv_bytes = 0;
    std::string vs_dxbc_hash;
    std::string ps_dxbc_hash;
    std::string vs_spirv_hash;
    std::string ps_spirv_hash;
    bool dxc_found = false;
    bool vs_compile_ok = false;
    bool ps_compile_ok = false;
    bool spirv_val_found = false;
    bool spirv_val_ok = false;
    bool validation_requested = false;
    bool validation_enabled = false;
    std::string validation_note;
    bool pipeline_created = false;
    bool render_ok = false;
    bool pixels_match = false;
    bool reference_available = false;
    bool comparison_ran = false;
    uint32_t max_delta = 0;
    uint64_t rendered_checksum = 0;
    std::string d3d11_reference_checksum;
    uint32_t reference_width = 0;
    uint32_t reference_height = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    std::string format;
    std::string dxc_path;
    std::string spirv_val_path;
    std::string error_detail;
};

// Runs the standalone D3D11 app through the staged proxies (which captures its
// HLSL/DXBC via the D3DCompiler proxy), compiles the captured HLSL to SPIR-V
// with dxc, validates it with spirv-val, and renders it offscreen on Vulkan for
// a pixel comparison against the app's known constant-color output.
ShaderProbeResult RunShaderProbe(bool validation);

json::Value ShaderProbeToJson(const ShaderProbeResult& result, const std::string& build,
                              const std::string& timestamp);

} // namespace vultra::translate
