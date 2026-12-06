#include "vultra/translate/passthrough.hpp"

#include <windows.h>

#include <d3d11.h>

#include <cstdio>
#include <filesystem>
#include <iterator>
#include <string>
#include <system_error>

namespace vultra::translate {
namespace {

std::wstring SystemDirectory() {
    wchar_t buffer[MAX_PATH] = {};
    const UINT length = GetSystemDirectoryW(buffer, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return {};
    return std::wstring(buffer, length);
}

std::string Narrow(const std::wstring& value) {
    if (value.empty()) return {};
    const int length = WideCharToMultiByte(CP_UTF8, 0, value.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (length <= 1) return {};
    std::string result(static_cast<size_t>(length - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.c_str(), -1, result.data(), length, nullptr, nullptr);
    return result;
}

std::string ModulePath(HMODULE module) {
    if (module == nullptr) return {};
    wchar_t buffer[MAX_PATH] = {};
    const DWORD length = GetModuleFileNameW(module, buffer, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return {};
    return Narrow(std::wstring(buffer, length));
}

std::string HexHResult(int32_t value) {
    char buffer[16] = {};
    std::snprintf(buffer, sizeof(buffer), "0x%08X", static_cast<unsigned>(value));
    return buffer;
}

const char* FeatureLevelName(int32_t level) {
    switch (level) {
    case static_cast<int32_t>(D3D_FEATURE_LEVEL_11_1):
        return "11_1";
    case static_cast<int32_t>(D3D_FEATURE_LEVEL_11_0):
        return "11_0";
    case static_cast<int32_t>(D3D_FEATURE_LEVEL_10_1):
        return "10_1";
    case static_cast<int32_t>(D3D_FEATURE_LEVEL_10_0):
        return "10_0";
    case static_cast<int32_t>(D3D_FEATURE_LEVEL_9_3):
        return "9_3";
    case static_cast<int32_t>(D3D_FEATURE_LEVEL_9_2):
        return "9_2";
    case static_cast<int32_t>(D3D_FEATURE_LEVEL_9_1):
        return "9_1";
    default:
        return "unknown";
    }
}

bool SamePath(const std::string& left, const std::string& right) {
    if (left.empty() || right.empty()) return false;
    const int left_length = MultiByteToWideChar(CP_UTF8, 0, left.c_str(), -1, nullptr, 0);
    const int right_length = MultiByteToWideChar(CP_UTF8, 0, right.c_str(), -1, nullptr, 0);
    if (left_length <= 1 || right_length <= 1) return false;
    std::wstring left_wide(static_cast<size_t>(left_length - 1), L'\0');
    std::wstring right_wide(static_cast<size_t>(right_length - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, left.c_str(), -1, left_wide.data(), left_length);
    MultiByteToWideChar(CP_UTF8, 0, right.c_str(), -1, right_wide.data(), right_length);
    return CompareStringOrdinal(left_wide.c_str(), -1, right_wide.c_str(), -1, TRUE) == CSTR_EQUAL;
}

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
    result->driver_type = "hardware";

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
        result->driver_type = "warp";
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
    value.Set("driver_type", probe.driver_type);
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

    HMODULE direct_module = LoadLibraryW(system_dll.c_str());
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
    if (!std::filesystem::exists(proxy_source, ec)) {
        result.outcome = "setup-failed";
        result.error = "vultra_d3d11_proxy.dll was not found next to vultra_bench.exe";
        FreeLibrary(direct_module);
        return result;
    }
    result.proxy.source_path = Narrow(proxy_source.wstring());

    wchar_t temp_directory[MAX_PATH] = {};
    const DWORD temp_length = GetTempPathW(MAX_PATH, temp_directory);
    if (temp_length == 0 || temp_length >= MAX_PATH) {
        result.outcome = "setup-failed";
        result.error = "GetTempPathW failed";
        FreeLibrary(direct_module);
        return result;
    }
    const std::filesystem::path staging_directory =
        std::filesystem::path(temp_directory) /
        (L"vultra-passthrough-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
         std::to_wstring(GetTickCount64()));
    std::filesystem::create_directory(staging_directory, ec);
    if (ec) {
        result.outcome = "setup-failed";
        result.error = "failed to create the proxy staging directory";
        FreeLibrary(direct_module);
        return result;
    }

    const std::filesystem::path staged_proxy = staging_directory / L"d3d11.dll";
    if (!CopyFileW(proxy_source.c_str(), staged_proxy.c_str(), FALSE)) {
        result.outcome = "setup-failed";
        result.error = "failed to copy vultra_d3d11_proxy.dll to the staging directory";
        std::filesystem::remove_all(staging_directory, ec);
        FreeLibrary(direct_module);
        return result;
    }

    HMODULE proxy_module = LoadLibraryExW(
        staged_proxy.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    result.proxy.loaded = proxy_module != nullptr;
    result.proxy.module_path = ModulePath(proxy_module);
    if (proxy_module == nullptr) {
        result.outcome = "setup-failed";
        result.error = "failed to load the staged proxy d3d11.dll";
        DeleteFileW(staged_proxy.c_str());
        std::filesystem::remove_all(staging_directory, ec);
        FreeLibrary(direct_module);
        return result;
    }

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
                   result.direct.driver_type == result.proxy.driver_type &&
                   result.direct.feature_level == result.proxy.feature_level &&
                   result.direct.device_created == result.proxy.device_created &&
                   result.direct.context_created == result.proxy.context_created &&
                   result.direct.hresult == result.proxy.hresult;
    result.success = result.match && result.entry_points_differ &&
                     result.proxy_forwarded_to_system32;
    result.outcome = result.success ? "passthrough-validated" : "failed";

    if (!result.success) {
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
    }

    FreeLibrary(proxy_module);
    DeleteFileW(staged_proxy.c_str());
    std::filesystem::remove_all(staging_directory, ec);
    FreeLibrary(direct_module);
    return result;
}

json::Value PassthroughProbeToJson(const PassthroughProbeResult& result, const std::string& build,
                                   const std::string& timestamp) {
    json::Value root = json::Value::Object{};
    root.Set("tool", "vultra_translation_passthrough");
    root.Set("schema", 1);
    root.Set("build", build);
    root.Set("timestamp", timestamp);
    root.Set("success", result.success);
    root.Set("outcome", result.outcome);
    root.Set("error", result.error);
    root.Set("note",
             "Opt-in proxy probe. The proxy DLL is loaded from a temporary directory under the "
             "name d3d11.dll and forwards to System32\\d3d11.dll. System32 is not modified, no "
             "process is injected and no game is involved.");
    root.Set("direct", DeviceProbeToJson(result.direct));
    root.Set("proxy", DeviceProbeToJson(result.proxy));
    root.Set("entry_points_differ", result.entry_points_differ);
    root.Set("proxy_forwarded_to_system32", result.proxy_forwarded_to_system32);
    root.Set("match", result.match);
    return root;
}

} // namespace vultra::translate
