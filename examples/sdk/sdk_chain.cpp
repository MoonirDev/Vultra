// Chained cross-GPU replay through the SDK C ABI.
//
// vultra_sdk_chain <first-capture> <second-capture> [shader-dir] [first-gpu]
//                 [second-gpu] [third-capture]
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
            "[first-gpu] [second-gpu] [third-capture]\n");
        return 2;
    }
    const char* shader_dir = argc > 3 ? argv[3] : nullptr;
    VultraSdkChainOptions options{};
    options.struct_size = sizeof(options);
    options.first_gpu_index = argc > 4 ? std::atoi(argv[4]) : 0;
    options.second_gpu_index = argc > 5 ? std::atoi(argv[5]) : 1;
    options.chain2_capture_dir = argc > 6 ? argv[6] : nullptr;
    options.chain3_capture_dir = argc > 7 ? argv[7] : nullptr;
    options.chain4_capture_dir = argc > 8 ? argv[8] : nullptr;
    options.chain5_capture_dir = argc > 9 ? argv[9] : nullptr;
    if (shader_dir != nullptr) {
        options.flags |= VULTRA_SDK_CHAIN_EXTERNAL_BACKEND;
    }
    VultraSdkChainResult result{};
    result.struct_size = sizeof(result);
    const int status =
        vultra_sdk_replay_chain(argv[1], argv[2], shader_dir, &options, &result);
    std::printf(
        "status=%d chain_match=%d cross_match=%d chain2_match=%d "
        "chain3_match=%d chain4_match=%d chain5_match=%d "
        "cross_chain2_match=%d cross_chain3_match=%d cross_chain4_match=%d "
        "cross_chain5_match=%d host_round_trip_match=%d chain_flag=%u "
        "cross_flag=%u error=%s\n",
        status, result.chain_match, result.cross_match, result.chain2_match,
        result.chain3_match, result.chain4_match, result.chain5_match,
        result.cross_chain2_match, result.cross_chain3_match,
        result.cross_chain4_match, result.cross_chain5_match,
        result.host_round_trip_match, result.first_flag_value,
        result.cross_flag_value, result.error);
    if (status != 0) {
        std::printf("last_error=%s\n", vultra_sdk_last_error());
        return 1;
    }
    const bool cross_ok =
        options.second_gpu_index < 0 ||
        (result.cross_match != 0 &&
         (options.chain4_capture_dir == nullptr ||
          result.cross_chain4_match != 0));
    const bool chain_ok =
        result.chain_match != 0 && cross_ok &&
        (argc <= 6 || result.chain2_match != 0) &&
        (argc <= 7 || result.chain3_match != 0) &&
        (argc <= 8 || result.chain4_match != 0) &&
        (argc <= 9 || result.chain5_match != 0) &&
        (argc <= 9 || options.second_gpu_index < 0 ||
         result.cross_chain5_match != 0);
    return chain_ok ? 0 : 1;
}
