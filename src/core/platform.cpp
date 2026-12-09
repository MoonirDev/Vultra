#include "vultra/core/platform.hpp"
#include "vultra/core/logging.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#endif

namespace vultra::platform {

std::string Utf8FromWide(std::wstring_view wide) {
    if (wide.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
                                         nullptr, 0, nullptr, nullptr);
    if (size <= 0) return {};
    std::string result(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
                        result.data(), size, nullptr, nullptr);
    return result;
}

std::wstring WideFromUtf8(std::string_view utf8) {
    if (utf8.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (size <= 0) return {};
    std::wstring result(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), result.data(), size);
    return result;
}

std::optional<std::string> GetEnv(std::string_view name) {
#ifdef _WIN32
    const std::wstring wide_name = WideFromUtf8(name);
    DWORD size = GetEnvironmentVariableW(wide_name.c_str(), nullptr, 0);
    if (size == 0) return std::nullopt;
    std::wstring buffer(size, L'\0');
    const DWORD written = GetEnvironmentVariableW(wide_name.c_str(), buffer.data(), size);
    if (written == 0 || written >= size) return std::nullopt;
    buffer.resize(written);
    return Utf8FromWide(buffer);
#else
    const std::string key(name);
    const char* value = std::getenv(key.c_str());
    if (!value) return std::nullopt;
    return std::string(value);
#endif
}

void SetEnv(std::string_view name, std::string_view value) {
#ifdef _WIN32
    SetEnvironmentVariableW(WideFromUtf8(name).c_str(), WideFromUtf8(value).c_str());
#else
    setenv(std::string(name).c_str(), std::string(value).c_str(), 1);
#endif
}

#ifdef _WIN32
namespace {
BOOL CALLBACK CollectMonitorProc(HMONITOR monitor, HDC, LPRECT, LPARAM context) {
    auto* displays = reinterpret_cast<std::vector<DisplayInfo>*>(context);
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info)) return TRUE;
    DisplayInfo display;
    display.device = info.szDevice;
    display.primary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;
    display.bounds = {info.rcMonitor.left, info.rcMonitor.top,
                      static_cast<uint32_t>(info.rcMonitor.right - info.rcMonitor.left),
                      static_cast<uint32_t>(info.rcMonitor.bottom - info.rcMonitor.top)};
    display.work = {info.rcWork.left, info.rcWork.top,
                    static_cast<uint32_t>(info.rcWork.right - info.rcWork.left),
                    static_cast<uint32_t>(info.rcWork.bottom - info.rcWork.top)};
    displays->push_back(std::move(display));
    return TRUE;
}
} // namespace
#endif

std::vector<DisplayInfo> EnumerateDisplays() {
    std::vector<DisplayInfo> displays;
#ifdef _WIN32
    EnumDisplayMonitors(nullptr, nullptr, CollectMonitorProc,
                        reinterpret_cast<LPARAM>(&displays));
#endif
    return displays;
}

bool SecondaryWorkArea(DisplayRect* area) {
    const auto displays = EnumerateDisplays();
    const DisplayInfo* best = nullptr;
    for (const auto& display : displays) {
        if (display.primary) continue;
        const uint64_t candidate_area =
            static_cast<uint64_t>(display.work.width) * display.work.height;
        const uint64_t best_area =
            best == nullptr ? 0 : static_cast<uint64_t>(best->work.width) * best->work.height;
        if (best == nullptr || candidate_area > best_area) best = &display;
    }
    if (best == nullptr) return false;
    if (area != nullptr) *area = best->work;
    return true;
}

