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
    return "Vultra " + std::string(kVersion) + " (" + config + ", " + std::string(__DATE__) + " " +
           std::string(__TIME__) + ")";
}

} // namespace vultra
