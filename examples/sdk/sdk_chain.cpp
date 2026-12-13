// Chained cross-GPU replay through the SDK C ABI.
//
// vultra_sdk_chain <first-capture> <second-capture> [shader-dir] [first-gpu] [second-gpu]
//
// Renders the first capture on the first GPU, moves the result through host
// memory, renders the second capture on the second GPU and reports whether both
// matched their captured references.

#include "vultra/sdk/vultra_sdk.h"

#include <cstdio>
#include <cstdlib>

int main(int argc, char** argv) {
    if (argc < 3) {
        std::printf(
            "vultra_sdk_chain <first-capture> <second-capture> [shader-dir] "
            "[first-gpu] [second-gpu]\n");
        return 2;
    }
    const char* shader_dir = argc > 3 ? argv[3] : nullptr;
    VultraSdkChainOptions options{};
    options.struct_size = sizeof(options);
    options.first_gpu_index = argc > 4 ? std::atoi(argv[4]) : 0;
    options.second_gpu_index = argc > 5 ? std::atoi(argv[5]) : 1;
    if (shader_dir != nullptr) {
        options.flags |= VULTRA_SDK_CHAIN_EXTERNAL_BACKEND;
    }
    VultraSdkChainResult result{};
    result.struct_size = sizeof(result);
    const int status =
        vultra_sdk_replay_chain(argv[1], argv[2], shader_dir, &options, &result);
    std::printf(
        "status=%d chain_match=%d cross_match=%d host_round_trip_match=%d "
        "chain_flag=%u cross_flag=%u error=%s\n",
        status, result.chain_match, result.cross_match,
        result.host_round_trip_match, result.first_flag_value,
        result.cross_flag_value, result.error);
    if (status != 0) {
        std::printf("last_error=%s\n", vultra_sdk_last_error());
        return 1;
    }
    return result.chain_match != 0 && result.cross_match != 0 ? 0 : 1;
}
