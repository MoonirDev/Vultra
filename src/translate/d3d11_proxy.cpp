// Vultra D3D11 pass-through proxy.
//
// This DLL exports the D3D11 device-creation entry points and forwards each
// call to the real System32\d3d11.dll, which is loaded by absolute path. It
// contains no graphics implementation and performs no hooking. It is intended
// to be loaded explicitly from a temporary directory under the name d3d11.dll
// by the Vultra pass-through probe; it is never installed over the system DLL.

#include <windows.h>

#include <d3d11.h>

#include <string>
#include <utility>

namespace {

std::wstring& RealDllPath() {
    static std::wstring path;
    return path;
}

HMODULE& RealDllModule() {
    static HMODULE module = nullptr;
    return module;
}

HMODULE LoadRealD3D11() {
    HMODULE& module = RealDllModule();
    if (module != nullptr) return module;

    wchar_t directory[MAX_PATH] = {};
    const UINT length = GetSystemDirectoryW(directory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return nullptr;

    std::wstring path(directory, length);
    path += L"\\d3d11.dll";
    HMODULE loaded = LoadLibraryW(path.c_str());
    if (loaded == nullptr) return nullptr;

    // Guard against the loader returning this proxy under its substituted name.
    // Forwarding to ourselves would recurse instead of reaching System32.
    wchar_t loaded_path[MAX_PATH] = {};
    const DWORD loaded_length = GetModuleFileNameW(loaded, loaded_path, MAX_PATH);
    if (loaded_length == 0 || loaded_length >= MAX_PATH ||
        _wcsicmp(loaded_path, path.c_str()) != 0) {
        FreeLibrary(loaded);
        return nullptr;
    }

    module = loaded;
    RealDllPath() = std::move(path);
    return module;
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
    return fn(adapter, driver_type, software, flags, feature_levels, feature_level_count, sdk_version,
              swap_chain_desc, swap_chain, device, feature_level, context);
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

// Diagnostics only: reports the absolute path of the real DLL this proxy
// forwards to. It does not expose graphics state.
extern "C" const wchar_t* WINAPI VultraProxyGetRealDllPath() {
    LoadRealD3D11();
    return RealDllPath().c_str();
}
