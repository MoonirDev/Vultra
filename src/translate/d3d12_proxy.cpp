// Vultra D3D12 pass-through proxy (first increment).
//
// Exports the d3d12.dll surface: the .def forwards every export to
// `d3d12_real.dll` (a copy of the system DLL staged beside the application)
// except D3D12CreateDevice, which is implemented here to log the requested
// adapter and feature level before forwarding. This is the interception
// foundation for a D3D12 translation path; it does not translate anything yet.

#include <windows.h>
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <d3dcommon.h>
#include <dxgi.h>

#include <atomic>

#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>

namespace {

struct RealD3d12State {
    HMODULE module = nullptr;
    std::wstring path;
};

RealD3d12State g_state;
INIT_ONCE g_init_once = INIT_ONCE_STATIC_INIT;

BOOL CALLBACK InitRealD3d12(PINIT_ONCE, PVOID, PVOID*) {
    wchar_t directory[MAX_PATH] = {};
    const UINT length = GetSystemDirectoryW(directory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return TRUE;
    std::wstring requested(directory, length);
    requested += L"\\d3d12.dll";
    HMODULE loaded = LoadLibraryW(requested.c_str());
    if (loaded == nullptr) return TRUE;

    // Guard against the loader returning this proxy under its substituted name.
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&InitRealD3d12), &self);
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

HMODULE LoadRealD3d12() {
    InitOnceExecuteOnce(&g_init_once, InitRealD3d12, nullptr, nullptr);
    return g_state.module;
}

template <typename T>
T RealProc(const char* name) {
    HMODULE module = LoadRealD3d12();
    if (module == nullptr) return nullptr;
    return reinterpret_cast<T>(GetProcAddress(module, name));
}

void LogLine(const std::string& line) {
    wchar_t path[MAX_PATH] = {};
    DWORD length = GetEnvironmentVariableW(L"VULTRA_D3D12_LOG", path, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) {
        length = GetTempPathW(MAX_PATH, path);
        if (length == 0 || length + 18 >= MAX_PATH) return;
        wcscat_s(path, L"vultra-d3d12.log");
    }
    HANDLE file = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ, nullptr,
                              OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    const std::string text = line + "\n";
    DWORD written = 0;
    WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written,
              nullptr);
    CloseHandle(file);
}

HRESULT ProcNotFound() {
    return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
}

} // namespace

namespace {

// First wrapped D3D12 interface of the layer: ID3D12Debug is public and small.
class DebugWrapper final : public ID3D12Debug {
  public:
    explicit DebugWrapper(ID3D12Debug* real) : real_(real) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        if (out == nullptr) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(ID3D12Debug)) {
            *out = static_cast<ID3D12Debug*>(this);
            AddRef();
            return S_OK;
        }
        return real_->QueryInterface(riid, out);
    }
    ULONG STDMETHODCALLTYPE AddRef() override {
        return ++references_;
    }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG remaining = --references_;
        if (remaining == 0) {
            real_->Release();
            delete this;
        }
        return remaining;
    }
    void STDMETHODCALLTYPE EnableDebugLayer() override {
        LogLine("ID3D12Debug::EnableDebugLayer");
        real_->EnableDebugLayer();
    }

  private:
    ID3D12Debug* real_ = nullptr;
    std::atomic<ULONG> references_{1};
};

} // namespace

extern "C" HRESULT WINAPI D3D12GetDebugInterface(REFIID riid, void** debug) {
    using Fn = HRESULT(WINAPI*)(REFIID, void**);
    const Fn fn = RealProc<Fn>("D3D12GetDebugInterface");
    if (fn == nullptr) return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
    const HRESULT hr = fn(riid, debug);
    if (SUCCEEDED(hr) && debug != nullptr && *debug != nullptr &&
        riid == __uuidof(ID3D12Debug)) {
        auto* real = static_cast<ID3D12Debug*>(*debug);
        *debug = static_cast<ID3D12Debug*>(new DebugWrapper(real));
        LogLine("D3D12GetDebugInterface wrapped ID3D12Debug");
    }
    return hr;
}

extern "C" HRESULT WINAPI D3D12CreateDevice(IUnknown* adapter,
                                           D3D_FEATURE_LEVEL minimum_feature_level,
                                           REFIID riid, void** device) {
    using Fn = HRESULT(WINAPI*)(IUnknown*, D3D_FEATURE_LEVEL, REFIID, void**);
    const Fn fn = RealProc<Fn>("D3D12CreateDevice");
    if (fn == nullptr) return ProcNotFound();
    const HRESULT hr = fn(adapter, minimum_feature_level, riid, device);
    char level_text[16] = {};
    std::snprintf(level_text, sizeof(level_text), "0x%04X",
                  static_cast<unsigned>(minimum_feature_level));
    char hr_text[16] = {};
    std::snprintf(hr_text, sizeof(hr_text), "0x%08X", static_cast<unsigned>(hr));
    std::string line = std::string("D3D12CreateDevice feature_level=") +
                       level_text + " hr=" + hr_text +
                       " out_pointer=" + (device != nullptr ? "1" : "0") +
                       " returned=" +
                       (device != nullptr && *device != nullptr ? "1" : "0");
    if (adapter != nullptr) {
        IDXGIAdapter* dxgi_adapter = nullptr;
        if (SUCCEEDED(adapter->QueryInterface(IID_PPV_ARGS(&dxgi_adapter))) &&
            dxgi_adapter != nullptr) {
            DXGI_ADAPTER_DESC desc{};
            if (SUCCEEDED(dxgi_adapter->GetDesc(&desc))) {
                char name[512] = {};
                WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name,
                                    sizeof(name), nullptr, nullptr);
                unsigned long long luid = 0;
                std::memcpy(&luid, &desc.AdapterLuid, sizeof(luid));
                line += " adapter=\"" + std::string(name) + "\" luid=0x" +
                        std::to_string(luid);
            }
            dxgi_adapter->Release();
        }
    }
    LogLine(line);
    return hr;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
    (void)instance;
    (void)reserved;
    if (reason == DLL_PROCESS_DETACH) {
        if (g_state.module != nullptr) FreeLibrary(g_state.module);
        g_state.module = nullptr;
    }
    return TRUE;
}
