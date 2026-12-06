#pragma once

// Shared helpers for the translation probes. These are header-only so the
// probes stay independent and no extra library target is needed.

#include <windows.h>

#include <d3d11.h>

#include <cstdint>
#include <cstdio>
#include <string>

namespace vultra::translate::detail {

inline std::wstring SystemDirectory() {
    wchar_t buffer[MAX_PATH] = {};
    const UINT length = GetSystemDirectoryW(buffer, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return {};
    return std::wstring(buffer, length);
}

inline std::string Narrow(const std::wstring& value) {
    if (value.empty()) return {};
    const int length = WideCharToMultiByte(CP_UTF8, 0, value.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (length <= 1) return {};
    std::string result(static_cast<size_t>(length - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.c_str(), -1, result.data(), length, nullptr, nullptr);
    return result;
}

inline std::string ModulePath(HMODULE module) {
    if (module == nullptr) return {};
    wchar_t buffer[MAX_PATH] = {};
    const DWORD length = GetModuleFileNameW(module, buffer, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return {};
    return Narrow(std::wstring(buffer, length));
}

inline std::string HexHResult(int32_t value) {
    char buffer[16] = {};
    std::snprintf(buffer, sizeof(buffer), "0x%08X", static_cast<unsigned>(value));
    return buffer;
}

inline const char* FeatureLevelName(int32_t level) {
    switch (level) {
    case static_cast<int32_t>(D3D_FEATURE_LEVEL_12_2):
        return "12_2";
    case static_cast<int32_t>(D3D_FEATURE_LEVEL_12_1):
        return "12_1";
    case static_cast<int32_t>(D3D_FEATURE_LEVEL_12_0):
        return "12_0";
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

inline bool SamePath(const std::string& left, const std::string& right) {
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

} // namespace vultra::translate::detail
