#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace vultra::translate {

struct GlslSpirvRequest {
    std::string source;
    // false = vertex, true = fragment.
    bool pixel_stage = false;
    // Process timeout; defaults to 30 seconds.
    uint32_t timeout_ms = 30000;
};

struct GlslSpirvResult {
    bool success = false;
    // translated | invalid-input | unsupported-backend | backend-launch-failed |
    // backend-timeout | backend-failed | invalid-output
    std::string outcome;
    std::string error;
    std::string backend_path;
    std::string backend_name;
    std::string backend_arguments;
    std::string backend_stdout;
    std::string backend_stderr;
    std::string searched;
    uint64_t input_checksum = 0;
    uint64_t output_checksum = 0;
    uint32_t input_bytes = 0;
    uint32_t output_bytes = 0;
    double duration_ms = 0.0;
    std::vector<uint8_t> spirv;
};

// Translates GLSL source text with an external glslc process. The backend is
// chosen from VULTRA_GLSL_SPIRV_BACKEND or PATH (glslc.exe). The output is
// checked for a valid SPIR-V magic/size/schema header. No GLSL compiler is
// bundled.
GlslSpirvResult TranslateGlslToSpirv(const GlslSpirvRequest& request);

// Human-readable description of the configured/discovered backend search.
std::string GlslSpirvBackendSearch();

} // namespace vultra::translate
