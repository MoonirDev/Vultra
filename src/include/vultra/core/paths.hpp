#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace vultra::paths {

// %LOCALAPPDATA%\Vultra. VULTRA_DATA_DIR overrides the root for isolated test
// runs; it must be set before the first paths call in the process.
std::filesystem::path DataDir();
std::filesystem::path ConfigFile();
std::filesystem::path ProfilesDir();
std::filesystem::path BenchmarkDir();
std::filesystem::path CacheDir();
std::filesystem::path LogsDir();
std::filesystem::path AddonsDir();
std::filesystem::path RuntimeDir();

std::filesystem::path ExecutablePath();
std::filesystem::path ExecutableDir();
std::filesystem::path BenchmarkExecutable();
std::filesystem::path AddonHostExecutable();

void EnsureLayout();
std::string TimestampForFilename();

// Returns regular .json report files whose filename starts with `prefix`
// followed by a digit (the timestamp), newest first. Missing directories and
// unreadable entries are ignored.
std::vector<std::filesystem::path> FindReportsByPrefix(const std::filesystem::path& directory,
                                                       std::string_view prefix);

} // namespace vultra::paths
