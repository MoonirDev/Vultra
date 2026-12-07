// Vultra D3D11 pass-through proxy.
//
// This DLL exports the D3D11 device-creation entry points and forwards each
// call to the real System32\d3d11.dll, which is loaded by absolute path. The
// swapchain returned by D3D11CreateDeviceAndSwapChain is wrapped so Present and
// ResizeBuffers can be counted; every call is still forwarded unchanged. It
// contains no graphics implementation and performs no hooking. It is intended
// to be loaded explicitly from a temporary directory under the name d3d11.dll
// by the Vultra pass-through probes; it is never installed over the system DLL.

#include "vultra/translate/proxy_intercept.hpp"

#include <windows.h>

#include <d3d11.h>
#include <dxgi1_2.h>

#include <atomic>
#include <new>
#include <string>

namespace {

using vultra::translate::ProxyInterceptStats;

struct RealD3D11State {
    HMODULE module = nullptr;
    std::wstring path;
};

RealD3D11State g_state;
INIT_ONCE g_init_once = INIT_ONCE_STATIC_INIT;

std::atomic<uint64_t> g_swapchains_created{0};
std::atomic<uint64_t> g_present_calls{0};
std::atomic<uint64_t> g_present_ok{0};
std::atomic<uint64_t> g_present_failed{0};
std::atomic<uint64_t> g_present_s_ok{0};
std::atomic<uint64_t> g_present_occluded{0};
std::atomic<uint64_t> g_present1_calls{0};
std::atomic<uint64_t> g_present1_ok{0};
std::atomic<uint64_t> g_present1_failed{0};
std::atomic<uint64_t> g_present1_s_ok{0};
std::atomic<uint64_t> g_present1_occluded{0};
std::atomic<uint64_t> g_resize_calls{0};
std::atomic<int32_t> g_last_present_hresult{S_OK};
std::atomic<int32_t> g_last_present1_hresult{S_OK};
std::atomic<int32_t> g_last_resize_hresult{S_OK};
std::atomic<uint32_t> g_last_sync_interval{0};
std::atomic<uint32_t> g_last_flags{0};
std::atomic<uint32_t> g_last_present1_flags{0};
std::atomic<uint32_t> g_last_present1_dirty_rects{0};
std::atomic<uint32_t> g_last_present1_scroll_rect{0};

// Thin COM wrapper around the real swapchain. The wrapper takes ownership of
// the creation reference; the caller receives the wrapper with a single
// reference. It implements IDXGISwapChain and IDXGISwapChain1 so Present1 is
// counted. QueryInterface forwards newer interfaces (IDXGISwapChain2/3/4) to
// the real object.
class VultraSwapChain final : public IDXGISwapChain1 {
public:
    explicit VultraSwapChain(IDXGISwapChain* real) : real_(real) {
        if (real_ != nullptr) {
            real_->QueryInterface(IID_PPV_ARGS(&real1_));
        }
        g_swapchains_created.fetch_add(1, std::memory_order_relaxed);
    }

