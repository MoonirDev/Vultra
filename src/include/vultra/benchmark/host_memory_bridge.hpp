#pragma once

#include "vultra/core/json.hpp"
#include "vultra/gpu/gpu_info.hpp"
#include "vultra/vulkan/instance.hpp"
#include "vultra/vulkan/loader.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace vultra::bench {

struct HostMemoryBridgeResult {
    bool attempted = false;
    bool setup_complete = false;
    bool success = false;
    bool content_match = false;
    bool host_content_match = false;
    bool destination_content_match = false;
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
    uint64_t host_alignment = 0;
    uint32_t source_memory_type = UINT32_MAX;
    uint32_t destination_memory_type = UINT32_MAX;
    bool validation_enabled = false;
    double write_median_ms = 0.0;
    double read_median_ms = 0.0;
    double total_median_ms = 0.0;
    double write_mib_per_s = 0.0;
    double read_mib_per_s = 0.0;
    double mib_per_s = 0.0;
    std::string outcome; // shared-host-memory-validated | setup-failed | unsupported | failed
    std::string error;
};

// Direct shared host memory via VK_EXT_external_memory_host. Both physical
// devices import the same host allocation; source GPU -> shared host memory ->
// destination GPU, without a CPU memcpy between two staging buffers.
HostMemoryBridgeResult RunHostMemoryBridge(vk::Loader& loader, vk::Instance& instance,
                                           const std::vector<gpu::GpuInfo>& gpus,
                                           const std::vector<uint32_t>& gpu_indices, uint32_t iterations);

json::Value HostMemoryBridgeToJson(const HostMemoryBridgeResult& result, const std::string& build,
                                   const std::string& timestamp);

} // namespace vultra::bench
