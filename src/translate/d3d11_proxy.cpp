// Vultra D3D11 pass-through proxy.
//
// This DLL exports the D3D11 device-creation entry points and forwards each
// call to the real System32\d3d11.dll, which is loaded by absolute path. The
// swapchain returned by D3D11CreateDeviceAndSwapChain is wrapped so Present,
// Present1 and ResizeBuffers can be counted; every call is still forwarded
// unchanged. It contains no graphics implementation and performs no hooking. It
// is intended to be loaded explicitly from a temporary directory under the name
// d3d11.dll by the Vultra pass-through probes; it is never installed over the
// system DLL.

#include "device_wrapper.hpp"
#include "swapchain_wrapper.hpp"

#include <windows.h>

#include <d3d11.h>

#include <string>

namespace {

using vultra::translate::ProxyInterceptStats;
using vultra::translate::detail::ProxyInterceptCounters;
using vultra::translate::detail::WrapDevice;
using vultra::translate::detail::WrapSwapChain;
using vultra::translate::detail::PreloadReplacementIfRequested;

struct RealD3D11State {
    HMODULE module = nullptr;
    std::wstring path;
};

RealD3D11State g_state;
INIT_ONCE g_init_once = INIT_ONCE_STATIC_INIT;
ProxyInterceptCounters g_counters;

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
    const HRESULT hr = fn(adapter, driver_type, software, flags, feature_levels,
                          feature_level_count, sdk_version, device, feature_level, context);
    if (SUCCEEDED(hr)) {
        const HRESULT wrap = WrapDevice(device);
        if (FAILED(wrap)) {
            if (context != nullptr && *context != nullptr) {
                (*context)->Release();
                *context = nullptr;
            }
            if (device != nullptr && *device != nullptr) {
                (*device)->Release();
                *device = nullptr;
            }
            return wrap;
        }
        PreloadReplacementIfRequested();
        if (context != nullptr && *context != nullptr) {
            vultra::translate::detail::InstallDrawHooks(*context);
        }
    }
    return hr;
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
        const HRESULT device_wrap = WrapDevice(device);
        if (FAILED(device_wrap)) {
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
            return device_wrap;
        }
        const HRESULT wrap = WrapSwapChain(
            swap_chain, &g_counters,
            &vultra::translate::detail::ResetFrameDrawOrdinal);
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
        PreloadReplacementIfRequested();
        if (context != nullptr && *context != nullptr) {
            vultra::translate::detail::InstallDrawHooks(*context);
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
    const HRESULT hr = fn(d3d12_device, flags, feature_levels, feature_level_count, command_queues,
                          command_queue_count, node_mask, device, context, feature_level);
    if (SUCCEEDED(hr)) {
        const HRESULT wrap = WrapDevice(device);
        if (FAILED(wrap)) {
            if (context != nullptr && *context != nullptr) {
                (*context)->Release();
                *context = nullptr;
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
        PreloadReplacementIfRequested();
        if (context != nullptr && *context != nullptr) {
            vultra::translate::detail::InstallDrawHooks(*context);
        }
    }
    return hr;
}

// Diagnostics only: reports the actual loaded System32 DLL path this proxy
// forwards to. It does not expose graphics state.
extern "C" const wchar_t* WINAPI VultraProxyGetRealDllPath() {
    LoadRealD3D11();
    return g_state.path.c_str();
}

// Copy the current interception counters. The struct is fixed-layout and shared
// with the probes; callers must provide a buffer of at least struct_size.
extern "C" void WINAPI VultraProxyGetInterceptStats(ProxyInterceptStats* out, uint32_t out_size) {
    g_counters.Snapshot(out, out_size);
}

extern "C" void WINAPI VultraProxyResetInterceptStats() {
    g_counters.Reset();
}
