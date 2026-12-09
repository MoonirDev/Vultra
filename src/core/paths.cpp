#include "vultra/core/paths.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <ctime>
#include <iomanip>
#include <iterator>
#include <sstream>

#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#endif

namespace vultra::paths {
namespace {

std::filesystem::path ComputeDataDir() {
#ifdef _WIN32
    // Isolated data root for the automated launcher UI smoke test and portable
    // test runs. Normal launches leave this unset.
    wchar_t override_path[32768] = {};
    const DWORD override_length =
        GetEnvironmentVariableW(L"VULTRA_DATA_DIR", override_path,
                                static_cast<DWORD>(std::size(override_path)));
    if (override_length > 0 && override_length < std::size(override_path)) {
        std::error_code ec;
        const auto absolute = std::filesystem::absolute(override_path, ec);
        return ec ? std::filesystem::path(override_path) : absolute;
    }
    PWSTR raw = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &raw)) && raw) {
        std::filesystem::path base(raw);
        CoTaskMemFree(raw);
        return base / L"Vultra";
    }
    if (raw) CoTaskMemFree(raw);
#endif
    std::error_code ec;
    return std::filesystem::temp_directory_path(ec) / "Vultra";
}

std::filesystem::path DataDirCached() {
    static const std::filesystem::path dir = ComputeDataDir();
    return dir;
}

} // namespace

std::filesystem::path DataDir() { return DataDirCached(); }
std::filesystem::path ConfigFile() { return DataDir() / "config.json"; }
std::filesystem::path ProfilesDir() { return DataDir() / "profiles"; }
std::filesystem::path BenchmarkDir() { return DataDir() / "benchmarks"; }
std::filesystem::path CacheDir() { return DataDir() / "cache"; }
std::filesystem::path LogsDir() { return DataDir() / "logs"; }
std::filesystem::path AddonsDir() { return DataDir() / "addons"; }
std::filesystem::path RuntimeDir() { return DataDir() / "runtimes"; }

std::filesystem::path ExecutablePath() {
#ifdef _WIN32
    std::wstring buffer(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (length > 0 && length < buffer.size()) {
        buffer.resize(length);
        return std::filesystem::path(buffer);
    }
#endif
    return {};
}

std::filesystem::path ExecutableDir() {
    const auto path = ExecutablePath();
    return path.empty() ? std::filesystem::current_path() : path.parent_path();
}

std::filesystem::path BenchmarkExecutable() {
    return ExecutableDir() / "vultra_bench.exe";
}

std::filesystem::path AddonHostExecutable() {
    return ExecutableDir() / "vultra_addon_host.exe";
}

void EnsureLayout() {
    std::error_code ec;
    for (const auto& dir : {DataDir(), ProfilesDir(), BenchmarkDir(), CacheDir(), LogsDir(), AddonsDir(), RuntimeDir()}) {
        std::filesystem::create_directories(dir, ec);
    }
}

std::string TimestampForFilename() {
    const auto now = std::chrono::system_clock::now();
    const auto time = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
    localtime_s(&tm, &time);
    std::ostringstream os;
    os << std::put_time(&tm, "%Y%m%d-%H%M%S");
    return os.str();
}

std::vector<std::filesystem::path> FindReportsByPrefix(const std::filesystem::path& directory,
                                                       std::string_view prefix) {
    std::vector<std::filesystem::path> reports;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(directory, ec)) {
        if (ec) break;
        std::error_code entry_error;
        if (!entry.is_regular_file(entry_error) || entry_error) continue;
        const auto path = entry.path();
        if (path.extension() != ".json") continue;
        const auto name = path.filename().string();
        if (name.size() <= prefix.size() ||
            name.compare(0, prefix.size(), prefix.data(), prefix.size()) != 0) {
            continue;
        }
        // Report names append a timestamp. Requiring a digit after the prefix
        // keeps `bridge-host-` from also matching `bridge-host-memory-`.
        if (!std::isdigit(static_cast<unsigned char>(name[prefix.size()]))) continue;
        reports.push_back(path);
    }

    std::sort(reports.begin(), reports.end(), [](const auto& left, const auto& right) {
        std::error_code left_error;
        std::error_code right_error;
        const auto left_time = std::filesystem::last_write_time(left, left_error);
        const auto right_time = std::filesystem::last_write_time(right, right_error);
        if (!left_error && !right_error && left_time != right_time) return left_time > right_time;
        return left.filename() > right.filename();
    });
    return reports;
}

} // namespace vultra::paths
