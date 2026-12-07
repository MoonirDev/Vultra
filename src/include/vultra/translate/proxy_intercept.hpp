#pragma once

#include <cstdint>

namespace vultra::translate {

// Fixed-layout statistics shared between the staged D3D11 proxy and the probes.
// The proxy wraps the IDXGISwapChain returned by D3D11CreateDeviceAndSwapChain
// and counts the calls that reach it. Only the D3D11 creation entry point is
// wrapped; a swapchain obtained through dxgi.dll directly is not intercepted.
// The wrapper implements IDXGISwapChain and IDXGISwapChain1. QueryInterface
// forwards newer interfaces (IDXGISwapChain2/3/4) to the real object, so every
// method called through those interfaces bypasses the counters and has a
// different COM identity.
// Counters are independent relaxed atomics; a snapshot is not a coherent
// multi-field epoch. The automated probes are single-threaded.
struct ProxyInterceptStats {
    uint32_t version = 0;
    uint32_t struct_size = 0;
    uint64_t swapchains_created = 0; // successfully wrapped swapchains
    uint64_t present_calls = 0;      // IDXGISwapChain::Present only
    uint64_t present_ok = 0;         // SUCCEEDED, includes DXGI_STATUS_OCCLUDED
    uint64_t present_failed = 0;
    uint64_t present_s_ok = 0; // exactly S_OK
    uint64_t present_occluded = 0;
    uint64_t present1_calls = 0; // IDXGISwapChain1::Present1 only
    uint64_t present1_ok = 0;    // SUCCEEDED, includes DXGI_STATUS_OCCLUDED
    uint64_t present1_failed = 0;
    uint64_t present1_s_ok = 0; // exactly S_OK
    uint64_t present1_occluded = 0;
    uint64_t resize_calls = 0;
    int32_t last_present_hresult = 0;
    int32_t last_present1_hresult = 0;
    int32_t last_resize_hresult = 0;
    uint32_t last_sync_interval = 0; // most recent Present or Present1
    uint32_t last_flags = 0;
    uint32_t last_present1_flags = 0;
    uint32_t last_present1_dirty_rects = 0;
    uint32_t last_present1_scroll_rect = 0;
};

inline constexpr uint32_t kProxyInterceptStatsVersion = 2;

} // namespace vultra::translate
