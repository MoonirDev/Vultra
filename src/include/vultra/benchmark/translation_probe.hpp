#pragma once

#include "vultra/core/json.hpp"

#include <string>
#include <vector>

namespace vultra::bench {

struct TranslationApiInfo {
    std::string name;
    std::string path;
    std::string version;        // human-readable FileVersion string
    std::string fixed_version;  // VS_FIXEDFILEINFO numeric version
    bool available = false;
    std::vector<std::string> entry_points;
    std::vector<bool> entry_point_available;
};

struct TranslationProbeResult {
    // success means the probe completed. Capability is reported per API in
    // `apis`; an unavailable API does not make the probe itself fail.
    // all_available covers DLL load availability only; entry-point resolution
    // is reported separately in each api.entry_point_available.
    bool success = false;
    bool all_available = false;
    std::string outcome;
    std::string error;
    std::vector<TranslationApiInfo> apis;
};

// Read-only capability probe. It inspects system DLL versions and resolves
// entry points without hooking, injection, DLL replacement or device creation.
// It does not enumerate DXGI adapters or query feature levels; those require a
// separate opt-in probe and are explicitly deferred.
TranslationProbeResult RunTranslationProbe();

json::Value TranslationProbeToJson(const TranslationProbeResult& result, const std::string& build,
                                   const std::string& timestamp);

} // namespace vultra::bench
