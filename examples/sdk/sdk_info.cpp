// Minimal SDK sample: print the version and the capability/limit report.
//
// Build: `vultra_sdk_info` (linked against vultra_core).

#include "vultra/sdk/vultra_sdk.h"

#include <cstdio>
#include <string>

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
    return 0;
}
