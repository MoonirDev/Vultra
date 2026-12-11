// Minimal SDK sample: print the version, the capability/limit report and the
// enumerated Vulkan GPUs.
//
// Build: `vultra_sdk_info` (linked against vultra_core).

#include "vultra/sdk/vultra_sdk.h"

#include <cstdio>
#include <string>
#include <vector>

int main() {
    const VultraSdkVersion version = vultra_sdk_version();
    std::printf("Vultra SDK %u.%u.%u (ABI %u)\n", version.major, version.minor,
                version.patch, version.abi);

    const int length = vultra_sdk_capabilities_json(nullptr, 0);
    if (length < 0) {
        std::printf("capability report failed: %s\n", vultra_sdk_last_error());
        return 1;
    }
    std::string report(static_cast<size_t>(length) + 1, '\0');
    if (vultra_sdk_capabilities_json(report.data(), report.size()) < 0) {
        std::printf("capability report failed: %s\n", vultra_sdk_last_error());
        return 1;
    }
    report.resize(static_cast<size_t>(length));
    std::printf("%s\n", report.c_str());

    uint32_t count = 0;
    if (vultra_sdk_enumerate_gpus(nullptr, 0, &count) != 0) {
        std::printf("GPU enumeration failed: %s\n", vultra_sdk_last_error());
        return 1;
    }
    std::printf("Vulkan GPUs: %u\n", count);
    if (count == 0) return 0;
    std::vector<VultraSdkGpuInfo> gpus(count);
    for (auto& info : gpus) info.struct_size = sizeof(VultraSdkGpuInfo);
    uint32_t written = 0;
    if (vultra_sdk_enumerate_gpus(gpus.data(), count, &written) != 0) {
        std::printf("GPU enumeration failed: %s\n", vultra_sdk_last_error());
        return 1;
    }
    for (uint32_t i = 0; i < written; ++i) {
        const VultraSdkGpuInfo& info = gpus[i];
        std::printf("[%u] %s (%s) type=%u memory=%.1f GiB usable=%u\n",
                    info.index, info.name, info.vendor, info.device_type,
                    static_cast<double>(info.device_local_memory) /
                        (1024.0 * 1024.0 * 1024.0),
                    info.usable);
    }
    return 0;
}
