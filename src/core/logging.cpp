#include "vultra/core/logging.hpp"

#include <chrono>
#include <cstdio>
#include <deque>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#endif

namespace vultra::log {
namespace {

struct State {
    std::mutex mutex;
    std::ofstream file;
    Level minimum = Level::Info;
    std::filesystem::path path;
    std::deque<std::string> recent;
};

State& GetState() {
    static State state;
    return state;
}

std::string Timestamp() {
    const auto now = std::chrono::system_clock::now();
    const auto time = std::chrono::system_clock::to_time_t(now);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()) % 1000;
    std::tm tm{};
    localtime_s(&tm, &time);
    std::ostringstream os;
    os << std::put_time(&tm, "%Y-%m-%d %H:%M:%S") << '.' << std::setfill('0') << std::setw(3) << ms.count();
    return os.str();
}

} // namespace

void Initialize(const std::filesystem::path& log_file, Level minimum_level) {
    auto& state = GetState();
    std::lock_guard lock(state.mutex);
    state.minimum = minimum_level;
    state.path = log_file;
    state.file.close();
    if (!log_file.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(log_file.parent_path(), ec);
        state.file.open(log_file, std::ios::out | std::ios::trunc);
    }
}

void Shutdown() {
    auto& state = GetState();
    std::lock_guard lock(state.mutex);
    state.file.flush();
    state.file.close();
}

std::string_view LevelName(Level level) {
    switch (level) {
    case Level::Debug: return "DEBUG";
    case Level::Info: return "INFO";
    case Level::Warn: return "WARN";
    case Level::Error: return "ERROR";
    }
    return "?";
}

void Write(Level level, std::string_view category, std::string_view message) {
    auto& state = GetState();
    std::lock_guard lock(state.mutex);
    if (static_cast<int>(level) < static_cast<int>(state.minimum)) return;

    std::string line = Timestamp();
    line += " [";
    line += LevelName(level);
    line += "] [";
    line += category;
    line += "] ";
    line += message;

    if (state.file.is_open()) {
        state.file << line << '\n';
        state.file.flush();
    }
#ifdef _WIN32
    OutputDebugStringA(line.c_str());
    OutputDebugStringA("\n");
#endif
    state.recent.emplace_back(line);
    while (state.recent.size() > 400) state.recent.pop_front();
}

std::vector<std::string> RecentLines(size_t max_lines) {
    auto& state = GetState();
    std::lock_guard lock(state.mutex);
    std::vector<std::string> result;
    const size_t count = max_lines == 0 ? state.recent.size() : std::min(max_lines, state.recent.size());
    result.reserve(count);
    const auto start = state.recent.end() - static_cast<std::ptrdiff_t>(count);
    result.assign(start, state.recent.end());
    return result;
}

std::filesystem::path CurrentLogFile() {
    auto& state = GetState();
    std::lock_guard lock(state.mutex);
    return state.path;
}

} // namespace vultra::log
