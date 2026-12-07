#include "vultra/translate/app_capture.hpp"

#include "vultra/core/platform.hpp"

#include <windows.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

namespace vultra::translate {
namespace {

constexpr const char* kExpectedChecksum = "0x3e909f32e8ba2325";
constexpr uint32_t kExpectedWidth = 256;
constexpr uint32_t kExpectedHeight = 256;
constexpr uint32_t kExpectedFormat = 87; // DXGI_FORMAT_B8G8R8A8_UNORM
constexpr uint32_t kExpectedFrames = 5;

std::filesystem::path MakeTempDir(std::string* error) {
    wchar_t temp_directory[MAX_PATH] = {};
    const DWORD temp_length = GetTempPathW(MAX_PATH, temp_directory);
    if (temp_length == 0 || temp_length >= MAX_PATH) {
        if (error) *error = "GetTempPathW failed";
        return {};
    }
    wchar_t unique_name[MAX_PATH] = {};
    if (GetTempFileNameW(temp_directory, L"vul", 0, unique_name) == 0) {
        if (error) *error = "GetTempFileNameW failed";
        return {};
    }
    if (!DeleteFileW(unique_name)) {
        if (error) *error = "failed to remove the temporary seed file";
        return {};
    }
    if (!CreateDirectoryW(unique_name, nullptr)) {
        if (error) *error = "failed to create a temporary directory";
        return {};
    }
    const DWORD attributes = GetFileAttributesW(unique_name);
    if (attributes == INVALID_FILE_ATTRIBUTES ||
        (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        RemoveDirectoryW(unique_name);
        if (error) *error = "temporary directory is a reparse point or is inaccessible";
        return {};
    }
    return std::filesystem::path(unique_name);
}

bool FileExists(const std::filesystem::path& path) {
    std::error_code ec;
    const bool exists = std::filesystem::exists(path, ec);
    return !ec && exists;
}

struct CleanupGuard {
    std::filesystem::path direct;
    std::filesystem::path proxy;
    ~CleanupGuard() {
        std::error_code ec;
        if (!direct.empty()) std::filesystem::remove_all(direct, ec);
        ec.clear();
        if (!proxy.empty()) std::filesystem::remove_all(proxy, ec);
    }
};

struct EnvironmentGuard {
    std::wstring name;
    std::wstring previous;
    bool had_value = false;

    explicit EnvironmentGuard(const wchar_t* variable) : name(variable) {
        const DWORD length = GetEnvironmentVariableW(name.c_str(), nullptr, 0);
        if (length > 0) {
            previous.resize(length);
            const DWORD written =
                GetEnvironmentVariableW(name.c_str(), previous.data(), length);
            if (written > 0 && written < length) {
                previous.resize(written);
                had_value = true;
            }
        }
    }

    ~EnvironmentGuard() {
        SetEnvironmentVariableW(name.c_str(), had_value ? previous.c_str() : nullptr);
    }

    void Set(const std::wstring& value) {
        SetEnvironmentVariableW(name.c_str(), value.c_str());
    }

    void Clear() {
        SetEnvironmentVariableW(name.c_str(), nullptr);
    }
};

bool CopyFile(const std::filesystem::path& source, const std::filesystem::path& destination,
              std::string* error) {
    std::error_code ec;
    if (!std::filesystem::copy_file(source, destination,
                                    std::filesystem::copy_options::overwrite_existing, ec) ||
        ec) {
        if (error) {
            *error = "failed to copy " + platform::Utf8FromWide(source.wstring()) + " to " +
                     platform::Utf8FromWide(destination.wstring());
        }
        return false;
    }
    return true;
}

bool RunProcess(const std::filesystem::path& application,
                const std::filesystem::path& working_directory, AppCaptureResult* result,
                int32_t* exit_code, std::string* error) {
    platform::DisplayRect secondary_area;
    const bool has_secondary = platform::SecondaryWorkArea(&secondary_area);
    std::wstring command_line = L"\"" + application.wstring() + L"\"";
    if (has_secondary) {
        const int window_x = secondary_area.x +
                             static_cast<int>((secondary_area.width - kExpectedWidth) / 2);
        const int window_y = secondary_area.y +
                             static_cast<int>((secondary_area.height - kExpectedHeight) / 2);
        command_line += L" --window-x " + std::to_wstring(window_x) + L" --window-y " +
                        std::to_wstring(window_y);
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(application.c_str(), command_line.data(), nullptr, nullptr, FALSE, 0,
                        nullptr, working_directory.c_str(), &startup, &process)) {
        if (error) *error = "CreateProcessW failed (" + std::to_string(GetLastError()) + ")";
        return false;
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    for (;;) {
        if (has_secondary) {
            const platform::WindowPlacement placement = platform::MoveProcessWindowsToSecondary(
                process.dwProcessId, working_directory.wstring(), secondary_area);
            if (placement.found && result != nullptr) {
                const bool sane = placement.x >= -10000 && placement.x <= 30000 &&
                                  placement.y >= -10000 && placement.y <= 30000;
                result->window_on_secondary = placement.on_secondary && sane;
                result->window_moved = placement.moved && sane;
                result->window_x = placement.x;
                result->window_y = placement.y;
                result->window_width = placement.width;
                result->window_height = placement.height;
            }
        }
        const DWORD wait = WaitForSingleObject(process.hProcess, 100);
        if (wait == WAIT_OBJECT_0) break;
        if (std::chrono::steady_clock::now() >= deadline) {
            TerminateProcess(process.hProcess, 1);
            WaitForSingleObject(process.hProcess, 5000);
            CloseHandle(process.hThread);
            CloseHandle(process.hProcess);
            if (error) *error = "child process did not exit within 30 seconds";
            return false;
        }
    }
    DWORD code = 1;
    if (!GetExitCodeProcess(process.hProcess, &code)) {
        if (error) *error = "GetExitCodeProcess failed";
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        return false;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    *exit_code = static_cast<int32_t>(code);
    return true;
}

struct CapturedFrame {
    std::string checksum;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t format = 0;
};

std::string HexHashOf(const std::vector<uint8_t>& data) {
    uint64_t hash = 14695981039346656037ull;
    for (const uint8_t byte : data) {
        hash ^= byte;
        hash *= 1099511628211ull;
    }
    char buffer[32] = {};
    std::snprintf(buffer, sizeof(buffer), "0x%016llx",
                  static_cast<unsigned long long>(hash));
    return buffer;
}

bool ReadBinaryFile(const std::filesystem::path& path, std::vector<uint8_t>* data) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) return false;
    data->assign(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    return stream.good() || stream.eof();
}

std::string TokenValue(const std::string& token, const char* prefix) {
    const size_t length = std::strlen(prefix);
    if (token.size() <= length || token.compare(0, length, prefix) != 0) return {};
    return token.substr(length);
}

void LoadShaders(const std::filesystem::path& directory,
                 std::vector<CapturedShader>* shaders) {
    std::ifstream manifest(directory / L"manifest.txt");
    if (!manifest) return;
    std::string line;
    while (std::getline(manifest, line)) {
        std::istringstream tokens(line);
        std::string token;
        CapturedShader shader;
        while (tokens >> token) {
            if (const auto stage_value = TokenValue(token, "stage="); !stage_value.empty()) { shader.stage = stage_value;
            } else if (const auto entry_value = TokenValue(token, "entry="); !entry_value.empty()) { shader.entry = entry_value;
            } else if (const auto target_value = TokenValue(token, "target="); !target_value.empty()) { shader.target = target_value;
            } else if (const auto source_value = TokenValue(token, "source="); !source_value.empty()) { shader.source_name = source_value;
            } else if (const auto bytecode_value = TokenValue(token, "bytecode="); !bytecode_value.empty()) { shader.bytecode_name = bytecode_value;
            }
        }
        const auto unsafe_name = [](const std::string& name) {
            return name.empty() || name.find("..") != std::string::npos ||
                   name.find('/') != std::string::npos || name.find('\\') != std::string::npos ||
                   name.find(':') != std::string::npos;
        };
        if (shader.stage.empty() || shader.entry.empty() || shader.target.empty() ||
            shader.bytecode_name.empty() || unsafe_name(shader.source_name) ||
            unsafe_name(shader.bytecode_name)) {
            continue;
        }
        if (!shader.source_name.empty()) {
            ReadBinaryFile(directory / std::filesystem::path(shader.source_name),
                           &shader.source);
        }
        if (!ReadBinaryFile(directory / std::filesystem::path(shader.bytecode_name),
                            &shader.bytecode)) {
            continue;
        }
        shaders->push_back(std::move(shader));
    }
}

bool ParseU32(const std::string& token, const char* prefix, uint32_t* value) {
    const size_t length = std::strlen(prefix);
    if (token.size() <= length || token.compare(0, length, prefix) != 0) return false;
    const char* begin = token.data() + length;
    const char* end = token.data() + token.size();
    const auto result = std::from_chars(begin, end, *value);
    return result.ec == std::errc{} && result.ptr == end;
}

bool ReadCapture(const std::filesystem::path& path, std::vector<CapturedFrame>* frames,
                 std::vector<std::string>* errors) {
    std::ifstream stream(path);
    if (!stream) return false;
    std::string line;
    while (std::getline(stream, line)) {
        if (line.rfind("capture_error=", 0) == 0) {
            errors->push_back(line);
            continue;
        }
        std::istringstream tokens(line);
        std::string token;
        CapturedFrame frame;
        bool has_frame = false;
        bool has_checksum = false;
        while (tokens >> token) {
            if (token.rfind("frame=", 0) == 0) {
                uint32_t index = 0;
                has_frame = ParseU32(token, "frame=", &index);
            } else if (!ParseU32(token, "width=", &frame.width)) {
                if (!ParseU32(token, "height=", &frame.height)) {
                    if (!ParseU32(token, "format=", &frame.format)) {
                        if (token.rfind("checksum=", 0) == 0) {
                            frame.checksum = token.substr(9);
                            has_checksum = !frame.checksum.empty();
                        }
                    }
                }
            }
        }
        if (has_frame && has_checksum) frames->push_back(frame);
    }
    return true;
}

} // namespace

AppCaptureResult RunAppCapture() {
    AppCaptureResult result;
    result.outcome = "app-capture";
    result.expected_checksum = kExpectedChecksum;

    wchar_t executable[MAX_PATH] = {};
    const DWORD executable_length = GetModuleFileNameW(nullptr, executable, MAX_PATH);
    if (executable_length == 0 || executable_length >= MAX_PATH) {
        result.outcome = "setup-failed";
        result.error = "GetModuleFileNameW failed";
        return result;
    }
    const std::filesystem::path binary_directory =
        std::filesystem::path(executable).parent_path();
    const std::filesystem::path app_source = binary_directory / L"vultra_d3d11_app.exe";
    const std::filesystem::path d3d11_proxy_source =
        binary_directory / L"vultra_d3d11_proxy.dll";
    const std::filesystem::path dxgi_proxy_source = binary_directory / L"vultra_dxgi_proxy.dll";
    const std::filesystem::path compiler_proxy_source =
        binary_directory / L"vultra_d3dcompiler_proxy.dll";
    result.app_path = platform::Utf8FromWide(app_source.wstring());
    if (!FileExists(app_source) || !FileExists(d3d11_proxy_source) ||
        !FileExists(dxgi_proxy_source) || !FileExists(compiler_proxy_source)) {
        result.outcome = "setup-failed";
        result.error = "standalone app or proxy DLL was not found next to vultra_bench";
        return result;
    }

    std::string setup_error;
    CleanupGuard cleanup_guard;
    const std::filesystem::path direct_directory = MakeTempDir(&setup_error);
    if (direct_directory.empty()) {
        result.outcome = "setup-failed";
        result.error = setup_error;
        return result;
    }
    cleanup_guard.direct = direct_directory;
    const std::filesystem::path proxy_directory = MakeTempDir(&setup_error);
    if (proxy_directory.empty()) {
        result.outcome = "setup-failed";
        result.error = setup_error;
        return result;
    }
    cleanup_guard.proxy = proxy_directory;
    result.direct_dir = platform::Utf8FromWide(direct_directory.wstring());
    result.proxy_dir = platform::Utf8FromWide(proxy_directory.wstring());

    bool copied = CopyFile(app_source, direct_directory / L"vultra_d3d11_app.exe", &setup_error) &&
                  CopyFile(app_source, proxy_directory / L"vultra_d3d11_app.exe", &setup_error) &&
                  CopyFile(d3d11_proxy_source, proxy_directory / L"d3d11.dll", &setup_error) &&
                  CopyFile(dxgi_proxy_source, proxy_directory / L"dxgi.dll", &setup_error) &&
                  CopyFile(compiler_proxy_source, proxy_directory / L"d3dcompiler_47.dll",
                           &setup_error);
    const std::filesystem::path shader_directory = proxy_directory / L"shaders";
    if (copied && !CreateDirectoryW(shader_directory.c_str(), nullptr) &&
        GetLastError() != ERROR_ALREADY_EXISTS) {
        copied = false;
        setup_error = "failed to create the shader capture directory";
    }
    if (!copied) {
        result.outcome = "setup-failed";
        result.error = setup_error;
        return result;
    }

    bool setup_failed = false;
    EnvironmentGuard capture_environment(L"VULTRA_PROXY_CAPTURE");
    EnvironmentGuard shader_environment(L"VULTRA_SHADER_CAPTURE_DIR");
    capture_environment.Clear();
    shader_environment.Clear();
    if (!RunProcess(direct_directory / L"vultra_d3d11_app.exe", direct_directory, &result,
                    &result.direct_exit_code, &setup_error)) {
        setup_failed = true;
        result.error = "direct run: " + setup_error;
    }

    const std::filesystem::path capture_path = proxy_directory / L"capture.txt";
    const std::filesystem::path reference_path = proxy_directory / L"reference.bgra";
    result.capture_path = platform::Utf8FromWide(capture_path.wstring());
    EnvironmentGuard reference_environment(L"VULTRA_PROXY_CAPTURE_RAW");
    reference_environment.Clear();
    if (result.error.empty()) {
        capture_environment.Set(capture_path.wstring());
        shader_environment.Set(shader_directory.wstring());
        reference_environment.Set(reference_path.wstring());
        if (!RunProcess(proxy_directory / L"vultra_d3d11_app.exe", proxy_directory, &result,
                        &result.proxy_exit_code, &setup_error)) {
            setup_failed = true;
            result.error = "proxy run: " + setup_error;
        }
        capture_environment.Clear();
        shader_environment.Clear();
        reference_environment.Clear();
        LoadShaders(shader_directory, &result.shaders);
    }

    std::vector<CapturedFrame> frames;
    std::vector<std::string> capture_errors;
    result.capture_file_found = FileExists(capture_path);
    if (result.capture_file_found) {
        if (!ReadCapture(capture_path, &frames, &capture_errors)) {
            result.error = "capture file could not be read";
        }
    }
    result.frames_captured = static_cast<uint32_t>(frames.size());
    result.capture_errors = static_cast<uint32_t>(capture_errors.size());
    if (!frames.empty()) {
        result.width = frames.front().width;
        result.height = frames.front().height;
        result.format = frames.front().format;
        result.first_checksum = frames.front().checksum;
        result.last_checksum = frames.back().checksum;
    }
    result.checksums_match =
        frames.size() == kExpectedFrames &&
        std::all_of(frames.begin(), frames.end(), [](const CapturedFrame& frame) {
            return frame.checksum == kExpectedChecksum &&
                   frame.width == kExpectedWidth && frame.height == kExpectedHeight &&
                   frame.format == kExpectedFormat;
        });
    if (!frames.empty() && FileExists(reference_path)) {
        std::vector<uint8_t> reference;
        if (ReadBinaryFile(reference_path, &reference) &&
            reference.size() ==
                static_cast<size_t>(frames.front().width) * frames.front().height * 4) {
            result.reference_available = true;
            result.reference_width = frames.front().width;
            result.reference_height = frames.front().height;
            result.reference_format = frames.front().format;
            result.reference_checksum = HexHashOf(reference);
            if (result.reference_checksum != frames.front().checksum) {
                result.reference_available = false;
                result.reference_checksum = "checksum-mismatch";
            } else {
                result.reference_pixels = std::move(reference);
            }
        }
    }

    std::string cleanup_error;
    std::error_code ec;
    std::filesystem::remove_all(direct_directory, ec);
    if (ec) {
        cleanup_error = "failed to remove direct temp directory";
    }
    ec.clear();
    std::filesystem::remove_all(proxy_directory, ec);
    if (ec) {
        if (!cleanup_error.empty()) cleanup_error += "; ";
        cleanup_error += "failed to remove proxy temp directory";
    }
    result.cleanup_ok = cleanup_error.empty();
    result.cleanup_error = cleanup_error;
    cleanup_guard.direct.clear();
    cleanup_guard.proxy.clear();

    result.success = result.error.empty() && result.direct_exit_code == 0 &&
                     result.proxy_exit_code == 0 && result.capture_file_found &&
                     result.capture_errors == 0 && result.checksums_match && result.cleanup_ok;
    result.outcome = setup_failed ? "setup-failed"
                                  : (result.success ? "app-capture-validated" : "failed");
    if (!result.success && result.error.empty()) {
        if (result.direct_exit_code != 0) {
            result.error = "direct run exited " + std::to_string(result.direct_exit_code);
        } else if (result.proxy_exit_code != 0) {
            result.error = "proxy run exited " + std::to_string(result.proxy_exit_code);
        } else if (!result.capture_file_found) {
            result.error = "proxy capture file was not created";
        } else if (result.capture_errors != 0) {
            result.error = "proxy capture reported an error";
        } else if (!result.checksums_match) {
            result.error = "captured frames do not match the expected count, extent or checksum";
        } else {
            result.error = "cleanup failed: " + result.cleanup_error;
        }
    }
    return result;
}

json::Value AppCaptureToJson(const AppCaptureResult& result, const std::string& build,
                             const std::string& timestamp) {
    json::Value root = json::Value::Object{};
    root.Set("tool", "vultra_translation_app_capture");
    root.Set("schema", 1);
    root.Set("build", build);
    root.Set("timestamp", timestamp);
    root.Set("success", result.success);
    root.Set("outcome", result.outcome);
    root.Set("error", result.error);
    root.Set("app_path", result.app_path);
    root.Set("direct_dir", result.direct_dir);
    root.Set("proxy_dir", result.proxy_dir);
    root.Set("capture_path", result.capture_path);
    root.Set("capture_file_found", result.capture_file_found);
    root.Set("window_on_secondary", result.window_on_secondary);
    root.Set("window_moved", result.window_moved);
    root.Set("window_x", result.window_x);
    root.Set("window_y", result.window_y);
    root.Set("window_width", result.window_width);
    root.Set("window_height", result.window_height);
    root.Set("direct_exit_code", result.direct_exit_code);
    root.Set("proxy_exit_code", result.proxy_exit_code);
    root.Set("frames_captured", result.frames_captured);
    root.Set("capture_errors", result.capture_errors);
    root.Set("shaders_captured", static_cast<uint32_t>(result.shaders.size()));
    root.Set("width", result.width);
    root.Set("height", result.height);
    root.Set("format", result.format);
    root.Set("expected_checksum", result.expected_checksum);
    root.Set("first_checksum", result.first_checksum);
    root.Set("last_checksum", result.last_checksum);
    root.Set("checksums_match", result.checksums_match);
    root.Set("reference_available", result.reference_available);
    root.Set("reference_width", result.reference_width);
    root.Set("reference_height", result.reference_height);
    root.Set("reference_format", result.reference_format);
    root.Set("reference_checksum", result.reference_checksum);
    root.Set("cleanup_ok", result.cleanup_ok);
    root.Set("cleanup_error", result.cleanup_error);
    root.Set("note",
             "Opt-in standalone-app capture probe. A separate D3D11 executable that contains "
             "no Vultra code is copied twice: once alone and once with the staged D3D11/DXGI "
             "proxies named d3d11.dll/dxgi.dll. Both copies run; the proxy copy writes one line "
             "per Present1 with the backbuffer checksum. The harness requires five 256x256 "
             "B8G8R8A8 frames with checksum 0x3e909f32e8ba2325 and clean exit codes. When the "
             "staged d3dcompiler proxy is present, it also collects the captured HLSL/DXBC "
             "shaders. No game process is involved.");
    return root;
}

} // namespace vultra::translate
