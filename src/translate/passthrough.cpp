#include "vultra/translate/passthrough.hpp"

#include "d3d_common.hpp"
#include "proxy_staging.hpp"

#include <windows.h>

#include <d3d11.h>

#include <filesystem>
#include <iterator>
#include <string>
#include <system_error>

namespace vultra::translate {
namespace {

using detail::FeatureLevelName;
using detail::HexHResult;
using detail::ModulePath;
using detail::Narrow;
using detail::SamePath;
using detail::StagedProxy;
using detail::SystemDirectory;

using CreateDeviceFn = HRESULT(WINAPI*)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT,
                                        const D3D_FEATURE_LEVEL*, UINT, UINT, ID3D11Device**,
                                        D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);

void ProbeDeviceCreation(HMODULE module, DeviceCreationProbe* result) {
    const FARPROC entry = module != nullptr ? GetProcAddress(module, "D3D11CreateDevice") : nullptr;
    result->entry_resolved = entry != nullptr;
    if (entry == nullptr) {
        result->hresult = static_cast<int32_t>(HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND));
        return;
    }

    const auto create = reinterpret_cast<CreateDeviceFn>(entry);
    const D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0,
    };

    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_10_0;
    HRESULT hr = create(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels,
                        static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &device, &level,
                        &context);
    result->driver_type_requested = "hardware";

    if (FAILED(hr)) {
        if (context != nullptr) {
            context->Release();
            context = nullptr;
        }
        if (device != nullptr) {
            device->Release();
            device = nullptr;
        }
        hr = create(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels,
                    static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &device, &level,
                    &context);
        result->driver_type_requested = "warp";
    }

    result->hresult = static_cast<int32_t>(hr);
    result->device_created = device != nullptr;
    result->context_created = context != nullptr;
    result->feature_level = static_cast<int32_t>(level);
    result->success = SUCCEEDED(hr) && device != nullptr && context != nullptr;

    if (context != nullptr) context->Release();
    if (device != nullptr) device->Release();
}

json::Value DeviceProbeToJson(const DeviceCreationProbe& probe) {
    json::Value value = json::Value::Object{};
    value.Set("loaded", probe.loaded);
    value.Set("source_path", probe.source_path);
    value.Set("module_path", probe.module_path);
    value.Set("real_dll_path", probe.real_dll_path);
    value.Set("entry_resolved", probe.entry_resolved);
    value.Set("hresult", probe.hresult);
    value.Set("hresult_hex", HexHResult(probe.hresult));
    value.Set("success", probe.success);
    value.Set("driver_type_requested", probe.driver_type_requested);
    value.Set("feature_level", probe.feature_level);
    value.Set("feature_level_name", FeatureLevelName(probe.feature_level));
    value.Set("device_created", probe.device_created);
    value.Set("context_created", probe.context_created);
    return value;
}

} // namespace

