#pragma once

#include "proxy_counters.hpp"

#include <windows.h>

#include <dxgi1_2.h>

#include <atomic>
#include <new>

namespace vultra::translate::detail {

// Thin COM wrapper around a real swapchain. The wrapper adopts the caller's
// creation reference; the caller receives the wrapper with a single reference.
// It implements IDXGISwapChain and IDXGISwapChain1 so Present and Present1 are
// counted. QueryInterface forwards newer interfaces (IDXGISwapChain2/3/4) to
// the real object.
class VultraSwapChain final : public IDXGISwapChain1 {
public:
    VultraSwapChain(IDXGISwapChain* real, ProxyInterceptCounters* counters)
        : real_(real), counters_(counters) {
        if (real_ != nullptr) {
            real_->QueryInterface(IID_PPV_ARGS(&real1_));
        }
        if (counters_ != nullptr) {
            counters_->swapchains_created.fetch_add(1, std::memory_order_relaxed);
        }
    }

    virtual ~VultraSwapChain() {
        if (real1_ != nullptr) real1_->Release();
        if (real_ != nullptr) real_->Release();
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv_object) override {
        if (ppv_object == nullptr) return E_POINTER;
        *ppv_object = nullptr;
        if (IsEqualIID(riid, __uuidof(IDXGISwapChain1))) {
            if (real1_ == nullptr) return E_NOINTERFACE;
            *ppv_object = static_cast<IDXGISwapChain1*>(this);
            AddRef();
            return S_OK;
        }
        if (IsEqualIID(riid, __uuidof(IUnknown)) ||
            IsEqualIID(riid, __uuidof(IDXGIObject)) ||
            IsEqualIID(riid, __uuidof(IDXGIDeviceSubObject)) ||
            IsEqualIID(riid, __uuidof(IDXGISwapChain))) {
            *ppv_object = static_cast<IDXGISwapChain*>(this);
            AddRef();
            return S_OK;
        }
        return real_->QueryInterface(riid, ppv_object);
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return refs_.fetch_add(1, std::memory_order_relaxed) + 1;
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG refs = refs_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (refs == 0) delete this;
        return refs;
    }

    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID name, UINT data_size,
                                             const void* data) override {
        return real_->SetPrivateData(name, data_size, data);
    }

    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID name,
                                                      const IUnknown* unknown) override {
        return real_->SetPrivateDataInterface(name, unknown);
    }

    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID name, UINT* data_size,
                                             void* data) override {
        return real_->GetPrivateData(name, data_size, data);
    }

    HRESULT STDMETHODCALLTYPE GetParent(REFIID riid, void** parent) override {
        return real_->GetParent(riid, parent);
    }

    HRESULT STDMETHODCALLTYPE GetDevice(REFIID riid, void** device) override {
        return real_->GetDevice(riid, device);
    }

    HRESULT STDMETHODCALLTYPE Present(UINT sync_interval, UINT flags) override {
        counters_->present_calls.fetch_add(1, std::memory_order_relaxed);
        counters_->last_sync_interval.store(sync_interval, std::memory_order_relaxed);
        counters_->last_flags.store(flags, std::memory_order_relaxed);
        const HRESULT hr = real_->Present(sync_interval, flags);
        counters_->last_present_hresult.store(hr, std::memory_order_relaxed);
        if (hr == S_OK) counters_->present_s_ok.fetch_add(1, std::memory_order_relaxed);
        if (hr == DXGI_STATUS_OCCLUDED) {
            counters_->present_occluded.fetch_add(1, std::memory_order_relaxed);
        }
        if (SUCCEEDED(hr)) {
            counters_->present_ok.fetch_add(1, std::memory_order_relaxed);
        } else {
            counters_->present_failed.fetch_add(1, std::memory_order_relaxed);
        }
        return hr;
    }

    HRESULT STDMETHODCALLTYPE GetBuffer(UINT buffer, REFIID riid, void** surface) override {
        return real_->GetBuffer(buffer, riid, surface);
    }

    HRESULT STDMETHODCALLTYPE SetFullscreenState(BOOL fullscreen,
                                                 IDXGIOutput* target) override {
        return real_->SetFullscreenState(fullscreen, target);
    }

    HRESULT STDMETHODCALLTYPE GetFullscreenState(BOOL* fullscreen,
                                                 IDXGIOutput** target) override {
        return real_->GetFullscreenState(fullscreen, target);
    }

    HRESULT STDMETHODCALLTYPE GetDesc(DXGI_SWAP_CHAIN_DESC* desc) override {
        return real_->GetDesc(desc);
    }

    HRESULT STDMETHODCALLTYPE ResizeBuffers(UINT buffer_count, UINT width, UINT height,
                                            DXGI_FORMAT new_format,
                                            UINT swap_chain_flags) override {
        counters_->resize_calls.fetch_add(1, std::memory_order_relaxed);
        const HRESULT hr =
            real_->ResizeBuffers(buffer_count, width, height, new_format, swap_chain_flags);
        counters_->last_resize_hresult.store(hr, std::memory_order_relaxed);
        return hr;
    }

    HRESULT STDMETHODCALLTYPE ResizeTarget(const DXGI_MODE_DESC* new_target) override {
        return real_->ResizeTarget(new_target);
    }

    HRESULT STDMETHODCALLTYPE GetContainingOutput(IDXGIOutput** output) override {
        return real_->GetContainingOutput(output);
    }

    HRESULT STDMETHODCALLTYPE GetFrameStatistics(DXGI_FRAME_STATISTICS* stats) override {
        return real_->GetFrameStatistics(stats);
    }

    HRESULT STDMETHODCALLTYPE GetLastPresentCount(UINT* last_present_count) override {
        return real_->GetLastPresentCount(last_present_count);
    }

    HRESULT STDMETHODCALLTYPE GetDesc1(DXGI_SWAP_CHAIN_DESC1* desc) override {
        if (real1_ == nullptr) return E_NOINTERFACE;
        return real1_->GetDesc1(desc);
    }

    HRESULT STDMETHODCALLTYPE GetFullscreenDesc(DXGI_SWAP_CHAIN_FULLSCREEN_DESC* desc) override {
        if (real1_ == nullptr) return E_NOINTERFACE;
        return real1_->GetFullscreenDesc(desc);
    }

    HRESULT STDMETHODCALLTYPE GetHwnd(HWND* hwnd) override {
        if (real1_ == nullptr) return E_NOINTERFACE;
        return real1_->GetHwnd(hwnd);
    }

    HRESULT STDMETHODCALLTYPE GetCoreWindow(REFIID riid, void** window) override {
        if (real1_ == nullptr) return E_NOINTERFACE;
        return real1_->GetCoreWindow(riid, window);
    }

    HRESULT STDMETHODCALLTYPE Present1(UINT sync_interval, UINT present_flags,
                                       const DXGI_PRESENT_PARAMETERS* parameters) override {
        if (real1_ == nullptr) return E_NOINTERFACE;
        counters_->present1_calls.fetch_add(1, std::memory_order_relaxed);
        counters_->last_sync_interval.store(sync_interval, std::memory_order_relaxed);
        counters_->last_present1_flags.store(present_flags, std::memory_order_relaxed);
        counters_->last_present1_dirty_rects.store(
            parameters != nullptr ? parameters->DirtyRectsCount : 0, std::memory_order_relaxed);
        counters_->last_present1_scroll_rect.store(
            parameters != nullptr && parameters->pScrollRect != nullptr ? 1u : 0u,
            std::memory_order_relaxed);
        const HRESULT hr = real1_->Present1(sync_interval, present_flags, parameters);
        counters_->last_present1_hresult.store(hr, std::memory_order_relaxed);
        if (hr == S_OK) counters_->present1_s_ok.fetch_add(1, std::memory_order_relaxed);
        if (hr == DXGI_STATUS_OCCLUDED) {
            counters_->present1_occluded.fetch_add(1, std::memory_order_relaxed);
        }
        if (SUCCEEDED(hr)) {
            counters_->present1_ok.fetch_add(1, std::memory_order_relaxed);
        } else {
            counters_->present1_failed.fetch_add(1, std::memory_order_relaxed);
        }
        return hr;
    }

    BOOL STDMETHODCALLTYPE IsTemporaryMonoSupported() override {
        if (real1_ == nullptr) return FALSE;
        return real1_->IsTemporaryMonoSupported();
    }

    HRESULT STDMETHODCALLTYPE GetRestrictToOutput(IDXGIOutput** output) override {
        if (real1_ == nullptr) return E_NOINTERFACE;
        return real1_->GetRestrictToOutput(output);
    }

    HRESULT STDMETHODCALLTYPE SetBackgroundColor(const DXGI_RGBA* color) override {
        if (real1_ == nullptr) return E_NOINTERFACE;
        return real1_->SetBackgroundColor(color);
    }

    HRESULT STDMETHODCALLTYPE GetBackgroundColor(DXGI_RGBA* color) override {
        if (real1_ == nullptr) return E_NOINTERFACE;
        return real1_->GetBackgroundColor(color);
    }

    HRESULT STDMETHODCALLTYPE SetRotation(DXGI_MODE_ROTATION rotation) override {
        if (real1_ == nullptr) return E_NOINTERFACE;
        return real1_->SetRotation(rotation);
    }

    HRESULT STDMETHODCALLTYPE GetRotation(DXGI_MODE_ROTATION* rotation) override {
        if (real1_ == nullptr) return E_NOINTERFACE;
        return real1_->GetRotation(rotation);
    }

private:
    IDXGISwapChain* real_ = nullptr;
    IDXGISwapChain1* real1_ = nullptr;
    ProxyInterceptCounters* counters_ = nullptr;
    std::atomic<ULONG> refs_{1};
};

inline HRESULT WrapSwapChain(IDXGISwapChain** swap_chain, ProxyInterceptCounters* counters) {
    if (swap_chain == nullptr || *swap_chain == nullptr) return S_OK;
    auto* wrapper = new (std::nothrow) VultraSwapChain(*swap_chain, counters);
    if (wrapper == nullptr) return E_OUTOFMEMORY;
    // The wrapper adopts the creation reference held by *swap_chain.
    *swap_chain = wrapper;
    return S_OK;
}

} // namespace vultra::translate::detail
