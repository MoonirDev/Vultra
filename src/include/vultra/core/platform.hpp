#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace vultra::platform {

std::string Utf8FromWide(std::wstring_view wide);
std::wstring WideFromUtf8(std::string_view utf8);
std::optional<std::string> GetEnv(std::string_view name);
void SetEnv(std::string_view name, std::string_view value);

std::string FormatWindowsError(uint32_t error_code);
std::wstring QuoteArg(const std::wstring& arg);

struct DisplayRect {
    int32_t x = 0;
    int32_t y = 0;
    uint32_t width = 0;
    uint32_t height = 0;
};

struct DisplayInfo {
    std::wstring device;
    DisplayRect bounds;
    DisplayRect work;
    bool primary = false;
};

std::vector<DisplayInfo> EnumerateDisplays();
// Returns the work area of the largest non-primary display. False when the
// machine has only a primary display.
bool SecondaryWorkArea(DisplayRect* area);

struct WindowPlacement {
    bool found = false;
    bool on_secondary = false;
    bool moved = false;
    int32_t x = 0;
    int32_t y = 0;
    uint32_t width = 0;
    uint32_t height = 0;
};

// Moves visible top-level windows owned by `process_id` or by a process whose
// image lives under `directory_prefix` into `area`. Windows already fully
// inside the area are left alone. Returns the last placement that changed.
WindowPlacement MoveProcessWindowsToSecondary(uint32_t process_id,
                                              const std::wstring& directory_prefix,
                                              const DisplayRect& area);

struct ProcessResult {
    int exit_code = -1;
    bool launched = false;
    bool timed_out = false;
    bool kill_on_close = false;
    double duration_ms = 0.0;
    std::string stdout_text;
    std::string stderr_text;
};

// Runs an application with arguments, captures stdout/stderr, and terminates it
// after timeout_ms. Must not be called on the UI thread.
ProcessResult RunProcess(const std::filesystem::path& application,
                         const std::vector<std::wstring>& arguments,
                         uint32_t timeout_ms,
                         const std::filesystem::path& working_directory = {});

bool DirectoryExists(const std::filesystem::path& path);
bool FileExists(const std::filesystem::path& path);
std::optional<std::string> ReadTextFile(const std::filesystem::path& path);
bool WriteTextFile(const std::filesystem::path& path, std::string_view content);

} // namespace vultra::platform
