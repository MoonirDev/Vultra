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

// Descriptor resources found by the external binding canonicalizers.
struct ExternalStageBindingCounts {
    uint32_t uniform_buffers = 0;
    uint32_t samplers = 0;
    uint32_t images = 0;
    uint32_t combined_samplers = 0;
    uint32_t uavs = 0;
    uint32_t uniform_mask = 0;
    uint32_t sampler_mask = 0;
    uint32_t image_mask = 0;
    uint32_t combined_mask = 0;
    uint32_t uav_mask = 0;
    // Minimum captured bytes required by each used uniform register.
    uint32_t required_uniform_bytes[4] = {};
};

// Rewrites external vertex-stage uniform-buffer decorations to their D3D
// `cbN` register binding (0..3). The configured backend names resource
// variables `cbN`/`sN`/`tN`; a missing or mismatched name fails closed.
// Vertex-stage samplers/images are rejected because the replay layout only
// exposes vertex UBOs. `changed` reports whether any decoration was rewritten.
bool CanonicalizeExternalVertexBindings(std::vector<uint8_t>* spirv,
                                        ExternalStageBindingCounts* counts,
                                        bool* changed);

// Rewrites external pixel-stage resource decorations to the convention used
// by the generic draw replay: descriptor set 1, uniform buffer 0, samplers
// 4..7 and sampled images 8..11, keyed by the D3D `cbN`/`sN`/`tN` register in
// the variable name. It fails closed for malformed modules, missing or
// mismatched names, storage buffers/images, more than four resources of a
// kind, a PS constant buffer other than slot 0, or unsupported descriptor
// types. `changed` reports whether any decoration was rewritten.
bool CanonicalizeExternalPixelBindings(std::vector<uint8_t>* spirv,
                                       ExternalStageBindingCounts* counts,
                                       bool* changed);

// A vertex-stage input variable with a Location decoration.
struct ExternalVertexInput {
    uint32_t location = 0;
    std::string name;
};

// Enumerates Location-decorated vertex input variables and their OpName
// strings. Built-in variables are ignored. Returns false if the module is
// malformed, a Location is duplicated, or an input has no name.
bool EnumerateExternalVertexInputs(const std::vector<uint8_t>& spirv,
                                   std::vector<ExternalVertexInput>* inputs,
                                   std::string* error);

} // namespace vultra::translate
