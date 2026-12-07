#include "vultra/translate/game_capture.hpp"

#include "vultra/core/platform.hpp"

#include <windows.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

namespace vultra::translate {
namespace {

constexpr uint32_t kDefaultMinFrames = 10;
constexpr uint32_t kDefaultTimeoutSeconds = 30;

std::filesystem::path MakeCapturePath(std::string* error) {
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
    DeleteFileW(unique_name);
    return std::filesystem::path(unique_name);
}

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

bool FileExists(const std::filesystem::path& path) {
    std::error_code ec;
    const bool exists = std::filesystem::exists(path, ec);
    return !ec && exists;
}

struct ProxyGuard {
    std::filesystem::path d3d11;
    std::filesystem::path dxgi;
    bool d3d11_copied = false;
    bool dxgi_copied = false;
    ~ProxyGuard() {
        std::error_code ec;
        if (d3d11_copied) std::filesystem::remove(d3d11, ec);
        ec.clear();
        if (dxgi_copied) std::filesystem::remove(dxgi, ec);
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
};

struct CapturedFrame {
    std::string checksum;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t format = 0;
};

bool ParseU32(const std::string& token, const char* prefix, uint32_t* value) {
    const size_t length = std::strlen(prefix);
    if (token.size() <= length || token.compare(0, length, prefix) != 0) return false;
    const char* begin = token.data() + length;
    const char* end = token.data() + token.size();
    const auto result = std::from_chars(begin, end, *value);
    return result.ec == std::errc{} && result.ptr == end;
}

void ReadCapture(const std::filesystem::path& path, std::vector<CapturedFrame>* frames,
                 std::vector<std::string>* errors) {
    frames->clear();
    errors->clear();
    std::ifstream stream(path);
    if (!stream) return;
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
}

} // namespace

GameCaptureResult RunGameCapture(const std::string& game_exe, const std::string& game_args) {
    GameCaptureResult result;
    result.outcome = "game-capture";
    result.game_args = game_args;
    result.min_frames = kDefaultMinFrames;
    result.timeout_seconds = kDefaultTimeoutSeconds;

    const std::filesystem::path game_path = platform::WideFromUtf8(game_exe);
    result.game_path = game_exe;
    result.game_dir = platform::Utf8FromWide(game_path.parent_path().wstring());
    if (!FileExists(game_path)) {
        result.outcome = "setup-failed";
        result.error = "game executable was not found";
        return result;
    }

    wchar_t executable[MAX_PATH] = {};
    const DWORD executable_length = GetModuleFileNameW(nullptr, executable, MAX_PATH);
    if (executable_length == 0 || executable_length >= MAX_PATH) {
        result.outcome = "setup-failed";
        result.error = "GetModuleFileNameW failed";
        return result;
    }
    const std::filesystem::path binary_directory =
        std::filesystem::path(executable).parent_path();
    const std::filesystem::path d3d11_source = binary_directory / L"vultra_d3d11_proxy.dll";
    const std::filesystem::path dxgi_source = binary_directory / L"vultra_dxgi_proxy.dll";
    if (!FileExists(d3d11_source) || !FileExists(dxgi_source)) {
        result.outcome = "setup-failed";
        result.error = "proxy DLL was not found next to vultra_bench";
        return result;
    }

    const std::filesystem::path game_directory = game_path.parent_path();
    const std::filesystem::path staged_d3d11 = game_directory / L"d3d11.dll";
    const std::filesystem::path staged_dxgi = game_directory / L"dxgi.dll";
    if (FileExists(staged_d3d11) || FileExists(staged_dxgi)) {
        result.outcome = "setup-failed";
        result.error = "game directory already contains d3d11.dll or dxgi.dll; refusing to overwrite";
        return result;
    }

    std::string setup_error;
    const std::filesystem::path capture_path = MakeCapturePath(&setup_error);
    if (capture_path.empty()) {
        result.outcome = "setup-failed";
        result.error = setup_error;
        return result;
    }
    result.capture_path = platform::Utf8FromWide(capture_path.wstring());
    std::error_code remove_ec;
    std::filesystem::remove(capture_path, remove_ec);

    ProxyGuard proxies{staged_d3d11, staged_dxgi};
    if (!CopyFile(d3d11_source, staged_d3d11, &setup_error)) {
        result.outcome = "setup-failed";
        result.error = setup_error;
        return result;
    }
    proxies.d3d11_copied = true;
    if (!CopyFile(dxgi_source, staged_dxgi, &setup_error)) {
        result.outcome = "setup-failed";
        result.error = setup_error;
        return result;
    }
    proxies.dxgi_copied = true;
    result.proxies_staged = true;

    EnvironmentGuard capture_environment(L"VULTRA_PROXY_CAPTURE");
    capture_environment.Set(capture_path.wstring());

    std::wstring command_line = L"\"" + game_path.wstring() + L"\"";
    if (!game_args.empty()) {
        command_line += L" ";
        command_line += platform::WideFromUtf8(game_args);
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(game_path.c_str(), command_line.data(), nullptr, nullptr, FALSE, 0,
                        nullptr, game_directory.c_str(), &startup, &process)) {
        result.outcome = "setup-failed";
        result.error = "CreateProcessW failed (" + std::to_string(GetLastError()) + ")";
        return result;
    }
    result.process_started = true;

    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(result.timeout_seconds);
    bool process_exited = false;
    while (std::chrono::steady_clock::now() < deadline) {
        std::vector<CapturedFrame> frames;
        std::vector<std::string> errors;
        if (FileExists(capture_path)) ReadCapture(capture_path, &frames, &errors);
        if (frames.size() >= result.min_frames) break;
        if (WaitForSingleObject(process.hProcess, 0) == WAIT_OBJECT_0) {
            process_exited = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }

    if (!process_exited && WaitForSingleObject(process.hProcess, 0) == WAIT_OBJECT_0) {
        process_exited = true;
    }
    if (!process_exited) {
        TerminateProcess(process.hProcess, 1);
        WaitForSingleObject(process.hProcess, 5000);
        result.terminated = true;
    }
    DWORD exit_code = 1;
    GetExitCodeProcess(process.hProcess, &exit_code);
    result.exit_code = static_cast<int32_t>(exit_code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);

    std::vector<CapturedFrame> frames;
    std::vector<std::string> capture_errors;
    if (FileExists(capture_path)) {
        ReadCapture(capture_path, &frames, &capture_errors);
    }
    result.frames_captured = static_cast<uint32_t>(frames.size());
    result.capture_errors = static_cast<uint32_t>(capture_errors.size());
    if (!frames.empty()) {
        result.width = frames.front().width;
        result.height = frames.front().height;
        result.format = frames.front().format;
        result.first_checksum = frames.front().checksum;
        result.last_checksum = frames.back().checksum;
        std::vector<std::string> checksums;
        checksums.reserve(frames.size());
        for (const auto& frame : frames) checksums.push_back(frame.checksum);
        std::sort(checksums.begin(), checksums.end());
        checksums.erase(std::unique(checksums.begin(), checksums.end()), checksums.end());
        result.distinct_checksums = static_cast<uint32_t>(checksums.size());
    }
    const bool consistent =
        !frames.empty() &&
        std::all_of(frames.begin(), frames.end(), [&](const CapturedFrame& frame) {
            return frame.width == result.width && frame.height == result.height &&
                   frame.format == result.format;
        });

    std::string cleanup_error;
    std::error_code ec;
    if (FileExists(capture_path)) {
        std::filesystem::remove(capture_path, ec);
        if (ec) cleanup_error = "failed to remove capture file";
    }
    ec.clear();
    if (FileExists(staged_d3d11)) {
        std::filesystem::remove(staged_d3d11, ec);
        if (ec) {
            cleanup_error = "failed to remove staged d3d11.dll";
        } else {
            proxies.d3d11_copied = false;
        }
    } else {
        proxies.d3d11_copied = false;
    }
    ec.clear();
    if (FileExists(staged_dxgi)) {
        std::filesystem::remove(staged_dxgi, ec);
        if (ec) {
            if (!cleanup_error.empty()) cleanup_error += "; ";
            cleanup_error += "failed to remove staged dxgi.dll";
        } else {
            proxies.dxgi_copied = false;
        }
    } else {
        proxies.dxgi_copied = false;
    }
    result.cleanup_ok = cleanup_error.empty();
    result.cleanup_error = cleanup_error;

    result.success = result.process_started && result.proxies_staged &&
                     result.frames_captured >= result.min_frames && result.capture_errors == 0 &&
                     result.distinct_checksums >= 2 && consistent && result.width > 0 &&
                     result.height > 0 && result.format != 0 && result.cleanup_ok;
    result.outcome = result.success ? "game-capture-validated" : "failed";
    if (!result.success) {
        if (!result.process_started) {
            result.error = "game process did not start";
        } else if (!result.proxies_staged) {
            result.error = "proxies were not staged";
        } else if (result.capture_errors != 0) {
            result.error = "proxy capture reported an error";
        } else if (result.frames_captured < result.min_frames) {
            result.error = "not enough frames were captured";
        } else if (result.distinct_checksums < 2) {
            result.error = "captured frames did not change";
        } else if (!consistent) {
            result.error = "captured frames did not have a consistent extent/format";
        } else {
            result.error = "cleanup failed: " + result.cleanup_error;
        }
    }
    return result;
}

json::Value GameCaptureToJson(const GameCaptureResult& result, const std::string& build,
                              const std::string& timestamp) {
    json::Value root = json::Value::Object{};
    root.Set("tool", "vultra_translation_game_capture");
    root.Set("schema", 1);
    root.Set("build", build);
    root.Set("timestamp", timestamp);
    root.Set("success", result.success);
    root.Set("outcome", result.outcome);
    root.Set("error", result.error);
    root.Set("game_path", result.game_path);
    root.Set("game_dir", result.game_dir);
    root.Set("game_args", result.game_args);
    root.Set("capture_path", result.capture_path);
    root.Set("proxies_staged", result.proxies_staged);
    root.Set("process_started", result.process_started);
    root.Set("terminated", result.terminated);
    root.Set("exit_code", result.exit_code);
    root.Set("frames_captured", result.frames_captured);
    root.Set("distinct_checksums", result.distinct_checksums);
    root.Set("capture_errors", result.capture_errors);
    root.Set("width", result.width);
    root.Set("height", result.height);
    root.Set("format", result.format);
    root.Set("first_checksum", result.first_checksum);
    root.Set("last_checksum", result.last_checksum);
    root.Set("min_frames", result.min_frames);
    root.Set("timeout_seconds", result.timeout_seconds);
    root.Set("cleanup_ok", result.cleanup_ok);
    root.Set("cleanup_error", result.cleanup_error);
    root.Set("note",
             "Opt-in real-game capture probe. The harness stages vultra_d3d11_proxy.dll as "
             "d3d11.dll and vultra_dxgi_proxy.dll as dxgi.dll in the game directory, launches the "
             "unmodified game with the supplied arguments, waits for the proxy capture file to "
             "accumulate frames, terminates the game, removes the proxies and validates frame "
             "count, consistent extent/format, at least two distinct checksums and no capture "
             "errors. It does not bypass DRM or anti-cheat and does not compare against a "
             "reference frame.");
    return root;
}

} // namespace vultra::translate
