#include "vultra/benchmark/translation_probe.hpp"

#include <windows.h>
#include <winver.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace vultra::bench {
namespace {

struct VersionInfo {
    std::string string_version;
    std::string fixed_version;
};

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
    const int written =
        WideCharToMultiByte(CP_UTF8, 0, value.c_str(), -1, result.data(), length, nullptr, nullptr);
    if (written != length) return {};
    return result;
}

VersionInfo ReadVersion(const std::wstring& path) {
    VersionInfo version;
    DWORD handle = 0;
    const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &handle);
    if (size == 0) return version;
    std::vector<BYTE> data(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data())) return version;

    VS_FIXEDFILEINFO* fixed = nullptr;
    UINT fixed_size = 0;
    if (VerQueryValueW(data.data(), L"\\", reinterpret_cast<LPVOID*>(&fixed), &fixed_size) &&
        fixed != nullptr && fixed_size >= sizeof(VS_FIXEDFILEINFO) &&
        fixed->dwSignature == VS_FFI_SIGNATURE) {
        const DWORD ms = fixed->dwFileVersionMS;
        const DWORD ls = fixed->dwFileVersionLS;
        version.fixed_version = std::to_string(HIWORD(ms)) + "." + std::to_string(LOWORD(ms)) + "." +
                                std::to_string(HIWORD(ls)) + "." + std::to_string(LOWORD(ls));
    }

    struct Translation {
        WORD language;
        WORD code_page;
    };
    Translation* translation = nullptr;
    UINT translation_size = 0;
    if (VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation",
                       reinterpret_cast<LPVOID*>(&translation), &translation_size) &&
        translation != nullptr && translation_size >= sizeof(Translation)) {
        wchar_t query[64] = {};
        if (swprintf_s(query, L"\\StringFileInfo\\%04x%04x\\FileVersion",
                       translation->language, translation->code_page) > 0) {
            wchar_t* value = nullptr;
            UINT value_size = 0;
            if (VerQueryValueW(data.data(), query, reinterpret_cast<LPVOID*>(&value), &value_size) &&
                value != nullptr && value_size > 0) {
                std::wstring text(value, value_size);
                while (!text.empty() && text.back() == L'\0') text.pop_back();
                version.string_version = Narrow(text);
            }
        }
    }

    if (version.string_version.empty()) version.string_version = version.fixed_version;
    return version;
}

void ProbeApi(const std::wstring& directory, const wchar_t* dll, const char* name,
              const std::vector<const char*>& entry_points, TranslationApiInfo* info) {
    info->name = name;
    const std::wstring path = directory + L"\\" + dll;
    info->path = Narrow(path);
    const VersionInfo version = ReadVersion(path);
    info->version = version.string_version;
    info->fixed_version = version.fixed_version;

    HMODULE module = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    info->available = module != nullptr;
    for (const char* entry : entry_points) {
        info->entry_points.emplace_back(entry);
        info->entry_point_available.push_back(module && GetProcAddress(module, entry) != nullptr);
    }
    if (module) FreeLibrary(module);
}

} // namespace

TranslationProbeResult RunTranslationProbe() {
    TranslationProbeResult result;
    result.outcome = "translation-capability-probe";
    const std::wstring directory = SystemDirectory();
    if (directory.empty()) {
        result.outcome = "failed";
        result.error = "GetSystemDirectoryW failed";
        return result;
    }

    TranslationApiInfo d3d11;
    ProbeApi(directory, L"d3d11.dll", "d3d11", {"D3D11CreateDevice"}, &d3d11);
    TranslationApiInfo dxgi;
    ProbeApi(directory, L"dxgi.dll", "dxgi", {"CreateDXGIFactory1"}, &dxgi);
    TranslationApiInfo d3d12;
    ProbeApi(directory, L"d3d12.dll", "d3d12", {"D3D12CreateDevice"}, &d3d12);
    TranslationApiInfo opengl;
    ProbeApi(directory, L"opengl32.dll", "opengl32", {"wglCreateContext", "wglGetProcAddress"}, &opengl);

    result.apis = {std::move(d3d11), std::move(dxgi), std::move(d3d12), std::move(opengl)};
    result.all_available =
        std::all_of(result.apis.begin(), result.apis.end(),
                    [](const TranslationApiInfo& api) { return api.available; });
    result.success = true;
    return result;
}

json::Value TranslationProbeToJson(const TranslationProbeResult& result, const std::string& build,
                                   const std::string& timestamp) {
    json::Value root = json::Value::Object{};
    root.Set("tool", "vultra_translation_probe");
    root.Set("schema", 2);
    root.Set("build", build);
    root.Set("timestamp", timestamp);
    root.Set("success", result.success);
    root.Set("success_note",
             "success means the probe completed; inspect apis[].available for runtime "
             "capability. An unavailable API does not make the probe itself fail.");
    root.Set("all_available", result.all_available);
    root.Set("outcome", result.outcome);
    root.Set("error", result.error);
    root.Set("note",
             "Read-only capability probe. No hooking, injection, DLL replacement, device "
             "creation, adapter enumeration or feature-level query is performed.");

    json::Value apis = json::Value::Array{};
    for (const auto& api : result.apis) {
        json::Value entry = json::Value::Object{};
        entry.Set("name", api.name);
        entry.Set("path", api.path);
        entry.Set("version", api.version);
        entry.Set("fixed_version", api.fixed_version);
        entry.Set("available", api.available);
        json::Value entry_points = json::Value::Array{};
        for (size_t i = 0; i < api.entry_points.size(); ++i) {
            json::Value point = json::Value::Object{};
            point.Set("name", api.entry_points[i]);
            point.Set("available", i < api.entry_point_available.size() && api.entry_point_available[i]);
            entry_points.Push(std::move(point));
        }
        entry.Set("entry_points", std::move(entry_points));
        apis.Push(std::move(entry));
    }
    root.Set("apis", std::move(apis));
    return root;
}

} // namespace vultra::bench
