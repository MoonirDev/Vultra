#include "vultra/benchmark/translation_probe.hpp"

#include <windows.h>
#include <winver.h>

#include <string>
#include <utility>
#include <vector>

namespace vultra::bench {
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

std::string FileVersion(const std::wstring& path) {
    DWORD handle = 0;
    const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &handle);
    if (size == 0) return {};
    std::vector<BYTE> data(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data())) return {};
    VS_FIXEDFILEINFO* info = nullptr;
    UINT info_size = 0;
    if (!VerQueryValueW(data.data(), L"\\", reinterpret_cast<LPVOID*>(&info), &info_size) || !info) {
        return {};
    }
    const DWORD ms = info->dwFileVersionMS;
    const DWORD ls = info->dwFileVersionLS;
    return std::to_string(HIWORD(ms)) + "." + std::to_string(LOWORD(ms)) + "." +
           std::to_string(HIWORD(ls)) + "." + std::to_string(LOWORD(ls));
}

void ProbeApi(const std::wstring& directory, const wchar_t* dll, const char* name,
              const std::vector<const char*>& entry_points, TranslationApiInfo* info) {
    info->name = name;
    const std::wstring path = directory + L"\\" + dll;
    info->path = Narrow(path);
    info->version = FileVersion(path);

    HMODULE module = LoadLibraryW(path.c_str());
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
    result.success = true;
    return result;
}

json::Value TranslationProbeToJson(const TranslationProbeResult& result, const std::string& build,
                                   const std::string& timestamp) {
    json::Value root = json::Value::Object{};
    root.Set("tool", "vultra_translation_probe");
    root.Set("schema", 1);
    root.Set("build", build);
    root.Set("timestamp", timestamp);
    root.Set("success", result.success);
    root.Set("outcome", result.outcome);
    root.Set("error", result.error);
    root.Set("note",
             "Read-only capability probe. No hooking, injection, DLL replacement or device "
             "creation is performed.");

    json::Value apis = json::Value::Array{};
    for (const auto& api : result.apis) {
        json::Value entry = json::Value::Object{};
        entry.Set("name", api.name);
        entry.Set("path", api.path);
        entry.Set("version", api.version);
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
