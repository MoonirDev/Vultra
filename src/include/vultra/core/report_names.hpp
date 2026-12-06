#pragma once

#include <string_view>

namespace vultra::reports {

// Report filename prefixes are part of the launcher's report discovery
// contract. Keep them distinct so a host-bridge report is never mistaken for
// a benchmark report.
enum class Kind { GpuList, Benchmark, HostBridge };

constexpr std::string_view Prefix(Kind kind) {
    switch (kind) {
    case Kind::GpuList:
        return "gpus-";
    case Kind::HostBridge:
        return "bridge-host-";
    case Kind::Benchmark:
        break;
    }
    return "benchmark-";
}

} // namespace vultra::reports
