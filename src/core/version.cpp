#include "vultra/core/version.hpp"
#include "vultra/core/platform.hpp"

namespace vultra {
namespace {
#ifdef VULTRA_VERSION
constexpr std::string_view kVersion = VULTRA_VERSION;
#else
constexpr std::string_view kVersion = "0.0.0";
#endif
} // namespace

std::string_view VersionString() { return kVersion; }

std::string BuildInfoSummary() {
#ifdef NDEBUG
    constexpr const char* config = "Release";
#else
    constexpr const char* config = "Debug";
#endif
#ifdef VULTRA_BUILD_ID
    return "Vultra " + std::string(kVersion) + " (" + config + ", build " + VULTRA_BUILD_ID + ")";
#else
    return "Vultra " + std::string(kVersion) + " (" + config + ", local build)";
#endif
}

} // namespace vultra
