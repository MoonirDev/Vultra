#pragma once

#include "vultra/core/json.hpp"
#include "vultra/gpu/gpu_info.hpp"
#include "vultra/vulkan/instance.hpp"
#include "vultra/vulkan/loader.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace vultra::bench {

struct HostBridgeResult {
    bool attempted = false;
    bool setup_complete = false;
    bool success = false;
    bool content_match = false;
    uint32_t source_index = UINT32_MAX;
    uint32_t destination_index = UINT32_MAX;
    std::string source_name;
    std::string destination_name;
    std::string source_uuid;
    std::string destination_uuid;
    std::string source_driver;
    std::string destination_driver;
    uint32_t iterations = 0;
    uint32_t completed_iterations = 0;
    uint32_t warmup_iterations = 0;
    uint64_t bytes = 0;
    bool validation_enabled = false;
    double readback_median_ms = 0.0;
    double upload_median_ms = 0.0;
    double host_copy_median_ms = 0.0;
    double total_median_ms = 0.0;
    double readback_mib_per_s = 0.0;
    double upload_mib_per_s = 0.0;
    double host_copy_mib_per_s = 0.0;
    double mib_per_s = 0.0;
    std::string outcome; // host-staged-validated | setup-failed | unsupported | failed
    std::string error;
};

// Vendor-independent cross-device transfer: source GPU -> host -> destination
// GPU. This is the validated fallback path, not a peer-to-peer transfer.
HostBridgeResult RunHostBridgeBenchmark(vk::Loader& loader, vk::Instance& instance,
                                        const std::vector<gpu::GpuInfo>& gpus,
                                        const std::vector<uint32_t>& gpu_indices, uint32_t iterations);

json::Value HostBridgeToJson(const HostBridgeResult& result, const std::string& build,
                             const std::string& timestamp);

} // namespace vultra::bench
