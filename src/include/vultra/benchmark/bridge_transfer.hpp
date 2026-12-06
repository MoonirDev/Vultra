#pragma once

#include "vultra/core/json.hpp"
#include "vultra/gpu/gpu_info.hpp"
#include "vultra/vulkan/instance.hpp"
#include "vultra/vulkan/loader.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace vultra::bench {

struct BridgeTransferResult {
    bool attempted = false;
    bool success = false;          // external handle path validated
    bool fallback_used = false;    // CPU-staged path ran
    bool fallback_valid = false;   // CPU-staged path content matched
    uint32_t source_index = UINT32_MAX;
    uint32_t destination_index = UINT32_MAX;
    std::string source_name;
    std::string destination_name;
    uint64_t bytes = 0;
    bool handle_exported = false;
    bool handle_valid = false;
    bool handle_imported = false;
    bool content_match = false;
    double external_median_ms = 0.0;
    double external_mbps = 0.0;
    double cpu_median_ms = 0.0;
    double cpu_mbps = 0.0;
    std::string fallback = "cpu-staged";
    std::string error;
};

BridgeTransferResult RunBridgeTransferProbe(vk::Loader& loader, vk::Instance& instance,
                                            const std::vector<gpu::GpuInfo>& gpus,
                                            const std::vector<uint32_t>& gpu_indices, uint32_t iterations);

json::Value BridgeTransferToJson(const BridgeTransferResult& result, const std::string& build,
                                 const std::string& timestamp);

} // namespace vultra::bench
