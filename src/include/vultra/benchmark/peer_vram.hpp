#pragma once

#include "vultra/core/json.hpp"
#include "vultra/gpu/gpu_info.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace vultra::bench {

struct PeerVramResult {
    bool attempted = false;
    bool cuda_available = false;
    bool content_match = false;
    bool poison_verified = false;
    bool success = false;
    bool source_can_access_peer = false;
    bool destination_can_access_peer = false;
    bool same_vulkan_device_group = false;
    uint32_t source_index = UINT32_MAX;
    uint32_t destination_index = UINT32_MAX;
    std::string source_name;
    std::string destination_name;
    std::string source_uuid;
    std::string destination_uuid;
    std::string source_cuda_uuid;
    std::string destination_cuda_uuid;
    std::string source_group;
    std::string destination_group;
    int source_cuda_device = -1;
    int destination_cuda_device = -1;
    uint32_t iterations = 0;
    uint32_t completed_iterations = 0;
    uint32_t verified_iterations = 0;
    uint32_t warmup_iterations = 0;
    uint64_t bytes = 0;
    double total_median_ms = 0.0;
    double mib_per_s = 0.0;
    std::string outcome; // cuda-p2p-validated | unsupported | setup-failed | failed
    std::string error;
};

// Vendor peer-VRAM feasibility probe. It queries CUDA peer access between the
// selected NVIDIA devices and, when both directions report access, measures a
// cuMemcpyPeer transfer with exact readback validation.
PeerVramResult RunPeerVramProbe(const std::vector<gpu::GpuInfo>& gpus,
                                const std::vector<uint32_t>& gpu_indices, uint32_t iterations);

json::Value PeerVramToJson(const PeerVramResult& result, const std::string& build,
                           const std::string& timestamp);

} // namespace vultra::bench