    virtual ~VultraSwapChain() {
        if (real1_ != nullptr) real1_->Release();
        if (real_ != nullptr) real_->Release();
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv_object) override {
        if (ppv_object == nullptr) return E_POINTER;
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
        g_present_calls.fetch_add(1, std::memory_order_relaxed);
        g_last_sync_interval.store(sync_interval, std::memory_order_relaxed);
        g_last_flags.store(flags, std::memory_order_relaxed);
        const HRESULT hr = real_->Present(sync_interval, flags);
        g_last_present_hresult.store(hr, std::memory_order_relaxed);
        if (hr == S_OK) g_present_s_ok.fetch_add(1, std::memory_order_relaxed);
        if (hr == DXGI_STATUS_OCCLUDED) {
            g_present_occluded.fetch_add(1, std::memory_order_relaxed);
        }
        if (SUCCEEDED(hr)) {
            g_present_ok.fetch_add(1, std::memory_order_relaxed);
        } else {
            g_present_failed.fetch_add(1, std::memory_order_relaxed);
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
        g_resize_calls.fetch_add(1, std::memory_order_relaxed);
        const HRESULT hr =
            real_->ResizeBuffers(buffer_count, width, height, new_format, swap_chain_flags);
        g_last_resize_hresult.store(hr, std::memory_order_relaxed);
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
        g_present1_calls.fetch_add(1, std::memory_order_relaxed);
        g_last_sync_interval.store(sync_interval, std::memory_order_relaxed);
        g_last_present1_flags.store(present_flags, std::memory_order_relaxed);
        g_last_present1_dirty_rects.store(
            parameters != nullptr ? parameters->DirtyRectsCount : 0, std::memory_order_relaxed);
        g_last_present1_scroll_rect.store(
            parameters != nullptr && parameters->pScrollRect != nullptr ? 1u : 0u,
            std::memory_order_relaxed);
        const HRESULT hr = real1_->Present1(sync_interval, present_flags, parameters);
        g_last_present1_hresult.store(hr, std::memory_order_relaxed);
        if (hr == S_OK) g_present1_s_ok.fetch_add(1, std::memory_order_relaxed);
        if (hr == DXGI_STATUS_OCCLUDED) {
            g_present1_occluded.fetch_add(1, std::memory_order_relaxed);
        }
        if (SUCCEEDED(hr)) {
            g_present1_ok.fetch_add(1, std::memory_order_relaxed);
        } else {
            g_present1_failed.fetch_add(1, std::memory_order_relaxed);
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
    std::atomic<ULONG> refs_{1};
};

HRESULT WrapSwapChain(IDXGISwapChain** swap_chain) {
    if (swap_chain == nullptr || *swap_chain == nullptr) return S_OK;
    auto* wrapper = new (std::nothrow) VultraSwapChain(*swap_chain);
    if (wrapper == nullptr) return E_OUTOFMEMORY;
    // The wrapper adopts the creation reference held by *swap_chain.
    *swap_chain = wrapper;
    return S_OK;
}

BOOL CALLBACK InitRealD3D11(PINIT_ONCE, PVOID, PVOID*) {
    wchar_t directory[MAX_PATH] = {};
    const UINT length = GetSystemDirectoryW(directory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return TRUE;

    std::wstring requested(directory, length);
    requested += L"\\d3d11.dll";
    HMODULE loaded = LoadLibraryW(requested.c_str());
    if (loaded == nullptr) return TRUE;

    // Guard against the loader returning this proxy under its substituted name.
    // Forwarding to ourselves would recurse instead of reaching System32.
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&InitRealD3D11), &self);
    if (loaded == self) {
        // Drop the reference LoadLibrary added. The proxy cannot unload here
        // because the caller already holds it, but leaving the extra reference
        // would pin the module and can make staging cleanup fail.
        FreeLibrary(loaded);
        return TRUE;
    }
    wchar_t loaded_path[MAX_PATH] = {};
    const DWORD loaded_length = GetModuleFileNameW(loaded, loaded_path, MAX_PATH);
    if (loaded_length == 0 || loaded_length >= MAX_PATH ||
        _wcsicmp(loaded_path, requested.c_str()) != 0) {
        FreeLibrary(loaded);
        return TRUE;
    }

    g_state.module = loaded;
    g_state.path.assign(loaded_path, loaded_length);
    return TRUE;
}

HMODULE LoadRealD3D11() {
    // InitOnceExecuteOnce serializes concurrent first calls and publishes the
    // module/path state to every caller.
    InitOnceExecuteOnce(&g_init_once, InitRealD3D11, nullptr, nullptr);
    return g_state.module;
}

template <typename T>
T RealProc(const char* name) {
    HMODULE module = LoadRealD3D11();
    if (module == nullptr) return nullptr;
    return reinterpret_cast<T>(GetProcAddress(module, name));
}

HRESULT ProcNotFound() {
    return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
}

} // namespace

extern "C" HRESULT WINAPI D3D11CreateDevice(
    IDXGIAdapter* adapter, D3D_DRIVER_TYPE driver_type, HMODULE software, UINT flags,
    const D3D_FEATURE_LEVEL* feature_levels, UINT feature_level_count, UINT sdk_version,
    ID3D11Device** device, D3D_FEATURE_LEVEL* feature_level, ID3D11DeviceContext** context) {
    using Fn = HRESULT(WINAPI*)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT,
                                const D3D_FEATURE_LEVEL*, UINT, UINT, ID3D11Device**,
                                D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
    const Fn fn = RealProc<Fn>("D3D11CreateDevice");
    if (fn == nullptr) return ProcNotFound();
    return fn(adapter, driver_type, software, flags, feature_levels, feature_level_count, sdk_version,
              device, feature_level, context);
}

extern "C" HRESULT WINAPI D3D11CreateDeviceAndSwapChain(
    IDXGIAdapter* adapter, D3D_DRIVER_TYPE driver_type, HMODULE software, UINT flags,
    const D3D_FEATURE_LEVEL* feature_levels, UINT feature_level_count, UINT sdk_version,
    const DXGI_SWAP_CHAIN_DESC* swap_chain_desc, IDXGISwapChain** swap_chain, ID3D11Device** device,
    D3D_FEATURE_LEVEL* feature_level, ID3D11DeviceContext** context) {
    using Fn = HRESULT(WINAPI*)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT,
                                const D3D_FEATURE_LEVEL*, UINT, UINT, const DXGI_SWAP_CHAIN_DESC*,
                                IDXGISwapChain**, ID3D11Device**, D3D_FEATURE_LEVEL*,
                                ID3D11DeviceContext**);
    const Fn fn = RealProc<Fn>("D3D11CreateDeviceAndSwapChain");
    if (fn == nullptr) return ProcNotFound();
    const HRESULT hr =
        fn(adapter, driver_type, software, flags, feature_levels, feature_level_count, sdk_version,
           swap_chain_desc, swap_chain, device, feature_level, context);
    if (SUCCEEDED(hr)) {
        const HRESULT wrap = WrapSwapChain(swap_chain);
        if (FAILED(wrap)) {
            // Creation succeeded but wrapping failed. Follow the D3D11 failure
            // contract: release every output and null the caller's pointers so
            // a normal caller cannot leak the device, context or swapchain.
            if (context != nullptr && *context != nullptr) {
                (*context)->Release();
                *context = nullptr;
            }
            if (swap_chain != nullptr && *swap_chain != nullptr) {
                (*swap_chain)->Release();
                *swap_chain = nullptr;
            }
            if (device != nullptr && *device != nullptr) {
                (*device)->Release();
                *device = nullptr;
            }
            if (feature_level != nullptr) {
                *feature_level = static_cast<D3D_FEATURE_LEVEL>(0);
            }
            return wrap;
        }
    }
    return hr;
}

extern "C" HRESULT WINAPI D3D11On12CreateDevice(
    IUnknown* d3d12_device, UINT flags, const D3D_FEATURE_LEVEL* feature_levels,
    UINT feature_level_count, IUnknown* const* command_queues, UINT command_queue_count,
    UINT node_mask, ID3D11Device** device, ID3D11DeviceContext** context,
    D3D_FEATURE_LEVEL* feature_level) {
    using Fn = HRESULT(WINAPI*)(IUnknown*, UINT, const D3D_FEATURE_LEVEL*, UINT, IUnknown* const*,
                                UINT, UINT, ID3D11Device**, ID3D11DeviceContext**,
                                D3D_FEATURE_LEVEL*);
    const Fn fn = RealProc<Fn>("D3D11On12CreateDevice");
    if (fn == nullptr) return ProcNotFound();
    return fn(d3d12_device, flags, feature_levels, feature_level_count, command_queues,
              command_queue_count, node_mask, device, context, feature_level);
}

// Diagnostics only: reports the actual loaded System32 DLL path this proxy
// forwards to. It does not expose graphics state.
extern "C" const wchar_t* WINAPI VultraProxyGetRealDllPath() {
    LoadRealD3D11();
    return g_state.path.c_str();
}

// Copy the current interception counters. The struct is fixed-layout and shared
// with the probes; callers must check version and struct_size.
extern "C" void WINAPI VultraProxyGetInterceptStats(ProxyInterceptStats* out, uint32_t out_size) {
    // Caller-provided size negotiation: never write beyond the caller's buffer.
    if (out == nullptr || out_size < sizeof(ProxyInterceptStats)) return;
    *out = ProxyInterceptStats{};
    out->version = vultra::translate::kProxyInterceptStatsVersion;
    out->struct_size = sizeof(ProxyInterceptStats);
    out->swapchains_created = g_swapchains_created.load(std::memory_order_relaxed);
    out->present_calls = g_present_calls.load(std::memory_order_relaxed);
    out->present_ok = g_present_ok.load(std::memory_order_relaxed);
    out->present_failed = g_present_failed.load(std::memory_order_relaxed);
    out->present_s_ok = g_present_s_ok.load(std::memory_order_relaxed);
    out->present_occluded = g_present_occluded.load(std::memory_order_relaxed);
    out->present1_calls = g_present1_calls.load(std::memory_order_relaxed);
    out->present1_ok = g_present1_ok.load(std::memory_order_relaxed);
    out->present1_failed = g_present1_failed.load(std::memory_order_relaxed);
    out->present1_s_ok = g_present1_s_ok.load(std::memory_order_relaxed);
    out->present1_occluded = g_present1_occluded.load(std::memory_order_relaxed);
    out->resize_calls = g_resize_calls.load(std::memory_order_relaxed);
    out->last_present_hresult = g_last_present_hresult.load(std::memory_order_relaxed);
    out->last_present1_hresult = g_last_present1_hresult.load(std::memory_order_relaxed);
    out->last_resize_hresult = g_last_resize_hresult.load(std::memory_order_relaxed);
    out->last_sync_interval = g_last_sync_interval.load(std::memory_order_relaxed);
    out->last_flags = g_last_flags.load(std::memory_order_relaxed);
    out->last_present1_flags = g_last_present1_flags.load(std::memory_order_relaxed);
    out->last_present1_dirty_rects =
        g_last_present1_dirty_rects.load(std::memory_order_relaxed);
    out->last_present1_scroll_rect =
        g_last_present1_scroll_rect.load(std::memory_order_relaxed);
}

extern "C" void WINAPI VultraProxyResetInterceptStats() {
    g_swapchains_created.store(0, std::memory_order_relaxed);
    g_present_calls.store(0, std::memory_order_relaxed);
    g_present_ok.store(0, std::memory_order_relaxed);
    g_present_failed.store(0, std::memory_order_relaxed);
    g_present_s_ok.store(0, std::memory_order_relaxed);
    g_present_occluded.store(0, std::memory_order_relaxed);
    g_present1_calls.store(0, std::memory_order_relaxed);
    g_present1_ok.store(0, std::memory_order_relaxed);
    g_present1_failed.store(0, std::memory_order_relaxed);
    g_present1_s_ok.store(0, std::memory_order_relaxed);
    g_present1_occluded.store(0, std::memory_order_relaxed);
    g_resize_calls.store(0, std::memory_order_relaxed);
    g_last_present_hresult.store(S_OK, std::memory_order_relaxed);
    g_last_present1_hresult.store(S_OK, std::memory_order_relaxed);
    g_last_resize_hresult.store(S_OK, std::memory_order_relaxed);
    g_last_sync_interval.store(0, std::memory_order_relaxed);
    g_last_flags.store(0, std::memory_order_relaxed);
    g_last_present1_flags.store(0, std::memory_order_relaxed);
    g_last_present1_dirty_rects.store(0, std::memory_order_relaxed);
    g_last_present1_scroll_rect.store(0, std::memory_order_relaxed);
}
