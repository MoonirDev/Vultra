#include "vultra/translate/game_capture.hpp"

#include "vultra/core/platform.hpp"
#include "vultra/translate/shader_manifest.hpp"

#include <windows.h>

#include <tlhelp32.h>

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
    // Do not overwrite: a file that appeared after the existence check must not
    // be replaced.
    if (!std::filesystem::copy_file(source, destination, std::filesystem::copy_options::none,
                                    ec) ||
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

bool FilesEqual(const std::filesystem::path& left, const std::filesystem::path& right) {
    std::error_code ec;
    const auto left_size = std::filesystem::file_size(left, ec);
    if (ec) return false;
    ec.clear();
    const auto right_size = std::filesystem::file_size(right, ec);
    if (ec || left_size != right_size) return false;

    std::ifstream left_stream(left, std::ios::binary);
    std::ifstream right_stream(right, std::ios::binary);
    if (!left_stream || !right_stream) return false;
    char left_buffer[4096];
    char right_buffer[4096];
    while (true) {
        left_stream.read(left_buffer, sizeof(left_buffer));
        right_stream.read(right_buffer, sizeof(right_buffer));
        const std::streamsize left_count = left_stream.gcount();
        const std::streamsize right_count = right_stream.gcount();
        if (left_count != right_count) return false;
        if (left_count == 0) break;
        if (std::memcmp(left_buffer, right_buffer, static_cast<size_t>(left_count)) != 0) {
            return false;
        }
    }
    return true;
}

struct ProxyGuard {
    std::filesystem::path d3d11;
    std::filesystem::path dxgi;
    std::filesystem::path d3d11_source;
    std::filesystem::path dxgi_source;

    void RemoveIfOurs(const std::filesystem::path& staged,
                      const std::filesystem::path& source, const char* name,
                      std::string* error) {
        if (!FileExists(staged)) return;
        if (!FilesEqual(staged, source)) {
            if (error) {
                if (!error->empty()) *error += "; ";
                *error += std::string("refusing to remove modified ") + name;
            }
            return;
        }
        std::error_code ec;
        std::filesystem::remove(staged, ec);
        if (ec) {
            if (error) {
                if (!error->empty()) *error += "; ";
                *error += std::string("failed to remove staged ") + name;
            }
        }
    }

    void RemoveAll(std::string* error) {
        RemoveIfOurs(d3d11, d3d11_source, "d3d11.dll", error);
        RemoveIfOurs(dxgi, dxgi_source, "dxgi.dll", error);
    }

    ~ProxyGuard() {
        std::string ignored;
        RemoveAll(&ignored);
    }
};

struct JobGuard {
    HANDLE job = nullptr;
    ~JobGuard() {
        if (job != nullptr) CloseHandle(job);
    }
    void Close() {
        if (job != nullptr) {
            CloseHandle(job);
            job = nullptr;
        }
    }
};

struct ProcessGuard {
    HANDLE process = nullptr;
    HANDLE thread = nullptr;
    ~ProcessGuard() {
        if (thread != nullptr) CloseHandle(thread);
        if (process != nullptr) CloseHandle(process);
    }
    void Close() {
        if (thread != nullptr) {
            CloseHandle(thread);
            thread = nullptr;
        }
        if (process != nullptr) {
            CloseHandle(process);
            process = nullptr;
        }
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
    uint32_t index = 0;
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

bool ReadCapture(const std::filesystem::path& path, std::vector<CapturedFrame>* frames,
                 std::vector<std::string>* errors) {
    frames->clear();
    errors->clear();
    std::ifstream stream(path);
    if (!stream) return false;
    std::string line;
    bool first_index = true;
    uint32_t last_index = 0;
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
                has_frame = ParseU32(token, "frame=", &frame.index);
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
        if (has_frame && has_checksum) {
            if (!first_index && frame.index <= last_index) {
                errors->push_back("capture_error=non-increasing frame index");
            }
            first_index = false;
            last_index = frame.index;
            frames->push_back(frame);
        }
    }
    return true;
}

void AppendError(std::string* target, const std::string& message) {
    if (!target->empty()) *target += "; ";
    *target += message;
}

// A game may relaunch itself through Steam or a launcher, so the process we
// started can exit while a same-executable child keeps running outside the
// job's visible tree. Terminate remaining processes for the exact executable
// path that were created after this run began.
bool TerminateMatchingGameProcesses(const std::filesystem::path& game_path,
                                    const std::filesystem::path& game_directory,
                                    const FILETIME& not_before, uint32_t* terminated,
                                    std::string* error) {
    wchar_t full_path[MAX_PATH * 4] = {};
    const DWORD full_length =
        GetFullPathNameW(game_path.c_str(), static_cast<DWORD>(std::size(full_path)), full_path,
                         nullptr);
    if (full_length == 0 || full_length >= std::size(full_path)) {
        if (error) *error = "game path could not be normalized for cleanup";
        return false;
    }
    wchar_t full_directory[MAX_PATH * 4] = {};
    const DWORD directory_length =
        GetFullPathNameW(game_directory.c_str(), static_cast<DWORD>(std::size(full_directory)),
                         full_directory, nullptr);
    if (directory_length == 0 || directory_length >= std::size(full_directory)) {
        if (error) *error = "game directory could not be normalized for cleanup";
        return false;
    }
    std::wstring directory_prefix(full_directory);
    if (!directory_prefix.empty() && directory_prefix.back() != L'\\') directory_prefix += L'\\';

    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        if (error) *error = "process snapshot failed during game cleanup";
        return false;
    }

    bool ok = true;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (entry.th32ProcessID == GetCurrentProcessId()) continue;
            HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE |
                                             SYNCHRONIZE,
                                         FALSE, entry.th32ProcessID);
            if (process == nullptr) continue;
            wchar_t image_path[MAX_PATH * 4] = {};
            DWORD image_length = static_cast<DWORD>(std::size(image_path));
            FILETIME creation{};
            FILETIME exit{};
            FILETIME kernel{};
            FILETIME user{};
            bool same_executable = false;
            bool same_directory = false;
            if (QueryFullProcessImageNameW(process, 0, image_path, &image_length) != FALSE) {
                same_executable =
                    CompareStringOrdinal(image_path, -1, full_path, -1, TRUE) == CSTR_EQUAL;
                const std::wstring image(image_path);
                same_directory = image.size() >= directory_prefix.size() &&
                                 CompareStringOrdinal(
                                     image.c_str(), static_cast<int>(directory_prefix.size()),
                                     directory_prefix.c_str(),
                                     static_cast<int>(directory_prefix.size()), TRUE) ==
                                     CSTR_EQUAL;
            }
            const bool matches =
                (same_executable || same_directory) &&
                GetProcessTimes(process, &creation, &exit, &kernel, &user) != FALSE &&
                CompareFileTime(&creation, &not_before) >= 0;
            if (matches) {
                const bool terminate_requested = TerminateProcess(process, 1) != FALSE;
                const bool stopped = WaitForSingleObject(process, 5000) == WAIT_OBJECT_0;
                if (stopped) {
                    if (terminated != nullptr && terminate_requested) ++*terminated;
                } else {
                    if (error) {
                        AppendError(error, "a game process created by this run did not stop");
                    }
                    ok = false;
                }
            }
            CloseHandle(process);
        } while (Process32NextW(snapshot, &entry));
    }
    if (GetLastError() != ERROR_NO_MORE_FILES) {
        if (error) AppendError(error, "process enumeration failed during game cleanup");
        ok = false;
    }
    CloseHandle(snapshot);
    return ok;
}

} // namespace