#ifdef _WIN32
namespace {
struct WindowMoveContext {
    uint32_t process_id = 0;
    std::wstring directory_prefix;
    DisplayRect area;
    uint64_t best_area = 0;
    WindowPlacement placement;
};

bool ImageLivesInDirectory(uint32_t process_id, const std::wstring& prefix) {
    if (prefix.empty()) return false;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process_id);
    if (process == nullptr) return false;
    wchar_t image[MAX_PATH * 4] = {};
    DWORD length = static_cast<DWORD>(sizeof(image) / sizeof(image[0]));
    const bool ok = QueryFullProcessImageNameW(process, 0, image, &length) != FALSE;
    CloseHandle(process);
    if (!ok) return false;
    const std::wstring image_path(image, length);
    return image_path.size() >= prefix.size() &&
           CompareStringOrdinal(image_path.c_str(), static_cast<int>(prefix.size()), prefix.c_str(),
                                static_cast<int>(prefix.size()), TRUE) == CSTR_EQUAL;
}

BOOL CALLBACK MoveProcessWindowProc(HWND window, LPARAM context_pointer) {
    auto* context = reinterpret_cast<WindowMoveContext*>(context_pointer);
    if (!IsWindowVisible(window)) return TRUE;
    if ((GetWindowLongW(window, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) != 0) return TRUE;
    if (GetWindowTextLengthW(window) == 0) return TRUE;

    DWORD process_id = 0;
    GetWindowThreadProcessId(window, &process_id);
    if (process_id != context->process_id &&
        !ImageLivesInDirectory(process_id, context->directory_prefix)) {
        return TRUE;
    }

    RECT rect{};
    if (!GetWindowRect(window, &rect)) return TRUE;
    const uint32_t width = static_cast<uint32_t>(rect.right - rect.left);
    const uint32_t height = static_cast<uint32_t>(rect.bottom - rect.top);
    if (width < 200 || height < 150) return TRUE;
    // Ignore hidden/sentinel windows whose coordinates are not on the virtual
    // desktop (Unity and launchers sometimes leave these behind).
    if (rect.left < -10000 || rect.top < -10000 || rect.right > 30000 || rect.bottom > 30000) {
        return TRUE;
    }

    const uint64_t area_size = static_cast<uint64_t>(width) * height;
    if (area_size < context->best_area) return TRUE;

    const int32_t area_right = context->area.x + static_cast<int32_t>(context->area.width);
    const int32_t area_bottom = context->area.y + static_cast<int32_t>(context->area.height);
    context->best_area = area_size;
    context->placement.found = true;
    context->placement.x = rect.left;
    context->placement.y = rect.top;
    context->placement.width = width;
    context->placement.height = height;
    const bool fully_inside = rect.left >= context->area.x && rect.top >= context->area.y &&
                              rect.right <= area_right && rect.bottom <= area_bottom;
    if (fully_inside) {
        context->placement.on_secondary = true;
        context->placement.moved = false;
        return TRUE;
    }

    if (IsIconic(window)) ShowWindow(window, SW_RESTORE);
    // Preserve the game's own extent so moving it does not invalidate the
    // capture's consistent-extent check. It may overflow a smaller monitor, but
    // the window remains on the requested display.
    const int32_t x = context->area.x + static_cast<int32_t>((context->area.width - width) / 2);
    const int32_t y = context->area.y + static_cast<int32_t>((context->area.height - height) / 2);
    if (SetWindowPos(window, HWND_TOP, x, y, static_cast<int>(width), static_cast<int>(height),
                     SWP_NOACTIVATE | SWP_SHOWWINDOW)) {
        context->placement.moved = true;
        context->placement.on_secondary = true;
        context->placement.x = x;
        context->placement.y = y;
        context->placement.width = width;
        context->placement.height = height;
    }
    return TRUE;
}
} // namespace
#endif

WindowPlacement MoveProcessWindowsToSecondary(uint32_t process_id,
                                              const std::wstring& directory_prefix,
                                              const DisplayRect& area) {
#ifdef _WIN32
    std::wstring prefix = directory_prefix;
    if (!prefix.empty() && prefix.back() != L'\\') prefix += L'\\';
    WindowMoveContext context{process_id, prefix, area, {}};
    EnumWindows(MoveProcessWindowProc, reinterpret_cast<LPARAM>(&context));
    return context.placement;
#else
    (void)process_id;
    (void)directory_prefix;
    (void)area;
    return {};
#endif
}