PassthroughProbeResult RunPassthroughProbe() {
    PassthroughProbeResult result;
    result.outcome = "passthrough-probe";

    const std::wstring system_directory = SystemDirectory();
    if (system_directory.empty()) {
        result.outcome = "setup-failed";
        result.error = "GetSystemDirectoryW failed";
        return result;
    }
    const std::wstring system_dll = system_directory + L"\\d3d11.dll";

    HMODULE direct_module =
        LoadLibraryExW(system_dll.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    result.direct.loaded = direct_module != nullptr;
    result.direct.source_path = Narrow(system_dll);
    result.direct.module_path = ModulePath(direct_module);
    if (direct_module == nullptr) {
        result.outcome = "setup-failed";
        result.error = "failed to load System32\\d3d11.dll";
        return result;
    }
    ProbeDeviceCreation(direct_module, &result.direct);

    wchar_t executable[MAX_PATH] = {};
    const DWORD executable_length = GetModuleFileNameW(nullptr, executable, MAX_PATH);
    if (executable_length == 0 || executable_length >= MAX_PATH) {
        result.outcome = "setup-failed";
        result.error = "GetModuleFileNameW failed";
        FreeLibrary(direct_module);
        return result;
    }
    const std::filesystem::path executable_directory =
        std::filesystem::path(executable).parent_path();
    const std::filesystem::path proxy_source = executable_directory / L"vultra_d3d11_proxy.dll";
    std::error_code ec;
    if (!std::filesystem::exists(proxy_source, ec) || ec) {
        result.outcome = "setup-failed";
        result.error = "vultra_d3d11_proxy.dll was not found next to vultra_bench.exe";
        FreeLibrary(direct_module);
        return result;
    }

    StagedProxy staging;
    std::string staging_error;
    if (!staging.Stage(proxy_source, L"d3d11.dll", &staging_error)) {
        result.outcome = "setup-failed";
        result.error = staging_error;
        FreeLibrary(direct_module);
        return result;
    }
    result.proxy.loaded = staging.loaded();
    result.proxy.source_path = staging.source_path();
    result.proxy.module_path = staging.module_path();
    HMODULE proxy_module = staging.module();

    using RealPathFn = const wchar_t*(WINAPI*)();
    const auto real_path =
        reinterpret_cast<RealPathFn>(GetProcAddress(proxy_module, "VultraProxyGetRealDllPath"));
    ProbeDeviceCreation(proxy_module, &result.proxy);
    if (real_path != nullptr) {
        const wchar_t* path = real_path();
        if (path != nullptr) result.proxy.real_dll_path = Narrow(path);
    }

    const FARPROC direct_entry = GetProcAddress(direct_module, "D3D11CreateDevice");
    const FARPROC proxy_entry = GetProcAddress(proxy_module, "D3D11CreateDevice");
    result.entry_points_differ =
        direct_entry != nullptr && proxy_entry != nullptr && direct_entry != proxy_entry;
    result.proxy_forwarded_to_system32 = SamePath(result.proxy.real_dll_path, Narrow(system_dll));
    result.match = result.direct.success && result.proxy.success &&
                   result.direct.driver_type_requested == result.proxy.driver_type_requested &&
                   result.direct.feature_level == result.proxy.feature_level &&
                   result.direct.device_created == result.proxy.device_created &&
                   result.direct.context_created == result.proxy.context_created &&
                   result.direct.hresult == result.proxy.hresult;
    const bool validation_ok =
        result.match && result.entry_points_differ && result.proxy_forwarded_to_system32;

    std::string cleanup_error;
    const bool staging_cleanup = staging.Cleanup(&cleanup_error);
    const bool direct_cleanup = FreeLibrary(direct_module) != FALSE;
    result.cleanup_ok = staging_cleanup && direct_cleanup;
    if (!result.cleanup_ok) {
        result.cleanup_error = cleanup_error;
        if (!direct_cleanup) {
            if (!result.cleanup_error.empty()) result.cleanup_error += "; ";
            result.cleanup_error += "FreeLibrary(direct) failed";
        }
    }

    result.success = validation_ok && result.cleanup_ok;
    result.outcome = result.success ? "passthrough-validated" : "failed";
    if (!result.success) {
        if (!validation_ok) {
            if (!result.direct.success) {
                result.error = "direct D3D11 device creation failed (" +
                               HexHResult(result.direct.hresult) + ")";
            } else if (!result.proxy.success) {
                result.error = "proxy D3D11 device creation failed (" +
                               HexHResult(result.proxy.hresult) + ")";
            } else if (!result.match) {
                result.error = "proxy result does not match direct device creation";
            } else if (!result.entry_points_differ) {
                result.error = "proxy export resolved to the same address as System32";
            } else {
                result.error = "proxy did not forward to System32\\d3d11.dll";
            }
        } else {
            result.error = "cleanup failed: " + result.cleanup_error;
        }
    }
    return result;
}

json::Value PassthroughProbeToJson(const PassthroughProbeResult& result, const std::string& build,
                                   const std::string& timestamp) {
    json::Value root = json::Value::Object{};
    root.Set("tool", "vultra_translation_passthrough");
    root.Set("schema", 2);
    root.Set("build", build);
    root.Set("timestamp", timestamp);
    root.Set("success", result.success);
    root.Set("outcome", result.outcome);
    root.Set("error", result.error);
    root.Set("note",
             "Opt-in proxy probe. A uniquely named temporary directory holds the proxy DLL as "
             "d3d11.dll. The D3D11 device is created through the proxy, which forwards to "
             "System32\\d3d11.dll. System32 is not modified, no process is injected and no game "
             "is involved.");
    root.Set("direct", DeviceProbeToJson(result.direct));
    root.Set("proxy", DeviceProbeToJson(result.proxy));
    root.Set("entry_points_differ", result.entry_points_differ);
    root.Set("proxy_forwarded_to_system32", result.proxy_forwarded_to_system32);
    root.Set("match", result.match);
    root.Set("cleanup_ok", result.cleanup_ok);
    root.Set("cleanup_error", result.cleanup_error);
    return root;
}

} // namespace vultra::translate
