#pragma once

#include "vultra/core/json.hpp"

#include <cstdint>
#include <string>

namespace vultra::translate {

struct SamplePathResult {
    bool attempted = false;
    bool loaded = false;
    std::string source_path;
    std::string module_path;
    std::string real_dll_path;
    bool entry_resolved = false;
    int32_t create_hresult = 0;
    int32_t vs_hresult = 0;
    int32_t ps_hresult = 0;
    int32_t map_hresult = 0;
    int32_t present_hresult = 0;
    bool device_created = false;
    bool swapchain_created = false;
    bool vs_compiled = false;
    bool ps_compiled = false;
    bool pipeline_created = false;
    bool draw_issued = false;
    bool readback_ok = false;
    bool pixels_match = false;
    bool present_ok = false;
    bool present_occluded = false;
    std::string driver_type_requested;
    int32_t feature_level = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t max_delta = 0;
    std::string format;
    uint64_t checksum = 0;
    std::string vs_error;
    std::string ps_error;
    std::string error;
};

struct SampleProbeResult {
    bool success = false;
    std::string outcome;
    std::string error;
    SamplePathResult direct;
    SamplePathResult proxy;
    bool entry_points_differ = false;
    bool proxy_forwarded_to_system32 = false;
    bool checksum_match = false;
    bool match = false;
    bool cleanup_ok = false;
    std::string cleanup_error;
};

// Opt-in shader-driven pass-through sample. Compiles HLSL at runtime, creates
// a vertex/pixel pipeline, draws a fullscreen triangle through either
// System32\d3d11.dll or the staged Vultra proxy, reads the backbuffer back and
// compares it within one UNORM step, then presents once.
SampleProbeResult RunSampleProbe();

json::Value SampleProbeToJson(const SampleProbeResult& result, const std::string& build,
                              const std::string& timestamp);

} // namespace vultra::translate