std::string FormatWindowsError(uint32_t error_code) {
#ifdef _WIN32
    wchar_t* buffer = nullptr;
    const DWORD length = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, error_code, 0, reinterpret_cast<wchar_t*>(&buffer), 0, nullptr);
    if (length == 0 || !buffer) {
        return "Windows error " + std::to_string(error_code);
    }
    std::wstring text(buffer, length);
    LocalFree(buffer);
    while (!text.empty() && (text.back() == L'\r' || text.back() == L'\n' || text.back() == L' ')) {
        text.pop_back();
    }
    return Utf8FromWide(text) + " (0x" + [&] {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%08x", error_code);
        return std::string(buf);
    }() + ")";
#else
    return "error " + std::to_string(error_code);
#endif
}

std::wstring QuoteArg(const std::wstring& arg) {
    if (arg.empty()) return L"\"\"";
    bool needs_quotes = false;
    for (const wchar_t c : arg) {
        if (c == L' ' || c == L'\t' || c == L'"' || c == L'\n' || c == L'\v') {
            needs_quotes = true;
            break;
        }
    }
    if (!needs_quotes) return arg;

    std::wstring result = L"\"";
    size_t backslashes = 0;
    for (const wchar_t c : arg) {
        if (c == L'\\') {
            ++backslashes;
        } else if (c == L'"') {
            result.append(backslashes * 2 + 1, L'\\');
            result.push_back(L'"');
            backslashes = 0;
        } else {
            result.append(backslashes, L'\\');
            backslashes = 0;
            result.push_back(c);
        }
    }
    result.append(backslashes * 2, L'\\');
    result.push_back(L'"');
    return result;
}

#ifdef _WIN32

