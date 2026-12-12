#pragma once

#include "vultra/core/json.hpp"

#include <cstdint>
#include <string>

namespace vultra::translate {

struct D3d11FeatureInfo {
    bool attempted = false;
    bool device_created = false;
    int32_t hresult = 0;
    int32_t hardware_hresult = 0;
    bool warp_fallback = false;
    int32_t feature_level = 0;
    std::string driver_type_requested;
    bool cleanup_ok = true;
    std::string error;
};

struct D3d12FeatureInfo {
    bool attempted = false;
    bool device_created = false;
    bool feature_levels_reported = false;
    int32_t hresult = 0;
    int32_t max_feature_level = 0;
    bool cleanup_ok = true;
    std::string error;
};

struct D3d9FeatureInfo {
    bool attempted = false;
    bool runtime_available = false;
    bool caps_reported = false;
    uint32_t vendor_id = 0;
    uint32_t device_id = 0;
    uint32_t vertex_shader_version = 0;
    uint32_t pixel_shader_version = 0;
    uint32_t max_texture_width = 0;
    uint32_t max_texture_height = 0;
    std::string device_name;
    bool device_created = false;
    bool shaders_created = false;
    bool draw_ok = false;
    bool readback_ok = false;
    uint64_t rendered_checksum = 0;
    uint32_t center_pixel = 0;
    uint32_t center_rgba[4] = {};
    bool readback_match = false;
    uint64_t cpu_checksum = 0;
    uint32_t mismatched_pixels = 0;
    std::string error;
};

struct OpenGlFeatureInfo {
    bool attempted = false;
    bool context_created = false;
    bool shader_compiled = false;
    bool program_linked = false;
    bool fbo_created = false;
    bool draw_ok = false;
    bool readback_ok = false;
    uint64_t rgba_checksum = 0;
    uint32_t center_pixel = 0;
    uint32_t center_rgba[4] = {};
    bool readback_match = false;
    uint64_t cpu_checksum = 0;
    uint32_t mismatched_pixels = 0;
    std::string version;
    std::string glsl_version;
    std::string renderer;
    std::string vendor;
    bool cleanup_ok = true;
    std::string error;
};

struct D3d9CaptureResult {
    bool attempted = false;
    bool capture_written = false;
    std::string capture_dir;
    std::string vs_hash;
    std::string ps_hash;
    uint64_t before_checksum = 0;
    uint64_t after_checksum = 0;
    std::string error;
};

struct FeatureProbeResult {
    // success requires all three devices/contexts, a successful D3D12
    // feature-level query, and checked cleanup.
    bool success = false;
    bool all_created = false;
    std::string outcome;
    std::string error;
    D3d11FeatureInfo d3d11;
    D3d12FeatureInfo d3d12;
    D3d9FeatureInfo d3d9;
    OpenGlFeatureInfo opengl;
    bool cleanup_ok = false;
    std::string cleanup_error;
};

// Opt-in feature-level probe. Deliberately creates a D3D11 device, a D3D12
// device and an OpenGL context, reports the actual feature levels/version, and
// releases everything. It does not render, present, hook, inject or touch a
// game process.
FeatureProbeResult RunFeatureProbe();

// Captures one indexed D3D9 draw (device state, shader bytecode, buffers,
// textures, render target before/after) into the Vultra capture format.
// D3D9 shader bytecode is not DXBC, so the capture cannot be replayed through
// the external DXBC backend until a D3D9 translation path exists.
D3d9CaptureResult RunD3d9Capture(const std::string& capture_dir);

json::Value D3d9CaptureToJson(const D3d9CaptureResult& result,
                             const std::string& build,
                             const std::string& timestamp);

json::Value FeatureProbeToJson(const FeatureProbeResult& result, const std::string& build,
                               const std::string& timestamp);

} // namespace vultra::translate
