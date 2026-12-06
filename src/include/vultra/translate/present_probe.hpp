#pragma once

#include "vultra/core/json.hpp"

#include <cstdint>
#include <string>

namespace vultra::translate {

struct SwapchainProbe {
    bool loaded = false;
    std::string source_path;
    std::string module_path;
    std::string real_dll_path;
    bool setup_failed = false;
    bool entry_resolved = false;
    int32_t create_hresult = 0;
    int32_t present_hresult = 0;
    int32_t readback_hresult = 0;
    bool success = false;
    bool device_created = false;
    bool swapchain_created = false;
    bool clear_ok = false;
    bool readback_ok = false;
    bool present_ok = false;
    std::string driver_type_requested;
    int32_t feature_level = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t buffer_count = 0;
    std::string format;
    std::string swap_effect;
    std::string clear_color;
    std::string window_class;
    bool fixed_size = false;
    uint64_t checksum = 0;
    std::string error;
};

struct PresentProbeResult {
    bool success = false;
    std::string outcome;
    std::string error;
    SwapchainProbe direct;
    SwapchainProbe proxy;
    bool entry_points_differ = false;
    bool proxy_forwarded_to_system32 = false;
    bool checksum_match = false;
    bool match = false;
    bool cleanup_ok = false;
    std::string cleanup_error;
};

// Opt-in windowed pass-through probe. It creates a fixed-size probe window, a
// D3D11 swapchain and a cleared backbuffer through either System32\d3d11.dll or
// the staged Vultra proxy, reads the cleared pixels back and presents once. No
// game process is involved and no system DLL is replaced.
PresentProbeResult RunPresentProbe();

json::Value PresentProbeToJson(const PresentProbeResult& result, const std::string& build,
                               const std::string& timestamp);

} // namespace vultra::translate
