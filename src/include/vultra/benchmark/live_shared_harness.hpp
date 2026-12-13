#pragma once

#include "vultra/core/json.hpp"
#include "vultra/translate/gpu_checksum.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace vultra::bench {

using vultra::translate::GpuChecksum;

struct LiveSharedCase {
    std::string name;
    bool passed = false;
    std::string error;
};

struct LiveSharedHarnessResult {
    bool success = false;
    std::string outcome; // validated | setup-failed | unsupported | failed
    std::string error;
    uint32_t gpu_index = UINT32_MAX;
    std::string gpu_name;
    std::string vulkan_gpu;
    std::string luid;
    std::string capture_dir;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t dxgi_format = 0;
    uint32_t helper_abi = 0;
    GpuChecksum helper_checksum;
    GpuChecksum cpu_checksum;
    bool checksum_match = false;
    bool reference_match = false;
    bool keyed_mutex = false;
    bool keyed_mutex_release_ok = true;
    bool validation_requested = false;
    bool validation_enabled = false;
    uint32_t validation_error_count = 0;
    bool validation_clean = false;
    bool external_verified = false;
    std::string translator;
    bool denorm_fallback = false;
    double helper_duration_ms = 0.0;
    uint64_t mismatched_bytes = 0;
    uint32_t max_delta = 0;
    bool flag_test = false;
    bool flag_match = false;
    bool flag_mismatch_detected = false;
    // The live-before ABI reads the pre-draw image from a shared texture.
    bool live_before_ran = false;
    bool live_before_match = false;
    uint32_t live_before_flag_value = 0;
    // Chained replay: the previous draw's shared output feeds the next draw.
    bool chain_ran = false;
    bool chain_match = false;
    uint32_t chain_flag_value = 0;
    // Second hop: the first hop's output feeds the next draw.
    bool chain2_ran = false;
    bool chain2_match = false;
    uint32_t chain2_flag_value = 0;
    // Third hop, continuing from hop 2's output.
    bool chain3_ran = false;
    bool chain3_match = false;
    uint32_t chain3_flag_value = 0;
    // Fourth hop, continuing from hop 3's output.
    bool chain4_ran = false;
    bool chain4_match = false;
    uint32_t chain4_flag_value = 0;
    // Fifth hop, continuing from hop 4's output.
    bool chain5_ran = false;
    bool chain5_match = false;
    uint32_t chain5_flag_value = 0;
    uint32_t chain_max_delta = 0;
    uint64_t chain_mismatched_bytes = 0;
    // Row-level shape of the chained output: exact rows, rows matching the
    // vertically flipped reference, and non-zero rows.
    uint32_t chain_acquired_key = 0xFFFFFFFFu;
    // The same staging readback applied to the source texture A and to its
    // D3D copy D, both compared with the next draw's before image.
    // Host-memory intermediate: A read to the CPU and uploaded into a fresh
    // texture E, compared with the next draw's before image.
    // Cross-GPU chained handoff: the host intermediate feeds a second device.
    bool cross_ran = false;
    bool cross_match = false;
    uint32_t cross_flag_value = 0;
    std::string cross_error;
    std::string cross_gpu_name;
    // Second hop on the second device, starting from the cross output.
    bool cross_chain2_ran = false;
    bool cross_chain2_match = false;
    uint32_t cross_chain2_flag_value = 0;
    // Third hop on the second device.
    bool cross_chain3_ran = false;
    bool cross_chain3_match = false;
    uint32_t cross_chain3_flag_value = 0;
    // Fourth hop on the second device.
    bool cross_chain4_ran = false;
    bool cross_chain4_match = false;
    uint32_t cross_chain4_flag_value = 0;
    // Fifth hop on the second device.
    bool cross_chain5_ran = false;
    bool cross_chain5_match = false;
    uint32_t cross_chain5_flag_value = 0;
    uint64_t chain_host_mismatched_bytes = 0;
    uint32_t chain_host_matching_rows = 0;
    uint64_t chain_source_mismatched_bytes = 0;
    uint32_t chain_source_matching_rows = 0;
    uint64_t chain_input_mismatched_bytes = 0;
    uint32_t chain_input_matching_rows = 0;
    uint32_t chain_matching_rows = 0;
    uint32_t chain_flipped_rows = 0;
    uint32_t chain_nonzero_rows = 0;
    std::string chain_error;
    uint32_t flag_match_value = 0;
    uint32_t flag_mismatch_value = 0;
    std::vector<LiveSharedCase> negative_cases;
};

// Boundary rule shared with the tests: if external shaders were requested, the
// renderer must expose the translator export and report exactly
// "external-backend". A missing/empty export is not evidence.
bool ExternalLiveEvidenceMatches(bool external_requested,
                                 bool translator_export_present,
                                 const char* translator);

// Helper ABI range accepted by the standalone live-shared harness. The
// in-game proxy accepts 1-10; this harness needs at least ABI 3 for the
// shared-GPU checksum export.
inline bool LiveSharedHelperAbiSupported(unsigned version) {
    return version >= 3 && version <= 10;
}

// Out-of-game ABI-3+ round trip: create a typeless keyed-mutex D3D11 texture,
// call VultraLiveRenderSharedGpu from vultra_live_render.dll, read the shared
// allocation back through staging, compare it with the capture's rtv_after.bin,
// and compare the helper's GPU checksum with the CPU reduction. Also exercises
// invalid format/extent/LUID/handle inputs. The harness does not replace the
// in-game evidence; it is a reproducible correctness/fault-injection base.
// depth_live runs only the ABI-7 VultraLiveRenderSharedFlaggedLiveDepth case
// (color, flag, before and KMT shared depth textures) and returns after it.
LiveSharedHarnessResult RunLiveSharedHarness(const std::string& capture_dir,
                                             uint32_t gpu_index,
                                             bool validation = false,
                                             const std::string& shader_dir = {},
                                             bool external_backend = false,
                                             bool flag_test = false,
                                             bool depth_live = false,
                                             bool poison_before = false,
                                             bool depth_reference = false,
                                             const std::string& chain_capture_dir =
                                                 std::string(),
                                             int second_gpu_index = -1,
                                             const std::string& chain2_capture_dir =
                                                 std::string(),
                                             const std::string& chain3_capture_dir =
                                                 std::string(),
                                             const std::string& chain4_capture_dir =
                                                 std::string(),
                                             const std::string& chain5_capture_dir =
                                                 std::string());

json::Value LiveSharedHarnessToJson(const LiveSharedHarnessResult& result,
                                    const std::string& build,
                                    const std::string& timestamp);

} // namespace vultra::bench