ProcessResult RunProcess(const std::filesystem::path& application,
                         const std::vector<std::wstring>& arguments,
                         uint32_t timeout_ms,
                         const std::filesystem::path& working_directory) {
    ProcessResult result;
    const auto start_time = std::chrono::steady_clock::now();

    SECURITY_ATTRIBUTES attributes{};
    attributes.nLength = sizeof(attributes);
    attributes.bInheritHandle = TRUE;

    HANDLE stdout_read = nullptr;
    HANDLE stdout_write = nullptr;
    HANDLE stderr_read = nullptr;
    HANDLE stderr_write = nullptr;
    if (!CreatePipe(&stdout_read, &stdout_write, &attributes, 0)) {
        log::Write(log::Level::Error, "process", "CreatePipe failed: " + FormatWindowsError(GetLastError()));
        return result;
    }
    if (!CreatePipe(&stderr_read, &stderr_write, &attributes, 0)) {
        const DWORD error = GetLastError();
        CloseHandle(stdout_read);
        CloseHandle(stdout_write);
        log::Write(log::Level::Error, "process", "CreatePipe failed: " + FormatWindowsError(error));
        return result;
    }
    SetHandleInformation(stdout_read, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(stderr_read, HANDLE_FLAG_INHERIT, 0);

    std::wstring command_line = QuoteArg(application.wstring());
    for (const auto& argument : arguments) {
        command_line.push_back(L' ');
        command_line += QuoteArg(argument);
    }

    // Create the kill-on-close job before the process. The child is created
    // suspended so it cannot run before it has been attached; if job setup or
    // assignment fails, it is still resumed without a job and the flag is
    // reported.
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits))) {
            log::Write(log::Level::Warn, "process",
                       "could not configure kill-on-close job: " + FormatWindowsError(GetLastError()));
            CloseHandle(job);
            job = nullptr;
        }
    } else {
        log::Write(log::Level::Warn, "process",
                   "could not create kill-on-close job: " + FormatWindowsError(GetLastError()));
    }

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_HIDE;
    startup.hStdOutput = stdout_write;
    startup.hStdError = stderr_write;
    startup.hStdInput = nullptr;

    PROCESS_INFORMATION process{};
    const std::wstring cwd = working_directory.empty() ? std::wstring() : working_directory.wstring();
    const DWORD creation_flags = CREATE_NO_WINDOW | (job ? CREATE_SUSPENDED : 0);
    const BOOL created = CreateProcessW(
        application.c_str(),
        command_line.data(),
        nullptr,
        nullptr,
        TRUE,
        creation_flags,
        nullptr,
        cwd.empty() ? nullptr : cwd.c_str(),
        &startup,
        &process);

    // Parent no longer needs the write ends; the child owns them now.
    CloseHandle(stdout_write);
    CloseHandle(stderr_write);

    if (!created) {
        const DWORD error = GetLastError();
        log::Write(log::Level::Error, "process",
                   "CreateProcess failed for " + Utf8FromWide(application.wstring()) + ": " + FormatWindowsError(error));
        CloseHandle(stdout_read);
        CloseHandle(stderr_read);
        if (job) CloseHandle(job);
        return result;
    }

    if (job) {
        if (AssignProcessToJobObject(job, process.hProcess)) {
            result.kill_on_close = true;
        } else {
            log::Write(log::Level::Warn, "process",
                       "could not attach child to kill-on-close job: " + FormatWindowsError(GetLastError()));
            CloseHandle(job);
            job = nullptr;
        }
    }
    if ((creation_flags & CREATE_SUSPENDED) != 0) {
        if (ResumeThread(process.hThread) == static_cast<DWORD>(-1)) {
            log::Write(log::Level::Error, "process",
                       "ResumeThread failed: " + FormatWindowsError(GetLastError()));
            TerminateProcess(process.hProcess, 1);
        }
    }

    result.launched = true;

    std::string stdout_text;
    std::string stderr_text;
    std::thread stdout_thread([&] {
        char buffer[4096];
        DWORD read = 0;
        while (ReadFile(stdout_read, buffer, sizeof(buffer), &read, nullptr) && read > 0) {
            stdout_text.append(buffer, read);
        }
    });
    std::thread stderr_thread([&] {
        char buffer[4096];
        DWORD read = 0;
        while (ReadFile(stderr_read, buffer, sizeof(buffer), &read, nullptr) && read > 0) {
            stderr_text.append(buffer, read);
        }
    });

    const DWORD wait = WaitForSingleObject(process.hProcess, timeout_ms);
    if (wait == WAIT_TIMEOUT) {
        result.timed_out = true;
        TerminateProcess(process.hProcess, 1);
        WaitForSingleObject(process.hProcess, 5000);
    }

    DWORD exit_code = 1;
    GetExitCodeProcess(process.hProcess, &exit_code);
    result.exit_code = static_cast<int>(exit_code);

    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    // Closing read handles ends the reader threads if the child leaked handles.
    CloseHandle(stdout_read);
    CloseHandle(stderr_read);
    stdout_thread.join();
    stderr_thread.join();
    if (job) CloseHandle(job);

    result.stdout_text = std::move(stdout_text);
    result.stderr_text = std::move(stderr_text);
    result.duration_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start_time).count();
    return result;
}

#else

ProcessResult RunProcess(const std::filesystem::path&,
                         const std::vector<std::wstring>&,
                         uint32_t,
                         const std::filesystem::path&) {
    return {};
}

#endif

bool DirectoryExists(const std::filesystem::path& path) {
    std::error_code ec;
    return std::filesystem::is_directory(path, ec);
}

bool FileExists(const std::filesystem::path& path) {
    std::error_code ec;
    return std::filesystem::is_regular_file(path, ec);
}

std::optional<std::string> ReadTextFile(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return std::nullopt;
    std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (!file.good() && !file.eof()) return std::nullopt;
    return content;
}

bool WriteTextFile(const std::filesystem::path& path, std::string_view content) {
    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) return false;
    file.write(content.data(), static_cast<std::streamsize>(content.size()));
    file.flush();
    return file.good();
}

} // namespace vultra::platform
