#pragma once

#include "vultra/core/json.hpp"

#include <cstdint>
#include <string>

namespace vultra::translate {

struct DeviceCreationProbe {
    bool loaded = false;
    std::string source_path;
    std::string module_path;
    std::string real_dll_path;
    bool entry_resolved = false;
    int32_t hresult = 0;
    bool success = false;
    std::string driver_type_requested;
    int32_t feature_level = 0;
    bool device_created = false;
    bool context_created = false;
};

struct PassthroughProbeResult {
    bool success = false;
    std::string outcome;
    std::string error;
    DeviceCreationProbe direct;
    DeviceCreationProbe proxy;
    bool entry_points_differ = false;
    bool proxy_forwarded_to_system32 = false;
    bool match = false;
    bool cleanup_ok = false;
    std::string cleanup_error;
};

// Opt-in pass-through probe. It copies the Vultra proxy DLL to a uniquely named
// temporary directory under the name d3d11.dll, loads it explicitly, and
// creates a D3D11 device through it. The proxy forwards to System32\d3d11.dll.
// System32 is not modified, no process is injected and no game is involved.
PassthroughProbeResult RunPassthroughProbe();

json::Value PassthroughProbeToJson(const PassthroughProbeResult& result, const std::string& build,
                                   const std::string& timestamp);

} // namespace vultra::translate
