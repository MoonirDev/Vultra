#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace vultra::translate {

struct DxbcSpirvRequest {
    std::vector<uint8_t> dxbc;
    // Optional profile such as "vs_5_0"; empty lets the backend detect it.
    // The built-in vkd3d/dxbc defaults do not pass it; use custom args
    // containing {profile} when a backend needs an explicit profile.
    std::string profile;
    // Process timeout; defaults to 30 seconds.
    uint32_t timeout_ms = 30000;
};

struct DxbcSpirvResult {
    bool success = false;
    // translated | unsupported-backend | invalid-input | backend-launch-failed |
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

// Translates a DXBC container with an external vkd3d-compiler or dxbc-spirv
// process. The backend is chosen from VULTRA_DXBC_SPIRV_BACKEND or PATH.
// VULTRA_DXBC_SPIRV_ARGS may override the argument list; placeholders are
// {input}, {output} and {profile}. The output is checked for a valid SPIR-V
// magic/size/schema header. If no backend is installed the result is
// unsupported-backend; no in-process DXBC compiler is bundled.
DxbcSpirvResult TranslateDxbcToSpirv(const DxbcSpirvRequest& request);

// Human-readable description of the configured/discovered backend search.
std::string DxbcSpirvBackendSearch();

} // namespace vultra::translate
