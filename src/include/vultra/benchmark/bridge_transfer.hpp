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
    bool setup_complete = false;
    bool success = false;              // external same-device handle path validated
    bool cpu_baseline_measured = false;
    bool fallback_used = false;        // external path failed and baseline was measured
    bool fallback_valid = false;       // all baseline iterations completed and matched
    uint32_t source_index = UINT32_MAX;
    uint32_t destination_index = UINT32_MAX;
    std::string source_name;
    std::string destination_name;
    std::string source_uuid;
    std::string source_driver;
    std::string destination_uuid;
    std::string destination_driver;
    uint32_t iterations = 0;
    uint64_t bytes = 0;
    std::string handle_type = "OPAQUE_WIN32";
    std::string pair_kind; // same-physical-device
    bool validation_enabled = false;
    bool handle_exported = false;
    bool handle_valid = false;
    bool handle_imported = false;
    bool content_match = false;
    uint32_t import_memory_type = UINT32_MAX;
    uint64_t import_allocation_size = 0;
    double external_median_ms = 0.0;
    double external_mib_per_s = 0.0;
    double cpu_median_ms = 0.0;
    double cpu_mib_per_s = 0.0;
    std::string outcome; // external-validated | fallback-only | setup-failed | unsupported | failed
    std::string error;
    std::string fallback_error;
};

// OPAQUE_WIN32 handles are same-physical-device only. gpu_indices must name
// the same physical GPU twice (two logical devices) or be empty to use the
// first usable external-memory GPU.
BridgeTransferResult RunBridgeTransferProbe(vk::Loader& loader, vk::Instance& instance,
                                            const std::vector<gpu::GpuInfo>& gpus,
                                            const std::vector<uint32_t>& gpu_indices, uint32_t iterations);

json::Value BridgeTransferToJson(const BridgeTransferResult& result, const std::string& build,
                                 const std::string& timestamp);

} // namespace vultra::bench
