#pragma once

#include "vultra/core/json.hpp"
#include "vultra/translate/proxy_intercept.hpp"

#include <cstdint>
#include <string>

namespace vultra::translate {

struct SwapchainPathResult {
    bool attempted = false;
    bool loaded = false;
    std::string source_path;
    std::string module_path;
    std::string real_dll_path;
    bool entry_resolved = false;
    int32_t create_hresult = 0;
    int32_t vs_hresult = 0;
    int32_t ps_hresult = 0;
    int32_t resize_hresult = 0;
    int32_t present_hresult = 0;
    bool device_created = false;
    bool swapchain_created = false;
    bool vs_compiled = false;
    bool ps_compiled = false;
    bool pipeline_created = false;
    bool draw_issued = false;
    bool readback_ok = false;
    bool pixels_match = false;
    bool resized_pixels_match = false;
    bool present_attempted = false;
    bool present_ok = false;
    bool resize_attempted = false;
    bool window_resize_ok = false;
    bool resize_ok = false;
    std::string driver_type_requested;
    int32_t feature_level = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t resize_width = 0;
    uint32_t resize_height = 0;
    uint32_t resized_width = 0;
    uint32_t resized_height = 0;
    uint32_t frames_presented = 0;
    uint32_t last_present_count = 0;
    uint32_t max_delta = 0;
    uint32_t resized_max_delta = 0;
    std::string format;
    uint64_t checksum = 0;
    uint64_t resized_checksum = 0;
    std::string vs_error;
    std::string ps_error;
    std::string error;
};

struct SwapchainProbeResult {
    bool success = false;
    std::string outcome;
    std::string error;
    std::string present_mode;
    SwapchainPathResult direct;
    SwapchainPathResult proxy;
    ProxyInterceptStats intercept;
    bool stats_available = false;
    bool stats_reset_ok = false;
    bool stats_ok = false;
    bool entry_points_differ = false;
    bool proxy_forwarded_to_system32 = false;
    bool checksum_match = false;
    bool resized_checksum_match = false;
    bool match = false;
    bool cleanup_ok = false;
    std::string cleanup_error;
};

// Opt-in automated swapchain probe. Creates a window, device and swapchain
// through System32\d3d11.dll and through the staged Vultra proxy, draws and
// presents several frames, resizes the swapchain once, reads back the first and
// resized frames within one UNORM step, and verifies the proxy's interception
// counters. No game process is involved.
SwapchainProbeResult RunSwapchainProbe();

// Same sequence using IDXGISwapChain1::Present1 instead of Present.
SwapchainProbeResult RunPresent1Probe();

struct DxgiFactoryPathResult {
    bool attempted = false;
    bool loaded = false;
    std::string source_path;
    std::string module_path;
    std::string real_dll_path;
    bool entry_resolved = false;
    int32_t create_device_hresult = 0;
    int32_t create_factory_hresult = 0;
    int32_t create_swapchain_hresult = 0;
    int32_t present_hresult = 0;
    int32_t resize_hresult = 0;
    bool device_created = false;
    bool factory_created = false;
    bool legacy_factory_created = false;
    bool legacy_enum_adapters1 = false;
    bool legacy_is_current = false;
    int32_t legacy_qi_hresult = 0;
    int32_t legacy_enum_hresult = 0;
    bool swapchain_created = false;
    bool pipeline_created = false;
    bool draw_issued = false;
    bool readback_ok = false;
    bool pixels_match = false;
    bool resized_pixels_match = false;
    bool present_attempted = false;
    bool present_ok = false;
    bool resize_attempted = false;
    bool window_resize_ok = false;
    bool resize_ok = false;
    std::string driver_type_requested;
    int32_t feature_level = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t resize_width = 0;
    uint32_t resize_height = 0;
    uint32_t resized_width = 0;
    uint32_t resized_height = 0;
    uint32_t frames_presented = 0;
    uint32_t last_present_count = 0;
    uint32_t max_delta = 0;
    uint32_t resized_max_delta = 0;
    std::string format;
    uint64_t checksum = 0;
    uint64_t resized_checksum = 0;
    std::string error;
};

struct DxgiFactoryProbeResult {
    bool success = false;
    std::string outcome;
    std::string error;
    DxgiFactoryPathResult direct;
    DxgiFactoryPathResult proxy;
    ProxyInterceptStats intercept;
    bool stats_available = false;
    bool stats_reset_ok = false;
    bool stats_ok = false;
    bool entry_points_differ = false;
    bool proxy_forwarded_to_system32 = false;
    bool checksum_match = false;
    bool resized_checksum_match = false;
    bool match = false;
    bool cleanup_ok = false;
    std::string cleanup_error;
};

// Opt-in automated DXGI factory probe. Creates a D3D11 device without a
// swapchain, obtains an IDXGIFactory2 through System32\dxgi.dll or the staged
// Vultra DXGI proxy, creates the swapchain with CreateSwapChainForHwnd, and
// runs the same five-frame/one-resize readback sequence. The proxy must report
// one wrapped swapchain, five Present1 calls and one resize. No game process is
// involved.
DxgiFactoryProbeResult RunDxgiFactoryProbe();

json::Value SwapchainProbeToJson(const SwapchainProbeResult& result, const std::string& build,
                                 const std::string& timestamp);

json::Value DxgiFactoryProbeToJson(const DxgiFactoryProbeResult& result, const std::string& build,
                                   const std::string& timestamp);

} // namespace vultra::translate
