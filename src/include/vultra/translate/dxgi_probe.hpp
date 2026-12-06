#pragma once

#include "vultra/core/json.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace vultra::translate {

struct DxgiAdapterInfo {
    uint32_t index = 0;
    std::string description;
    uint32_t vendor_id = 0;
    uint32_t device_id = 0;
    uint32_t subsystem_id = 0;
    uint32_t revision = 0;
    uint64_t dedicated_video_memory = 0;
    uint64_t dedicated_system_memory = 0;
    uint64_t shared_system_memory = 0;
    std::string luid;
    bool software = false;
    bool remote = false;
};

struct DxgiProbeResult {
    bool success = false;
    std::string outcome;
    std::string error;
    std::vector<DxgiAdapterInfo> adapters;
};

// Read-only DXGI adapter enumeration. Creates a DXGI factory and enumerates
// adapters; it does not create a D3D device, swapchain or rendering context.
DxgiProbeResult RunDxgiProbe();

json::Value DxgiProbeToJson(const DxgiProbeResult& result, const std::string& build,
                            const std::string& timestamp);

} // namespace vultra::translate
