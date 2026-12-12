// SDK sample: replay one captured draw through the C ABI.
//
// Usage: vultra_sdk_replay <capture-dir> [shader-dir] [gpu-index]
//
// With a shader directory the external DXBC backend is used (the backend must
// be configured through VULTRA_DXBC_SPIRV_BACKEND).

#include "vultra/sdk/vultra_sdk.h"

#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <string>

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: %s <capture-dir> [shader-dir] [gpu-index]\n", argv[0]);
        return 2;
    }
    if (argc > 4 && std::string(argv[4]) == "live") {
        VultraSdkLiveSharedOptions live{};
        live.struct_size = sizeof(live);
        live.gpu_index = argc > 3 ? std::atoi(argv[3]) : 0;
        live.depth_live = 1;
        live.depth_reference = 1;
        VultraSdkLiveSharedResult live_result{};
        live_result.struct_size = sizeof(live_result);
        const int live_status = vultra_sdk_replay_live_shared(
            argv[1], argc > 2 ? argv[2] : nullptr, &live, &live_result);
        if (live_status != 0) {
            std::printf("live-shared call failed: %s\n", vultra_sdk_last_error());
            return 1;
        }
        std::printf("live-shared: success=%d reference_match=%d flag_match=%d "
                    "validation_clean=%d mismatched=%u max_delta=%u\n",
                    live_result.success, live_result.reference_match,
                    live_result.flag_match, live_result.validation_clean,
                    live_result.mismatched_bytes, live_result.max_delta);
        if (live_result.error[0] != '\0') {
            std::printf("error: %s\n", live_result.error);
        }
        return live_result.success ? 0 : 1;
    }
    VultraSdkReplayOptions options{};
    options.struct_size = sizeof(options);
    options.gpu_index = -1;
    options.tile_count = 1;
    if (argc > 2) options.flags |= VULTRA_SDK_REPLAY_EXTERNAL_BACKEND;
    if (argc > 3) options.gpu_index = std::atoi(argv[3]);
    char tolerance[8] = {};
    if (GetEnvironmentVariableA("VULTRA_SDK_TOLERANCE", tolerance,
                                sizeof(tolerance)) > 0) {
        options.flags |= VULTRA_SDK_REPLAY_EDGE_TOLERANCE |
                         VULTRA_SDK_REPLAY_INTERPOLATION_TOLERANCE;
    }
    VultraSdkReplayResult result{};
    result.struct_size = sizeof(result);
    const int status = vultra_sdk_replay_captured_draw(
        argv[1], argc > 2 ? argv[2] : nullptr, &options, &result);
    if (status != 0) {
        std::printf("replay call failed: %s\n", vultra_sdk_last_error());
        return 1;
    }
    std::printf(
        "success=%d pixels_match=%d depth_match=%d stencil_match=%d "
        "mismatched=%u max_delta=%u validation_errors=%u\n"
        "rendered=%016llx reference=%016llx\n",
        result.success, result.pixels_match, result.depth_match,
        result.stencil_match, result.mismatched_pixels, result.max_delta,
        result.validation_error_count,
        static_cast<unsigned long long>(result.rendered_checksum),
        static_cast<unsigned long long>(result.reference_checksum));
    if (result.error[0] != '\0') std::printf("error: %s\n", result.error);
    return result.success ? 0 : 1;
}
