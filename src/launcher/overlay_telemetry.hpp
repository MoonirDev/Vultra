#pragma once

#include "launcher/overlay_metrics.hpp"

#include <cstdint>

namespace vultra::launcher {

// Samples only standard Windows counters. No vendor SDKs, driver hooks or
// process injection are used; unavailable fields stay marked invalid.
class SystemTelemetrySampler {
public:
    SystemMetrics Sample();

private:
    bool has_previous_ = false;
    uint64_t previous_idle_ = 0;
    uint64_t previous_kernel_ = 0;
    uint64_t previous_user_ = 0;
};

} // namespace vultra::launcher
