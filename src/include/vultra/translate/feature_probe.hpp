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

struct OpenGlFeatureInfo {
    bool attempted = false;
    bool context_created = false;
    std::string version;
    std::string renderer;
    std::string vendor;
    bool cleanup_ok = true;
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
    OpenGlFeatureInfo opengl;
    bool cleanup_ok = false;
    std::string cleanup_error;
};

// Opt-in feature-level probe. Deliberately creates a D3D11 device, a D3D12
// device and an OpenGL context, reports the actual feature levels/version, and
// releases everything. It does not render, present, hook, inject or touch a
// game process.
FeatureProbeResult RunFeatureProbe();

json::Value FeatureProbeToJson(const FeatureProbeResult& result, const std::string& build,
                               const std::string& timestamp);

} // namespace vultra::translate
