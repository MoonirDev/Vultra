// SDK sample: replay a captured frame range through the C ABI.
//
// Usage: vultra_sdk_sequence <capture-dir> [shader-dir] [gpu-index ...]
//
// With a shader directory the external DXBC backend is used (configure it
// through VULTRA_DXBC_SPIRV_BACKEND). Multiple GPU indices are assigned
// round-robin to the draws.

#include "vultra/sdk/vultra_sdk.h"

#include <cstdio>
#include <cstdlib>

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: %s <capture-dir> [shader-dir] [gpu-index ...]\n",
                    argv[0]);
        return 2;
    }
    VultraSdkSequenceOptions options{};
    options.struct_size = sizeof(options);
    options.gpu_index = -1;
    if (argc > 2) options.flags |= VULTRA_SDK_REPLAY_EXTERNAL_BACKEND;
    for (int i = 3; i < argc && options.gpu_count < 8; ++i) {
        options.gpu_indices[options.gpu_count++] = std::atoi(argv[i]);
    }
    if (options.gpu_count > 0) options.gpu_index = options.gpu_indices[0];
    if (std::getenv("VULTRA_SDK_MULTI_GROUP") != nullptr) {
        options.multi_group = 1;
    }
    VultraSdkSequenceResult result{};
    result.struct_size = sizeof(result);
    const int status = vultra_sdk_replay_frame_sequence(
        argv[1], argc > 2 ? argv[2] : nullptr, nullptr, &options, &result);
    if (status != 0) {
        std::printf("sequence call failed: %s\n", vultra_sdk_last_error());
        return 1;
    }
    std::printf(
        "success=%d final_match=%d validation_clean=%d draws=%u/%u groups=%u "
        "applied_clears=%u skipped_clears=%u unhandled=%u validation_errors=%u\n"
        "final_rendered=%016llx final_reference=%016llx\n",
        result.success, result.final_match, result.validation_clean,
        result.matched_draws, result.draw_count, result.target_groups,
        result.applied_clears, result.skipped_clears, result.unhandled_events,
        result.validation_error_count,
        static_cast<unsigned long long>(result.final_rendered_checksum),
        static_cast<unsigned long long>(result.final_reference_checksum));
    if (result.error[0] != '\0') std::printf("error: %s\n", result.error);
    return result.success ? 0 : 1;
}