GameCaptureResult RunGameCapture(const std::string& game_exe, const std::string& game_args,
                                 bool require_shaders) {
    GameCaptureResult result;
    result.outcome = "game-capture";
    result.game_args = game_args;
    result.require_shaders = require_shaders;
    result.min_frames = kDefaultMinFrames;
    result.timeout_seconds = kDefaultTimeoutSeconds;
    result.cleanup_ok = true;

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
    const bool d3d11_exists = FileExists(staged_d3d11);
    const bool dxgi_exists = FileExists(staged_dxgi);
    if (d3d11_exists || dxgi_exists) {
        const bool d3d11_ours = d3d11_exists && FilesEqual(staged_d3d11, d3d11_source);
        const bool dxgi_ours = dxgi_exists && FilesEqual(staged_dxgi, dxgi_source);
        if ((d3d11_exists && !d3d11_ours) || (dxgi_exists && !dxgi_ours)) {
            result.outcome = "setup-failed";
            result.error =
                "game directory already contains d3d11.dll or dxgi.dll that was not staged by "
                "Vultra; refusing to overwrite";
            return result;
        }
        std::error_code ec;
        if (d3d11_ours) {
            std::filesystem::remove(staged_d3d11, ec);
            if (ec) {
                result.outcome = "setup-failed";
                result.error = "failed to remove a stale staged d3d11.dll";
                result.cleanup_ok = false;
                result.cleanup_error = result.error;
                return result;
            }
        }
        ec.clear();
        if (dxgi_ours) {
            std::filesystem::remove(staged_dxgi, ec);
            if (ec) {
                result.outcome = "setup-failed";
                result.error = "failed to remove a stale staged dxgi.dll";
                result.cleanup_ok = false;
                result.cleanup_error = result.error;
                return result;
            }
        }
        result.stale_proxies_removed = true;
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

    ProxyGuard proxies{staged_d3d11, staged_dxgi, d3d11_source, dxgi_source};
    const auto cleanup = [&]() {
        std::string cleanup_error;
        std::error_code ec;
        if (FileExists(capture_path)) {
            std::filesystem::remove(capture_path, ec);
            if (ec) AppendError(&cleanup_error, "failed to remove capture file");
        }
        proxies.RemoveAll(&cleanup_error);
        result.cleanup_ok = cleanup_error.empty();
        result.cleanup_error = cleanup_error;
    };
    const auto fail = [&](const std::string& message) {
        result.outcome = "setup-failed";
        result.error = message;
        cleanup();
        return result;
    };

    if (!CopyFile(d3d11_source, staged_d3d11, &setup_error)) {
        return fail(setup_error);
    }
    if (!CopyFile(dxgi_source, staged_dxgi, &setup_error)) {
        return fail(setup_error);
    }
    result.proxies_staged = true;

    EnvironmentGuard capture_environment(L"VULTRA_PROXY_CAPTURE");
    capture_environment.Set(capture_path.wstring());
    const std::filesystem::path shader_directory =
        std::filesystem::path(capture_path.wstring() + L".shaders");
    bool shader_directory_created = false;
    EnvironmentGuard dxbc_environment(L"VULTRA_DXBC_CAPTURE_DIR");
    dxbc_environment.Set(L"");
    if (require_shaders) {
        std::error_code shader_ec;
        std::filesystem::remove_all(shader_directory, shader_ec);
        shader_ec.clear();
        shader_directory_created =
            CreateDirectoryW(shader_directory.c_str(), nullptr) != FALSE ||
            GetLastError() == ERROR_ALREADY_EXISTS;
        if (shader_directory_created) {
            dxbc_environment.Set(shader_directory.wstring());
        } else {
            result.shader_capture_error = "shader capture directory could not be created";
        }
    }

    JobGuard job;
    job.job = CreateJobObjectW(nullptr, nullptr);
    if (job.job == nullptr) {
        return fail("CreateJobObjectW failed");
    }
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION job_limits{};
    job_limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(job.job, JobObjectExtendedLimitInformation, &job_limits,
                                 sizeof(job_limits))) {
        return fail("SetInformationJobObject failed");
    }

    std::wstring command_line = L"\"" + game_path.wstring() + L"\"";
    if (!game_args.empty()) {
        command_line += L" ";
        command_line += platform::WideFromUtf8(game_args);
    }
    platform::DisplayRect secondary_area;
    result.secondary_display_found = platform::SecondaryWorkArea(&secondary_area);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    if (result.secondary_display_found) {
        startup.dwFlags |= STARTF_USEPOSITION | STARTF_USESIZE;
        startup.dwX = secondary_area.x;
        startup.dwY = secondary_area.y;
        startup.dwXSize = static_cast<DWORD>(
            secondary_area.width < 1280 ? secondary_area.width : 1280);
        startup.dwYSize = static_cast<DWORD>(
            secondary_area.height < 720 ? secondary_area.height : 720);
    }
    PROCESS_INFORMATION process_info{};
    ProcessGuard process;
    FILETIME launch_time{};
    GetSystemTimeAsFileTime(&launch_time);
    if (!CreateProcessW(game_path.c_str(), command_line.data(), nullptr, nullptr, FALSE,
                        CREATE_SUSPENDED, nullptr, game_directory.c_str(), &startup,
                        &process_info)) {
        return fail("CreateProcessW failed (" + std::to_string(GetLastError()) + ")");
    }
    process.process = process_info.hProcess;
    process.thread = process_info.hThread;
    if (!AssignProcessToJobObject(job.job, process.process)) {
        const DWORD error = GetLastError();
        const bool killed = TerminateProcess(process.process, 1) != FALSE;
        bool stopped = WaitForSingleObject(process.process, 5000) == WAIT_OBJECT_0;
        if (!stopped) {
            job.Close();
            stopped = WaitForSingleObject(process.process, 5000) == WAIT_OBJECT_0;
        }
        return fail("AssignProcessToJobObject failed (" + std::to_string(error) + ")" +
                    (killed && stopped ? "" : " (process cleanup unconfirmed)"));
    }
    if (ResumeThread(process.thread) == static_cast<DWORD>(-1)) {
        const DWORD error = GetLastError();
        const bool killed = TerminateProcess(process.process, 1) != FALSE;
        bool stopped = WaitForSingleObject(process.process, 5000) == WAIT_OBJECT_0;
        if (!stopped) {
            job.Close();
            stopped = WaitForSingleObject(process.process, 5000) == WAIT_OBJECT_0;
        }
        return fail("ResumeThread failed (" + std::to_string(error) + ")" +
                    (killed && stopped ? "" : " (process cleanup unconfirmed)"));
    }
    result.process_started = true;

    const std::wstring game_directory_prefix = game_directory.wstring();

    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(result.timeout_seconds);
    bool process_exited = false;
    while (std::chrono::steady_clock::now() < deadline) {
        if (result.secondary_display_found) {
            const platform::WindowPlacement placement = platform::MoveProcessWindowsToSecondary(
                process_info.dwProcessId, game_directory_prefix, secondary_area);
            if (placement.found) {
                const bool sane = placement.x >= -10000 && placement.x <= 30000 &&
                                  placement.y >= -10000 && placement.y <= 30000;
                result.game_window_on_secondary = placement.on_secondary && sane;
                result.game_window_moved = placement.moved && sane;
                result.game_window_x = placement.x;
                result.game_window_y = placement.y;
                result.game_window_width = placement.width;
                result.game_window_height = placement.height;
            }
        }
        std::vector<CapturedFrame> frames;
        std::vector<std::string> errors;
        if (FileExists(capture_path)) {
            ReadCapture(capture_path, &frames, &errors);
        }
        if (frames.size() >= result.min_frames) {
            result.capture_end_reason = "frame-threshold";
            break;
        }
        if (!errors.empty()) {
            result.capture_end_reason = "capture-error";
            break;
        }
        if (WaitForSingleObject(process.process, 0) == WAIT_OBJECT_0) {
            process_exited = true;
            result.capture_end_reason = "process-exit";
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    if (result.capture_end_reason.empty()) result.capture_end_reason = "timeout";

    bool termination_error = false;
    if (!process_exited && WaitForSingleObject(process.process, 0) == WAIT_OBJECT_0) {
        process_exited = true;
    }
    if (!process_exited) {
        bool terminate_requested = false;
        bool job_kill_requested = false;
        if (TerminateProcess(process.process, 1)) {
            terminate_requested = true;
        }
        bool stopped = WaitForSingleObject(process.process, 5000) == WAIT_OBJECT_0;
        if (!stopped) {
            // Kill-on-close is the final backstop.
            job.Close();
            job_kill_requested = true;
            stopped = WaitForSingleObject(process.process, 5000) == WAIT_OBJECT_0;
        }
        if (stopped) {
            process_exited = true;
            // terminated is only true after the wait confirmed the exit.
            result.terminated = terminate_requested || job_kill_requested;
            termination_error = false;
        } else {
            termination_error = true;
        }
    }
    result.process_exited = process_exited;
    if (process_exited) {
        DWORD exit_code = 1;
        if (GetExitCodeProcess(process.process, &exit_code)) {
            result.exit_code = static_cast<int32_t>(exit_code);
        }
    }
    process.Close();

    std::string residual_game_error;
    bool residual_game_cleanup_ok = true;
    uint32_t residual_game_terminated = 0;
    // A launcher/Steam relaunch can appear several seconds after the original
    // process exits, especially when the direct launch is refused. If the run
    // produced no capture or shader output, keep sweeping for five seconds.
    const bool produced_output =
        FileExists(capture_path) || FileExists(shader_directory / L"manifest.txt");
    const int sweep_attempts = produced_output ? 2 : 10;
    for (int attempt = 0; attempt < sweep_attempts; ++attempt) {
        if (!TerminateMatchingGameProcesses(game_path, game_directory, launch_time,
                                            &residual_game_terminated, &residual_game_error)) {
            residual_game_cleanup_ok = false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }

    std::vector<CapturedFrame> frames;
    std::vector<std::string> capture_errors;
    result.capture_file_found = FileExists(capture_path);
    bool capture_read_ok = true;
    if (result.capture_file_found) {
        capture_read_ok = ReadCapture(capture_path, &frames, &capture_errors);
    }
    if (!capture_read_ok) AppendError(&result.error, "capture file could not be read");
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

    bool shader_cleanup_failed = false;
    if (require_shaders && shader_directory_created) {
        const ShaderInventory inventory = ReadShaderInventory(shader_directory);
        result.shader_inventory_complete = inventory.complete;
        result.shaders_captured = inventory.entries;
        result.vs_shaders = inventory.vs;
        result.ps_shaders = inventory.ps;
        result.cs_shaders = inventory.cs;
        result.gs_shaders = inventory.gs;
        result.hs_shaders = inventory.hs;
        result.ds_shaders = inventory.ds;
        result.shader_bytes = inventory.bytes;
        result.distinct_shader_bytes = inventory.distinct_bytes;
        result.distinct_shader_hashes = inventory.distinct_hashes;
        result.shader_inventory_checksum = inventory.checksum;
        result.invalid_shader_entries = inventory.invalid_entries;
        result.shader_capture_error = inventory.error;
        result.shader_capture_ok = inventory.complete && inventory.vs > 0 && inventory.ps > 0;
        if (!result.shader_capture_ok && result.shader_capture_error.empty()) {
            result.shader_capture_error = "no valid vertex/pixel shaders were captured";
        }
        std::error_code ec;
        for (int attempt = 0; attempt < 5; ++attempt) {
            ec.clear();
            std::filesystem::remove_all(shader_directory, ec);
            if (!ec) break;
            Sleep(100);
        }
        shader_cleanup_failed = ec != std::error_code{};
    }

    cleanup();
    result.relaunched_processes_terminated = residual_game_terminated;
    if (!residual_game_cleanup_ok) {
        AppendError(&result.cleanup_error, residual_game_error);
        result.cleanup_ok = false;
    }
    if (shader_cleanup_failed) {
        AppendError(&result.cleanup_error, "failed to remove shader capture directory");
        result.cleanup_ok = false;
    }
    const bool valid_extent = result.width > 0 && result.height > 0 && result.format != 0;
    const bool frame_capture_ok =
        result.process_started && result.process_exited && result.proxies_staged &&
        result.frames_captured >= result.min_frames && result.capture_errors == 0 &&
        result.distinct_checksums >= 2 && consistent && valid_extent && !termination_error;
    result.frame_capture_ok = frame_capture_ok;
    result.success = result.process_started && result.process_exited && result.proxies_staged &&
                     !termination_error && result.cleanup_ok &&
                     (require_shaders ? result.shader_capture_ok : frame_capture_ok);
    result.outcome = result.success
                         ? (require_shaders ? "game-shaders-extracted" : "game-capture-validated")
                         : "failed";
    if (!result.success && result.error.empty()) {
        if (!result.process_started) {
            result.error = "game process did not start";
        } else if (!result.process_exited) {
            result.error = "game process could not be confirmed exited";
        } else if (termination_error) {
            result.error = "game termination failed";
        } else if (!result.proxies_staged) {
            result.error = "proxies were not staged";
        } else if (!result.cleanup_ok) {
            result.error = "cleanup failed: " + result.cleanup_error;
        } else if (require_shaders) {
            result.error = result.shader_capture_error.empty()
                               ? "no valid vertex/pixel shaders were captured"
                               : result.shader_capture_error;
        } else if (!result.capture_file_found) {
            result.error = "proxy capture file was not created";
        } else if (result.capture_errors != 0) {
            result.error = "proxy capture reported an error";
        } else if (result.frames_captured < result.min_frames) {
            result.error = "not enough frames were captured";
        } else if (result.distinct_checksums < 2) {
            result.error = "captured frames did not change";
        } else if (!consistent || !valid_extent) {
            result.error = "captured frames did not have a consistent non-zero extent/format";
        } else {
            result.error = "real-game capture failed";
        }
    }
    return result;
}

json::Value GameCaptureToJson(const GameCaptureResult& result, const std::string& build,
                              const std::string& timestamp) {
    json::Value root = json::Value::Object{};
    root.Set("tool", result.require_shaders ? "vultra_translation_game_shaders"
                                            : "vultra_translation_game_capture");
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
    root.Set("require_shaders", result.require_shaders);
    root.Set("proxies_staged", result.proxies_staged);
    root.Set("stale_proxies_removed", result.stale_proxies_removed);
    root.Set("process_started", result.process_started);
    root.Set("process_exited", result.process_exited);
    root.Set("terminated", result.terminated);
    root.Set("exit_code", result.exit_code);
    root.Set("capture_file_found", result.capture_file_found);
    root.Set("frames_captured", result.frames_captured);
    root.Set("distinct_checksums", result.distinct_checksums);
    root.Set("capture_errors", result.capture_errors);
    root.Set("capture_end_reason", result.capture_end_reason);
    root.Set("secondary_display_found", result.secondary_display_found);
    root.Set("game_window_on_secondary", result.game_window_on_secondary);
    root.Set("game_window_moved", result.game_window_moved);
    root.Set("game_window_x", result.game_window_x);
    root.Set("game_window_y", result.game_window_y);
    root.Set("game_window_width", result.game_window_width);
    root.Set("game_window_height", result.game_window_height);
    root.Set("relaunched_processes_terminated", result.relaunched_processes_terminated);
    root.Set("frame_capture_ok", result.frame_capture_ok);
    root.Set("shader_capture_ok", result.shader_capture_ok);
    root.Set("shaders_captured", result.shaders_captured);
    root.Set("vs_shaders", result.vs_shaders);
    root.Set("ps_shaders", result.ps_shaders);
    root.Set("cs_shaders", result.cs_shaders);
    root.Set("gs_shaders", result.gs_shaders);
    root.Set("hs_shaders", result.hs_shaders);
    root.Set("ds_shaders", result.ds_shaders);
    root.Set("shader_bytes", result.shader_bytes);
    root.Set("distinct_shader_bytes", result.distinct_shader_bytes);
    root.Set("distinct_shader_hashes", result.distinct_shader_hashes);
    root.Set("shader_inventory_checksum", json::HexU64(result.shader_inventory_checksum));
    root.Set("shader_inventory_complete", result.shader_inventory_complete);
    root.Set("invalid_shader_entries", result.invalid_shader_entries);
    root.Set("shader_capture_error", result.shader_capture_error);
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
             "unmodified game executable with the supplied arguments under a kill-on-close job "
             "object, waits for the proxy capture file to accumulate frames, terminates the "
             "game, removes the proxies and validates frame count, consistent extent/format, at "
             "least two distinct checksums and no capture errors. In shader mode, successful "
             "Create*Shader bytecode is inventoried and every manifest entry is checked against "
             "its file size/hash; frame capture is optional and reported by frame_capture_ok. "
             "The bytecode is not decompiled, translated or rendered. Stale proxies from a "
             "previous interrupted run are removed only when they match the current proxy "
             "binaries. It does not bypass DRM or anti-cheat and does not compare against a "
             "reference frame.");
    return root;
}

} // namespace vultra::translate
