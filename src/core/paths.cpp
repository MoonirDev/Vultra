#include "vultra/core/paths.hpp"

#include <chrono>
#include <ctime>
#include <iomanip>
#include <sstream>

#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#endif

namespace vultra::paths {
namespace {

std::filesystem::path ComputeDataDir() {
#ifdef _WIN32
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

} // namespace vultra::paths
