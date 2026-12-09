#include "launcher/overlay_telemetry.hpp"

#include <windows.h>

namespace vultra::launcher {
namespace {

uint64_t FileTimeTicks(const FILETIME& time) {
    ULARGE_INTEGER value{};
    value.LowPart = time.dwLowDateTime;
    value.HighPart = time.dwHighDateTime;
    return value.QuadPart;
}

} // namespace

SystemMetrics SystemTelemetrySampler::Sample() {
    SystemMetrics metrics;

    FILETIME idle{};
    FILETIME kernel{};
    FILETIME user{};
    if (GetSystemTimes(&idle, &kernel, &user) != FALSE) {
        const uint64_t idle_ticks = FileTimeTicks(idle);
        const uint64_t kernel_ticks = FileTimeTicks(kernel);
        const uint64_t user_ticks = FileTimeTicks(user);
        if (has_previous_ && kernel_ticks >= previous_kernel_ && user_ticks >= previous_user_ &&
            idle_ticks >= previous_idle_) {
            const uint64_t kernel_delta = kernel_ticks - previous_kernel_;
            const uint64_t user_delta = user_ticks - previous_user_;
            const uint64_t idle_delta = idle_ticks - previous_idle_;
            const uint64_t total_delta = kernel_delta + user_delta;
            const uint64_t busy_delta = total_delta > idle_delta ? total_delta - idle_delta : 0;
            metrics.cpu_percent = CpuPercentFromDeltas(busy_delta, total_delta);
            metrics.cpu_valid = total_delta > 0;
        }
        previous_idle_ = idle_ticks;
        previous_kernel_ = kernel_ticks;
        previous_user_ = user_ticks;
        has_previous_ = true;
    }

    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof(memory);
    if (GlobalMemoryStatusEx(&memory) != FALSE) {
        metrics.system_total_bytes = memory.ullTotalPhys;
        metrics.system_available_bytes = memory.ullAvailPhys;
        metrics.memory_valid = memory.ullTotalPhys > 0;
    }
    return metrics;
}

} // namespace vultra::launcher
