#pragma once

#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace vultra::log {

enum class Level { Debug = 0, Info = 1, Warn = 2, Error = 3 };

void Initialize(const std::filesystem::path& log_file, Level minimum_level = Level::Info);
void Shutdown();
void Write(Level level, std::string_view category, std::string_view message);

std::string_view LevelName(Level level);
std::vector<std::string> RecentLines(size_t max_lines = 200);
std::filesystem::path CurrentLogFile();

} // namespace vultra::log
