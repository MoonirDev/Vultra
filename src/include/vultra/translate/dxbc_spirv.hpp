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

// Removes the 32-bit DenormFlushToZero execution mode and, when no other
// DenormFlushToZero width remains, its capability from a SPIR-V module. Used
// only when the target device does not advertise that execution mode. The
// rewrite is reported so callers do not claim exact float-control semantics.
// Returns false if the module is malformed.
bool StripDenormFlushToZero32(std::vector<uint8_t>* spirv, bool* changed);

// Rewrites OpDecorate DescriptorSet from `from` to `to`. Used to move the
// dxbc-spirv pixel-stage sampler/image descriptors out of the vertex UBO set.
// Returns false if the module is malformed; `changed` reports whether any
// decoration matched.
bool RemapDescriptorSet(std::vector<uint8_t>* spirv, uint32_t from, uint32_t to,
                        bool* changed);

} // namespace vultra::translate
