#pragma once

#include "vultra/core/json.hpp"
#include "vultra/gpu/gpu_info.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace vultra::bench {

struct D3d12PeerResult {
    bool attempted = false;
    bool setup_complete = false;
    bool success = false;
    bool content_match = false;
    bool source_feature_cross_adapter = false;
    bool destination_feature_cross_adapter = false;
    bool feature_cross_adapter = false;
    bool cross_adapter_supported = false;
    bool poison_verified = false;
    uint32_t verified_iterations = 0;
    bool debug_layer = false;
    bool debug_layer_checked = false;
    std::string debug_layer_status = "not_attempted";
    uint64_t debug_messages = 0;
    uint64_t debug_errors = 0;
    std::string debug_first_error;
    uint32_t source_index = UINT32_MAX;
    uint32_t destination_index = UINT32_MAX;
    std::string source_name;
    std::string destination_name;
    std::string source_luid;
    std::string destination_luid;
    std::string source_dxgi_luid;
    std::string destination_dxgi_luid;
    uint32_t iterations = 0;
    uint32_t completed_iterations = 0;
    uint32_t warmup_iterations = 0;
    uint64_t bytes = 0;
    double write_median_ms = 0.0;
    double read_median_ms = 0.0;
    double total_median_ms = 0.0;
    double write_mib_per_s = 0.0;
    double read_mib_per_s = 0.0;
    double mib_per_s = 0.0;
    std::string outcome; // d3d12-cross-adapter-validated | setup-failed | unsupported | failed
    std::string error;
};

// D3D12 cross-adapter shared texture probe. Cross-adapter resources are
// documented as system-memory-backed; this is direct cross-adapter sharing,
// not peer VRAM and not a Vulkan transfer.
D3d12PeerResult RunD3d12PeerProbe(const std::vector<gpu::GpuInfo>& gpus,
                                  const std::vector<uint32_t>& gpu_indices, uint32_t iterations,
                                  bool enable_debug_layer);

json::Value D3d12PeerToJson(const D3d12PeerResult& result, const std::string& build,
                            const std::string& timestamp);

} // namespace vultra::bench
