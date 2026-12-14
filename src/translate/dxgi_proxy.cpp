// Vultra DXGI pass-through proxy.
//
// This DLL exports the DXGI factory-creation entry points and forwards each
// call to the real System32\dxgi.dll, which is loaded by absolute path. The
// returned IDXGIFactory/1/2 is wrapped so CreateSwapChain* returns a wrapped
// IDXGISwapChain/1 whose Present/Present1/ResizeBuffers calls are counted.
// Every call is still forwarded unchanged. It is intended to be loaded
// explicitly from a temporary directory under the name dxgi.dll by the Vultra
// probes; it is never installed over the system DLL.

#include "swapchain_wrapper.hpp"

#include <windows.h>

#include <dxgi1_2.h>

#include <new>
#include <string>

namespace {

void ProxyLog(const char* line) {
    wchar_t path[MAX_PATH] = {};
    const DWORD length =
        GetEnvironmentVariableW(L"VULTRA_DXGI_LOG", path, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return;
    HANDLE file = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ, nullptr,
                              OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(file, line, static_cast<DWORD>(std::strlen(line)), &written, nullptr);
    const char newline[] = "\n";
    WriteFile(file, newline, 1, &written, nullptr);
    CloseHandle(file);
}

using vultra::translate::ProxyInterceptStats;
using vultra::translate::detail::ProxyInterceptCounters;
using vultra::translate::detail::WrapSwapChain;

struct RealDxgiState {
    HMODULE module = nullptr;
    std::wstring path;
};

RealDxgiState g_state;
INIT_ONCE g_init_once = INIT_ONCE_STATIC_INIT;
ProxyInterceptCounters g_counters;

BOOL CALLBACK InitRealDxgi(PINIT_ONCE, PVOID, PVOID*) {
    wchar_t directory[MAX_PATH] = {};
    const UINT length = GetSystemDirectoryW(directory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return TRUE;

    std::wstring requested(directory, length);
    requested += L"\\dxgi.dll";
    HMODULE loaded = LoadLibraryW(requested.c_str());
    if (loaded == nullptr) return TRUE;

    // Guard against the loader returning this proxy under its substituted name.
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&InitRealDxgi), &self);
    if (loaded == self) {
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

HMODULE LoadRealDxgi() {
    InitOnceExecuteOnce(&g_init_once, InitRealDxgi, nullptr, nullptr);
    return g_state.module;
}

template <typename T>
T RealProc(const char* name) {
    HMODULE module = LoadRealDxgi();
    if (module == nullptr) return nullptr;
    return reinterpret_cast<T>(GetProcAddress(module, name));
}

HRESULT ProcNotFound() {
    return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
}

// Thin COM wrapper around the real DXGI factory. It implements
// IDXGIFactory/1/2 and wraps every created swapchain. QueryInterface forwards
// newer interfaces (IDXGIFactory3+) to the real object.
class VultraFactory final : public IDXGIFactory2 {
public:
    VultraFactory(IDXGIFactory* real, ProxyInterceptCounters* counters)
        : real_(real), counters_(counters) {
        if (real_ != nullptr) {
            real_->QueryInterface(IID_PPV_ARGS(&real1_));
            real_->QueryInterface(IID_PPV_ARGS(&real2_));
        }
    }

    virtual ~VultraFactory() {
        if (real2_ != nullptr) real2_->Release();
        if (real1_ != nullptr) real1_->Release();
        if (real_ != nullptr) real_->Release();
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv_object) override {
        if (ppv_object == nullptr) return E_POINTER;
        *ppv_object = nullptr;
        if (IsEqualIID(riid, __uuidof(IDXGIFactory2))) {
            if (real2_ == nullptr) return E_NOINTERFACE;
            *ppv_object = static_cast<IDXGIFactory2*>(this);
            AddRef();
            return S_OK;
        }
        if (IsEqualIID(riid, __uuidof(IDXGIFactory1))) {
            if (real1_ == nullptr && real2_ == nullptr) return E_NOINTERFACE;
            *ppv_object = static_cast<IDXGIFactory1*>(this);
            AddRef();
            return S_OK;
        }
        if (IsEqualIID(riid, __uuidof(IUnknown)) ||
            IsEqualIID(riid, __uuidof(IDXGIObject)) ||
            IsEqualIID(riid, __uuidof(IDXGIFactory))) {
            *ppv_object = static_cast<IDXGIFactory*>(this);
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

    HRESULT STDMETHODCALLTYPE EnumAdapters(UINT adapter, IDXGIAdapter** output) override {
        return real_->EnumAdapters(adapter, output);
    }

    HRESULT STDMETHODCALLTYPE MakeWindowAssociation(HWND window, UINT flags) override {
        return real_->MakeWindowAssociation(window, flags);
    }

    HRESULT STDMETHODCALLTYPE GetWindowAssociation(HWND* window) override {
        return real_->GetWindowAssociation(window);
    }

    HRESULT STDMETHODCALLTYPE CreateSwapChain(IUnknown* device, DXGI_SWAP_CHAIN_DESC* desc,
                                              IDXGISwapChain** swap_chain) override {
        const HRESULT hr = real_->CreateSwapChain(device, desc, swap_chain);
        if (desc != nullptr) {
            char line[256] = {};
            std::snprintf(line, sizeof(line),
                          "CreateSwapChain %ux%u format=%u buffers=%u hr=0x%08X",
                          static_cast<unsigned>(desc->BufferDesc.Width),
                          static_cast<unsigned>(desc->BufferDesc.Height),
                          static_cast<unsigned>(desc->BufferDesc.Format),
                          desc->BufferCount, static_cast<unsigned>(hr));
            DxgiLog(line);
        }
        if (SUCCEEDED(hr) && swap_chain != nullptr && *swap_chain != nullptr) {
            const HRESULT wrap = WrapSwapChain(swap_chain, counters_);
            if (FAILED(wrap)) {
                (*swap_chain)->Release();
                *swap_chain = nullptr;
                return wrap;
            }
        }
        return hr;
    }

    HRESULT STDMETHODCALLTYPE CreateSoftwareAdapter(HMODULE module,
                                                    IDXGIAdapter** adapter) override {
        return real_->CreateSoftwareAdapter(module, adapter);
    }

    HRESULT STDMETHODCALLTYPE EnumAdapters1(UINT adapter, IDXGIAdapter1** output) override {
        if (real1_ != nullptr) return real1_->EnumAdapters1(adapter, output);
        if (real2_ != nullptr) return real2_->EnumAdapters1(adapter, output);
        return E_NOINTERFACE;
    }

    BOOL STDMETHODCALLTYPE IsCurrent() override {
        if (real1_ != nullptr) return real1_->IsCurrent();
        if (real2_ != nullptr) return real2_->IsCurrent();
        return FALSE;
    }

    BOOL STDMETHODCALLTYPE IsWindowedStereoEnabled() override {
        if (real2_ == nullptr) return FALSE;
        return real2_->IsWindowedStereoEnabled();
    }

void DxgiLog(const std::string& text) {
    wchar_t path[MAX_PATH] = {};
    const DWORD length =
        GetEnvironmentVariableW(L"VULTRA_DXGI_LOG", path, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return;
    HANDLE file = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ, nullptr,
                              OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    const std::string line = text + "\n";
    DWORD written = 0;
    WriteFile(file, line.data(), static_cast<DWORD>(line.size()), &written,
              nullptr);
    CloseHandle(file);
}

    HRESULT STDMETHODCALLTYPE CreateSwapChainForHwnd(
        IUnknown* device, HWND window, const DXGI_SWAP_CHAIN_DESC1* desc,
        const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fullscreen_desc, IDXGIOutput* restrict_to_output,
        IDXGISwapChain1** swap_chain) override {
        if (real2_ == nullptr) return E_NOINTERFACE;
        const HRESULT hr = real2_->CreateSwapChainForHwnd(device, window, desc, fullscreen_desc,
                                                          restrict_to_output, swap_chain);
        if (desc != nullptr) {
            char line[256] = {};
            std::snprintf(line, sizeof(line),
                          "CreateSwapChainForHwnd %ux%u format=%u buffers=%u hr=0x%08X",
                          desc->Width, desc->Height, desc->Format,
                          desc->BufferCount, static_cast<unsigned>(hr));
            DxgiLog(line);
        }
        if (SUCCEEDED(hr) && swap_chain != nullptr && *swap_chain != nullptr) {
            IDXGISwapChain* base = *swap_chain;
            ProxyLog("CreateSwapChain wrapping");
        const HRESULT wrap = WrapSwapChain(&base, counters_);
            if (FAILED(wrap)) {
                (*swap_chain)->Release();
                *swap_chain = nullptr;
                return wrap;
            }
            *swap_chain = static_cast<IDXGISwapChain1*>(base);
        }
        return hr;
    }

    HRESULT STDMETHODCALLTYPE CreateSwapChainForCoreWindow(
        IUnknown* device, IUnknown* window, const DXGI_SWAP_CHAIN_DESC1* desc,
        IDXGIOutput* restrict_to_output, IDXGISwapChain1** swap_chain) override {
        if (real2_ == nullptr) return E_NOINTERFACE;
        const HRESULT hr = real2_->CreateSwapChainForCoreWindow(device, window, desc,
                                                                restrict_to_output, swap_chain);
        if (SUCCEEDED(hr) && swap_chain != nullptr && *swap_chain != nullptr) {
            IDXGISwapChain* base = *swap_chain;
            ProxyLog("CreateSwapChainForHwnd wrapping");
            const HRESULT wrap = WrapSwapChain(&base, counters_);
            if (FAILED(wrap)) {
                (*swap_chain)->Release();
                *swap_chain = nullptr;
                return wrap;
            }
            *swap_chain = static_cast<IDXGISwapChain1*>(base);
        }
        return hr;
    }

    HRESULT STDMETHODCALLTYPE GetSharedResourceAdapterLuid(HANDLE resource,
                                                           LUID* luid) override {
        if (real2_ == nullptr) return E_NOINTERFACE;
        return real2_->GetSharedResourceAdapterLuid(resource, luid);
    }

    HRESULT STDMETHODCALLTYPE RegisterStereoStatusWindow(HWND window, UINT message,
                                                         DWORD* cookie) override {
        if (real2_ == nullptr) return E_NOINTERFACE;
        return real2_->RegisterStereoStatusWindow(window, message, cookie);
    }

    HRESULT STDMETHODCALLTYPE RegisterStereoStatusEvent(HANDLE event, DWORD* cookie) override {
        if (real2_ == nullptr) return E_NOINTERFACE;
        return real2_->RegisterStereoStatusEvent(event, cookie);
    }

    void STDMETHODCALLTYPE UnregisterStereoStatus(DWORD cookie) override {
        if (real2_ != nullptr) real2_->UnregisterStereoStatus(cookie);
    }

    HRESULT STDMETHODCALLTYPE RegisterOcclusionStatusWindow(HWND window, UINT message,
                                                            DWORD* cookie) override {
        if (real2_ == nullptr) return E_NOINTERFACE;
        return real2_->RegisterOcclusionStatusWindow(window, message, cookie);
    }

    HRESULT STDMETHODCALLTYPE RegisterOcclusionStatusEvent(HANDLE event, DWORD* cookie) override {
        if (real2_ == nullptr) return E_NOINTERFACE;
        return real2_->RegisterOcclusionStatusEvent(event, cookie);
    }

    void STDMETHODCALLTYPE UnregisterOcclusionStatus(DWORD cookie) override {
        if (real2_ != nullptr) real2_->UnregisterOcclusionStatus(cookie);
    }

    HRESULT STDMETHODCALLTYPE CreateSwapChainForComposition(
        IUnknown* device, const DXGI_SWAP_CHAIN_DESC1* desc, IDXGIOutput* restrict_to_output,
        IDXGISwapChain1** swap_chain) override {
        if (real2_ == nullptr) return E_NOINTERFACE;
        const HRESULT hr = real2_->CreateSwapChainForComposition(device, desc, restrict_to_output,
                                                                 swap_chain);
        if (SUCCEEDED(hr) && swap_chain != nullptr && *swap_chain != nullptr) {
            IDXGISwapChain* base = *swap_chain;
            const HRESULT wrap = WrapSwapChain(&base, counters_);
            if (FAILED(wrap)) {
                (*swap_chain)->Release();
                *swap_chain = nullptr;
                return wrap;
            }
            *swap_chain = static_cast<IDXGISwapChain1*>(base);
        }
        return hr;
    }

private:
    IDXGIFactory* real_ = nullptr;
    IDXGIFactory1* real1_ = nullptr;
    IDXGIFactory2* real2_ = nullptr;
    ProxyInterceptCounters* counters_ = nullptr;
    std::atomic<ULONG> refs_{1};
};

bool IsWrappedFactoryIid(REFIID riid) {
    return IsEqualIID(riid, __uuidof(IDXGIFactory)) ||
           IsEqualIID(riid, __uuidof(IDXGIFactory1)) ||
           IsEqualIID(riid, __uuidof(IDXGIFactory2));
}

HRESULT WrapFactory(REFIID riid, void** factory) {
    if (factory == nullptr || *factory == nullptr) return S_OK;
    if (!IsWrappedFactoryIid(riid)) return S_OK;
    IUnknown* original = static_cast<IUnknown*>(*factory);
    IDXGIFactory* real = nullptr;
    HRESULT hr = original->QueryInterface(IID_PPV_ARGS(&real));
    if (FAILED(hr) || real == nullptr) {
        original->Release();
        *factory = nullptr;
        return hr;
    }
    auto* wrapper = new (std::nothrow) VultraFactory(real, &g_counters);
    if (wrapper == nullptr) {
        real->Release();
        original->Release();
        *factory = nullptr;
        return E_OUTOFMEMORY;
    }
    original->Release();
    *factory = nullptr;
    hr = wrapper->QueryInterface(riid, factory);
    wrapper->Release();
    return hr;
}

} // namespace


extern "C" HRESULT WINAPI CreateDXGIFactory(REFIID riid, void** factory) {
    ProxyLog("CreateDXGIFactory entered");
    using Fn = HRESULT(WINAPI*)(REFIID, void**);
    const Fn fn = RealProc<Fn>("CreateDXGIFactory");
    if (fn == nullptr) return ProcNotFound();
    const HRESULT hr = fn(riid, factory);
    if (SUCCEEDED(hr)) {
        const HRESULT wrap = WrapFactory(riid, factory);
        ProxyLog(wrap == S_OK ? "CreateDXGIFactory wrapped" : "CreateDXGIFactory wrap failed");
        if (FAILED(wrap)) return wrap;
    }
    return hr;
}

extern "C" HRESULT WINAPI CreateDXGIFactory1(REFIID riid, void** factory) {
    ProxyLog("CreateDXGIFactory1 entered");
    using Fn = HRESULT(WINAPI*)(REFIID, void**);
    const Fn fn = RealProc<Fn>("CreateDXGIFactory1");
    if (fn == nullptr) return ProcNotFound();
    const HRESULT hr = fn(riid, factory);
    if (SUCCEEDED(hr)) {
        const HRESULT wrap = WrapFactory(riid, factory);
        if (FAILED(wrap)) return wrap;
    }
    return hr;
}

extern "C" HRESULT WINAPI CreateDXGIFactory2(UINT flags, REFIID riid, void** factory) {
    using Fn = HRESULT(WINAPI*)(UINT, REFIID, void**);
    const Fn fn = RealProc<Fn>("CreateDXGIFactory2");
    if (fn == nullptr) return ProcNotFound();
    const HRESULT hr = fn(flags, riid, factory);
    if (SUCCEEDED(hr)) {
        const HRESULT wrap = WrapFactory(riid, factory);
        if (FAILED(wrap)) return wrap;
    }
    return hr;
}

extern "C" HRESULT WINAPI DXGIDeclareAdapterRemovalSupport() {
    using Fn = HRESULT(WINAPI*)();
    const Fn fn = RealProc<Fn>("DXGIDeclareAdapterRemovalSupport");
    if (fn == nullptr) return ProcNotFound();
    return fn();
}

extern "C" HRESULT WINAPI DXGIGetDebugInterface1(UINT flags, REFIID riid, void** debug) {
    using Fn = HRESULT(WINAPI*)(UINT, REFIID, void**);
    const Fn fn = RealProc<Fn>("DXGIGetDebugInterface1");
    if (fn == nullptr) return ProcNotFound();
    return fn(flags, riid, debug);
}

extern "C" const wchar_t* WINAPI VultraProxyGetRealDllPath() {
    LoadRealDxgi();
    return g_state.path.c_str();
}

extern "C" void WINAPI VultraProxyGetInterceptStats(ProxyInterceptStats* out, uint32_t out_size) {
    g_counters.Snapshot(out, out_size);
}

extern "C" void WINAPI VultraProxyResetInterceptStats() {
    g_counters.Reset();
}
