#pragma once

#include "vultra/core/json.hpp"

#include <string>
#include <vector>

namespace vultra::bench {

struct TranslationApiInfo {
    std::string name;
    std::string path;
    std::string version;
    bool available = false;
    std::vector<std::string> entry_points;
    std::vector<bool> entry_point_available;
};

struct TranslationProbeResult {
    bool success = false;
    std::string outcome;
    std::string error;
    std::vector<TranslationApiInfo> apis;
};

// Read-only capability probe. It inspects system DLL versions and resolves
// entry points without hooking, injection, DLL replacement or device creation.
TranslationProbeResult RunTranslationProbe();

json::Value TranslationProbeToJson(const TranslationProbeResult& result, const std::string& build,
                                   const std::string& timestamp);

} // namespace vultra::bench
