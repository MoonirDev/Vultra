#pragma once

#include "vultra/translate/proxy_intercept.hpp"

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include <string>

namespace vultra::translate::detail {

// The D3D11 and DXGI proxies are separate DLLs. A named auto-reset event lets
// either swapchain wrapper signal a frame boundary that the D3D11 draw hooks
// consume before matching the per-frame replacement ordinal.
inline std::wstring FrameResetEventName() {
    wchar_t name[64] = {};
    std::swprintf(name, sizeof(name) / sizeof(name[0]),
                  L"Local\\VultraFrameReset-%lu",
                  static_cast<unsigned long>(GetCurrentProcessId()));
    return name;
}

inline HANDLE FrameResetEvent() {
    static HANDLE event = CreateEventW(nullptr, FALSE, FALSE,
                                       FrameResetEventName().c_str());
    return event;
}

inline DWORD FrameResetEventError() {
    static DWORD error = FrameResetEvent() == nullptr ? GetLastError() : 0;
    return error;
}

inline void SignalFrameReset() {
    HANDLE event = FrameResetEvent();
    if (event != nullptr) SetEvent(event);
}

inline bool ConsumeFrameReset() {
    HANDLE event = FrameResetEvent();
    return event != nullptr &&
           WaitForSingleObject(event, 0) == WAIT_OBJECT_0;
}

// Per-DLL interception counters. The D3D11 and DXGI proxies each own one
// instance so their statistics stay independent.
struct ProxyInterceptCounters {
    std::atomic<uint64_t> swapchains_created{0};
    std::atomic<uint64_t> present_calls{0};
    std::atomic<uint64_t> present_ok{0};
    std::atomic<uint64_t> present_failed{0};
    std::atomic<uint64_t> present_s_ok{0};
    std::atomic<uint64_t> present_occluded{0};
    std::atomic<uint64_t> present1_calls{0};
    std::atomic<uint64_t> present1_ok{0};
    std::atomic<uint64_t> present1_failed{0};
    std::atomic<uint64_t> present1_s_ok{0};
    std::atomic<uint64_t> present1_occluded{0};
    std::atomic<uint64_t> resize_calls{0};
    std::atomic<int32_t> last_present_hresult{0};
    std::atomic<int32_t> last_present1_hresult{0};
    std::atomic<int32_t> last_resize_hresult{0};
    std::atomic<uint32_t> last_sync_interval{0};
    std::atomic<uint32_t> last_flags{0};
    std::atomic<uint32_t> last_present1_flags{0};
    std::atomic<uint32_t> last_present1_dirty_rects{0};
    std::atomic<uint32_t> last_present1_scroll_rect{0};
    std::atomic<uint64_t> captured_frames{0};
    std::atomic<uint64_t> capture_failures{0};
    std::atomic<uint32_t> raw_capture_written{0};

    void Reset() {
        swapchains_created.store(0, std::memory_order_relaxed);
        present_calls.store(0, std::memory_order_relaxed);
        present_ok.store(0, std::memory_order_relaxed);
        present_failed.store(0, std::memory_order_relaxed);
        present_s_ok.store(0, std::memory_order_relaxed);
        present_occluded.store(0, std::memory_order_relaxed);
        present1_calls.store(0, std::memory_order_relaxed);
        present1_ok.store(0, std::memory_order_relaxed);
        present1_failed.store(0, std::memory_order_relaxed);
        present1_s_ok.store(0, std::memory_order_relaxed);
        present1_occluded.store(0, std::memory_order_relaxed);
        resize_calls.store(0, std::memory_order_relaxed);
        last_present_hresult.store(0, std::memory_order_relaxed);
        last_present1_hresult.store(0, std::memory_order_relaxed);
        last_resize_hresult.store(0, std::memory_order_relaxed);
        last_sync_interval.store(0, std::memory_order_relaxed);
        last_flags.store(0, std::memory_order_relaxed);
        last_present1_flags.store(0, std::memory_order_relaxed);
        last_present1_dirty_rects.store(0, std::memory_order_relaxed);
        last_present1_scroll_rect.store(0, std::memory_order_relaxed);
        captured_frames.store(0, std::memory_order_relaxed);
        capture_failures.store(0, std::memory_order_relaxed);
        raw_capture_written.store(0, std::memory_order_relaxed);
    }

    bool Snapshot(ProxyInterceptStats* out, uint32_t out_size) const {
        if (out == nullptr || out_size < sizeof(ProxyInterceptStats)) return false;
        *out = ProxyInterceptStats{};
        out->version = kProxyInterceptStatsVersion;
        out->struct_size = static_cast<uint32_t>(sizeof(ProxyInterceptStats));
        out->swapchains_created = swapchains_created.load(std::memory_order_relaxed);
        out->present_calls = present_calls.load(std::memory_order_relaxed);
        out->present_ok = present_ok.load(std::memory_order_relaxed);
        out->present_failed = present_failed.load(std::memory_order_relaxed);
        out->present_s_ok = present_s_ok.load(std::memory_order_relaxed);
        out->present_occluded = present_occluded.load(std::memory_order_relaxed);
        out->present1_calls = present1_calls.load(std::memory_order_relaxed);
        out->present1_ok = present1_ok.load(std::memory_order_relaxed);
        out->present1_failed = present1_failed.load(std::memory_order_relaxed);
        out->present1_s_ok = present1_s_ok.load(std::memory_order_relaxed);
        out->present1_occluded = present1_occluded.load(std::memory_order_relaxed);
        out->resize_calls = resize_calls.load(std::memory_order_relaxed);
        out->last_present_hresult = last_present_hresult.load(std::memory_order_relaxed);
        out->last_present1_hresult = last_present1_hresult.load(std::memory_order_relaxed);
        out->last_resize_hresult = last_resize_hresult.load(std::memory_order_relaxed);
        out->last_sync_interval = last_sync_interval.load(std::memory_order_relaxed);
        out->last_flags = last_flags.load(std::memory_order_relaxed);
        out->last_present1_flags = last_present1_flags.load(std::memory_order_relaxed);
        out->last_present1_dirty_rects =
            last_present1_dirty_rects.load(std::memory_order_relaxed);
        out->last_present1_scroll_rect =
            last_present1_scroll_rect.load(std::memory_order_relaxed);
        return true;
    }
};

} // namespace vultra::translate::detail
