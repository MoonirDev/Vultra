#pragma once

#include <filesystem>
#include <string>

namespace vultra::paths {

// %LOCALAPPDATA%\Vultra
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

void EnsureLayout();
std::string TimestampForFilename();

} // namespace vultra::paths
