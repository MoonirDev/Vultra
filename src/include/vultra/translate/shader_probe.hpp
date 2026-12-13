#pragma once

#include "vultra/core/json.hpp"
#include "vultra/translate/gpu_checksum.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace vultra::translate {

struct ShaderProbeResult {
    bool success = false;
    std::string outcome;
    std::string error;
    bool app_capture_ok = false;
    uint32_t shaders_captured = 0;
    uint32_t vs_dxbc_bytes = 0;
    uint32_t ps_dxbc_bytes = 0;
    uint32_t vs_spirv_bytes = 0;
    uint32_t ps_spirv_bytes = 0;
    std::string vs_dxbc_hash;
    std::string ps_dxbc_hash;
    std::string vs_spirv_hash;
    std::string ps_spirv_hash;
    bool dxc_found = false;
    bool vs_compile_ok = false;
    bool ps_compile_ok = false;
    bool spirv_val_found = false;
    bool spirv_val_ok = false;
    bool validation_requested = false;
    bool validation_enabled = false;
    std::string validation_note;
    bool pipeline_created = false;
    bool render_ok = false;
    bool present_requested = false;
    bool presented = false;
    bool present_readback_match = false;
    bool present_readback_supported = false;
    bool present_api_validation_requested = false;
    bool present_validation_attempted = false;
    bool present_validated = false;
    bool present_reference_checksum_match = false;
    uint64_t present_checksum = 0;
    std::string present_format;
    std::string present_mode;
    int32_t present_window_x = 0;
    int32_t present_window_y = 0;
    uint32_t present_window_width = 0;
    uint32_t present_window_height = 0;
    std::string present_error;
    bool pixels_match = false;
    bool reference_available = false;
    bool comparison_ran = false;
    uint32_t max_delta = 0;
    uint64_t rendered_checksum = 0;
    std::string d3d11_reference_checksum;
    uint32_t reference_width = 0;
    uint32_t reference_height = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    std::string format;
    std::string dxc_path;
    std::string spirv_val_path;
    std::string error_detail;
};

// Runs the standalone D3D11 app through the staged proxies (which captures its
// HLSL/DXBC via the D3DCompiler proxy), compiles the captured HLSL to SPIR-V
// with dxc, validates it with spirv-val, renders it offscreen on Vulkan and
// compares it to the raw D3D11 reference frame. With `present`, the translated
// frame is also presented through Vultra's Vulkan presenter and read back.
ShaderProbeResult RunShaderProbe(bool validation, bool present = false);

json::Value ShaderProbeToJson(const ShaderProbeResult& result, const std::string& build,
                              const std::string& timestamp);

// Uses captured real-game DXBC as the D3D11 reference and renders the same
// fullscreen triangle on Vulkan. By default the Vulkan stages are the
// hand-written GLSL translations. With `use_external_backend`, both captured
// stages are translated through the external DXBC wrapper. That path currently
// assumes dxbc-spirv-style `main` entry points, descriptor-set 0 bindings 0/1
// and 64/336-byte cb0/cb1 buffers.
struct GameShaderProbeResult {
    bool success = false;
    std::string outcome;
    std::string error;
    std::string error_detail;
    std::string vs_dxbc_path;
    uint32_t vs_dxbc_bytes = 0;
    std::string vs_dxbc_hash;
    std::string translated_vs;
    std::string translator;
    std::string backend_name;
    std::string backend_path;
    std::string backend_arguments;
    std::string ps_dxbc_path;
    uint32_t ps_dxbc_bytes = 0;
    std::string ps_dxbc_hash;
    uint32_t vs_spirv_bytes = 0;
    uint32_t ps_spirv_bytes = 0;
    std::string vs_spirv_hash;
    std::string ps_spirv_hash;
    std::string format;
    std::string vulkan_gpu;
    std::string d3d11_adapter;
    std::string d3d11_feature_level;
    bool reference_available = false;
    uint32_t width = 0;
    uint32_t height = 0;
    uint64_t reference_checksum = 0;
    uint64_t rendered_checksum = 0;
    uint32_t max_delta = 0;
    bool comparison_ran = false;
    bool pixels_match = false;
    bool pipeline_created = false;
    bool render_ok = false;
    bool denorm_fallback = false;
    bool validation_requested = false;
    bool validation_enabled = false;
    bool validation_messenger_active = false;
    bool validation_clean = true;
    uint32_t validation_error_count = 0;
    std::string validation_note;
};

GameShaderProbeResult RunGameShaderProbe(const std::string& vs_dxbc_path,
                                         const std::string& ps_dxbc_path, bool validation,
                                         bool use_external_backend = false);

// 400-byte std140 UBO: cb0[4] followed by cb1[21], with cb0 and cb1[17..20]
// set to identity. The external-backend path splits this into 64-byte cb0 and
// 336-byte cb1 buffers. Exposed for unit tests of the offset layout.
std::vector<uint8_t> GameMatrixIdentityUniformData();

json::Value GameShaderProbeToJson(const GameShaderProbeResult& result, const std::string& build,
                                  const std::string& timestamp);

// Replays a draw captured by the staged D3D11 proxy (VULTRA_DRAW_FULL_DIR)
// through Vulkan and compares the result with the captured D3D11 RTV after the
// draw. The initial render-target contents are the captured RTV before the
// draw. Only captured Unity sprite draws with known translated shaders are
// supported; other captures fail with an explicit error.
struct CapturedDrawReplayResult {
    bool success = false;
    std::string outcome;
    std::string error;
    std::string error_detail;
    std::string capture_dir;
    uint32_t draw_index = 0;
    std::string draw_type;
    uint32_t index_count = 0;
    uint32_t start_index = 0;
    int32_t base_vertex = 0;
    bool indirect = false;
    uint32_t indirect_bytes = 0;
    uint32_t vertex_count = 0;
    uint32_t start_vertex = 0;
    uint32_t instance_count = 1;
    uint32_t start_instance = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t rtv_samples = 1;
    std::string format;
    std::string vs_dxbc_hash;
    std::string ps_dxbc_hash;
    std::string vs_spirv_hash;
    std::string ps_spirv_hash;
    std::string translator;
    std::string backend_name;
    std::string backend_path;
    std::string backend_arguments;
    std::string shader_dir;
    std::string vulkan_gpu;
    bool validation_requested = false;
    bool validation_enabled = false;
    bool validation_messenger_active = false;
    bool validation_clean = true;
    uint32_t validation_error_count = 0;
    std::string validation_note;
    bool denorm_fallback = false;
    bool pipeline_created = false;
    bool render_ok = false;
    bool shared_texture_ok = false;
    std::vector<uint8_t> rendered_pixels;
    bool flag_texture_ok = false;
    bool reference_available = false;
    bool comparison_ran = false;
    bool pixels_match = false;
    // Opt-in: mismatched pixels are accepted when every one of them lies on a
    // rendered-color edge (documented D3D9/Vulkan rasterizer tie-break).
    bool edge_tolerance = false;
    bool edge_tolerance_accepted = false;
    // Opt-in: mismatches on a one-pixel boundary between two colors that both
    // images contain adjacently are accepted as interpolation ties.
    bool interpolation_tolerance = false;
    uint32_t tolerated_pixels = 0;
    bool rtv_changed = false;
    uint32_t max_delta = 0;
    uint32_t mismatched_pixels = 0;
    // Diagnostic: samples that differ from the captured before image, and the
    // pixel-space bounding box of the mismatches against the after image.
    uint32_t mismatched_before_samples = 0;
    // Half-float targets are additionally compared by value: a byte-wise
    // comparison flags harmless 1-ULP differences.
    bool float_comparison_ran = false;
    float float_max_relative_error = 0.0f;
    float float_rgb_max_relative_error = 0.0f;
    float float_alpha_max_relative_error = 0.0f;
    bool float_tolerance_match = false;
    bool mismatch_box_valid = false;
    uint32_t mismatch_min_x = 0;
    uint32_t mismatch_min_y = 0;
    uint32_t mismatch_max_x = 0;
    uint32_t mismatch_max_y = 0;
    uint64_t reference_checksum = 0;
    uint64_t rendered_checksum = 0;
    bool control = false;
    bool control_detected = false;
    bool negative_control_detected = false;
    bool perturb_texture = false;
    bool perturbation_detected = false;
    bool perturb_ubo = false;
    bool ubo_perturbation_detected = false;
    bool stencil_seeded = false;
    bool stencil_capture_changed = false;
    bool seeded_match = false;
    bool seeded_control_match = false;
    uint32_t seeded_max_delta = 0;
    uint32_t seeded_mismatched_pixels = 0;
    uint64_t seeded_reference_checksum = 0;
    uint64_t seeded_rendered_checksum = 0;
    uint32_t stencil_read_mask = 0;
    uint32_t stencil_write_mask = 0;
    uint32_t stencil_reference = 0;
    uint32_t stencil_read_only = 0;
    uint32_t stencil_sample_mask = 0;
    uint32_t stencil_front_func = 0;
    uint32_t stencil_front_pass = 0;
    uint32_t stencil_front_fail = 0;
    uint32_t stencil_front_zfail = 0;
    uint32_t stencil_back_func = 0;
    uint32_t stencil_back_pass = 0;
    uint32_t stencil_back_fail = 0;
    uint32_t stencil_back_zfail = 0;
    uint32_t stencil_topology = 0;
    uint32_t stencil_scissor = 0;
    float viewport_x = 0.0f;
    float viewport_y = 0.0f;
    float viewport_width = 0.0f;
    float viewport_height = 0.0f;
    bool mrt_rtv0_changed = false;
    bool mrt_rtv1_changed = false;
    bool mrt_match0 = false;
    bool mrt_match1 = false;
    uint32_t mrt_mismatched0 = 0;
    uint32_t mrt_mismatched1 = 0;
    uint32_t mrt_max_delta0 = 0;
    uint32_t mrt_max_delta1 = 0;
    uint64_t mrt_reference0 = 0;
    uint64_t mrt_rendered0 = 0;
    uint64_t mrt_reference1 = 0;
    uint64_t mrt_rendered1 = 0;
    uint32_t mrt_slot_count = 0;
    std::vector<bool> mrt_slot_changed;
    std::vector<bool> mrt_slot_match;
    std::vector<uint32_t> mrt_slot_mismatched;
    std::vector<uint32_t> mrt_slot_max_delta;
    std::vector<uint64_t> mrt_slot_reference;
    std::vector<uint64_t> mrt_slot_rendered;
    bool depth_compare_ran = false;
    bool depth_match = false;
    uint32_t depth_mismatched_samples = 0;
    float depth_max_delta = 0.0f;
    uint64_t depth_reference_checksum = 0;
    uint64_t depth_rendered_checksum = 0;
    bool stencil_compare_ran = false;
    bool stencil_match = false;
    uint32_t stencil_mismatched_samples = 0;
    uint64_t stencil_reference_checksum = 0;
    uint64_t stencil_rendered_checksum = 0;
    std::vector<uint8_t> rendered_depth;
    std::string note;
};

struct CapturedDrawPixelComparison {
    uint32_t max_delta = 0;
    uint32_t mismatched_pixels = 0;
    bool exact = false;
};

CapturedDrawPixelComparison CompareCapturedDrawPixels(
    const std::vector<uint8_t>& reference, const std::vector<uint8_t>& rendered);

CapturedDrawReplayResult RunCapturedDrawReplay(const std::string& capture_dir, bool validation,
                                               bool control = false,
                                               bool perturb_texture = false,
                                               bool perturb_ubo = false,
                                               int gpu_index = -1,
                                               const std::string& shader_dir = {},
                                               bool external_backend = false,
                                               uint32_t tile_count = 1,
                                               const std::vector<int>& tile_gpus = {},
                                               bool tile_parallel = true,
                                               bool edge_tolerance = false,
                                               bool interpolation_tolerance = false);

// Replays a simple POSITION/COLOR DrawIndexed capture (for example the
// Aperture Desk Job 4x MSAA target captured as a resolved RTV). The RTV is
// resolved by the proxy before capture, so this validates the resolved output,
// not per-sample Vulkan rasterization. With control=true the pixel shader is
// replaced by a deliberately wrong magenta shader and a mismatch is expected.
CapturedDrawReplayResult RunCapturedColorDrawReplay(const std::string& capture_dir,
                                                    bool validation,
                                                    bool control = false,
                                                    int gpu_index = -1);

// Replays the captured Aperture Desk Job BC1 sRGB sprite draw (ps/vs hashes
// 0x919ce09b6e36b718 / 0x6fcd67ae46a8a71f) using the captured mip chain,
// PS CB0 and source-alpha blending. The captured 4x MSAA RTV is resolved by
// the proxy before capture; this validates the resolved output.
CapturedDrawReplayResult RunCapturedApertureSpriteReplay(const std::string& capture_dir,
                                                         bool validation,
                                                         bool control = false,
                                                         int gpu_index = -1,
                                                         uint64_t adapter_luid = 0,
                                                         bool has_adapter_luid = false);

// Replays the captured 20 Minutes Till Dawn depth-tested background draw
// (vs/ps 0x9d5a11256c26965a / 0xd8e97a3256713781) using the captured depth
// buffer, BC3 mip chain, four VS CBs and ONE/INV_SRC_ALPHA blending.
CapturedDrawReplayResult RunCapturedDepthBackgroundReplay(const std::string& capture_dir,
                                                          bool validation,
                                                          bool control = false,
                                                          int gpu_index = -1);

// Replays the captured 20 Minutes Till Dawn two-SRV UI text draw
// (vs/ps 0x330ecd09407e1d6d / 0xc0e1e2447ccea77e) using both captured PS
// SRVs, four VS CBs, the 60-byte vertex stream and the captured depth target.
CapturedDrawReplayResult RunCapturedAtlasTextReplay(const std::string& capture_dir,
                                                    bool validation,
                                                    bool control = false,
                                                    int gpu_index = -1,
                                                    bool perturb_srv1 = false);

// Replays the captured ATLYSS character-preview draw (vs/ps
// 0xac94ec8c5c0ad3a0 / 0xdf385a048ecae266). The VS consumes six constant
// buffers; the PS consumes three plus a 4x4 RGBA8 texture. The capture uses a
// 400x400 RGBA8 RTV and a D16 depth target.
CapturedDrawReplayResult RunCapturedAtlyssPreviewReplay(const std::string& capture_dir,
                                                        bool validation,
                                                        bool control = false,
                                                        int gpu_index = -1);

// Replays the captured Lethal Company stencil-only fullscreen pass. The draw
// has no color RTV and no vertex buffer; the capture includes the D32S8
// stencil-before/after planes. The replay compares the stencil aspect
// byte-for-byte. force_fail switches the compare op to NEVER and must produce
// a mismatch (negative control). With seeded=true the capture may have
// identical before/after stencil planes: the captured state and geometry are
// exercised with deterministic 16/17/1 stencil bands, an expected EQUAL+ZERO
// result, and an internal NEVER control. This validates state translation, not
// game-authored stencil content.
CapturedDrawReplayResult RunCapturedStencilClearReplay(const std::string& capture_dir,
                                                       bool validation,
                                                       bool force_fail = false,
                                                       int gpu_index = -1,
                                                       bool seeded = false);

// Builds the deterministic 16/17/1 seed and the expected stencil result for the
// captured EQUAL/ZERO state. Exposed for unit testing; the seeded replay uses
// the same function. Viewport bounds are clamped to the target. The expectation
// applies the read mask, the reference and the ZERO pass under the write mask.
bool BuildSeededStencilBands(uint32_t width, uint32_t height,
                             uint32_t read_mask, uint32_t write_mask,
                             uint32_t reference, float viewport_x,
                             float viewport_y, float viewport_width,
                             float viewport_height, std::vector<uint8_t>* seed,
                             std::vector<uint8_t>* expected);

// Replays the synthetic 2/3/4-target MRT probe captured through the D3D11 proxy.
// Every 640x360 RGBA8 target is uploaded, rendered with the matching MRT shader
// pair, copied back and compared independently. control=true uses a
// deliberately wrong fragment shader on every target.
CapturedDrawReplayResult RunCapturedMrtReplay(const std::string& capture_dir,
                                              bool validation,
                                              bool control = false,
                                              int gpu_index = -1);

// Replays a synthetic DrawInstanced, DrawIndexedInstanced,
// DrawIndexedInstancedIndirect or DrawInstancedIndirect capture. The capture
// must contain instances/start_instance and a 640x360 RGBA8 rtv_after.bin;
// indirect types add a 16-byte (non-indexed) or 20-byte (indexed)
// indirect_args.bin. instance_override >= 0 is a mismatch control;
// start_override >= 0 is an equivalence control because the shader subtracts
// the push-constant baseInstance from gl_InstanceIndex. index_count_override
// applies only to indexed indirect captures and vertex_count_override only to
// non-indexed indirect captures.
CapturedDrawReplayResult RunCapturedInstancedReplay(
    const std::string& capture_dir, bool validation,
    int instance_override = -1, int start_override = -1,
    int gpu_index = -1, int index_count_override = -1,
    int vertex_count_override = -1);

// Renders the captured draw through Vulkan and returns the pixels without
// comparing them. Used by the in-process live renderer DLL.
bool RenderCapturedDrawPixels(const std::string& capture_dir,
                              std::vector<uint8_t>* pixels, std::string* error);

// Renders the captured draw through Vulkan into a caller-owned D3D11 NT shared
// texture and returns the FNV-1a checksum of the rendered pixels. The helper
// imports the handle on a Vulkan device matching adapter_luid. The proxy owns
// the handle and must keep it open until this call returns. dxgi_format is the
// RTV view format (currently 28, R8G8B8A8_UNORM); the shared D3D11 texture may
// itself be typeless 27. This is a same-adapter path; the checksum is still
// produced from a CPU readback so the proxy can gate the replacement. A copy
// that has been issued but not confirmed must be treated as a safe skip, not a
// fallback over the modified target.
bool RenderCapturedDrawToShared(const std::string& capture_dir, void* shared_handle,
                                uint32_t width, uint32_t height, uint32_t dxgi_format,
                                uint64_t adapter_luid, bool has_adapter_luid,
                                bool keyed_mutex, uint64_t* checksum, std::string* error);

// Shared-format gate for the ABI 4 GPU/flagged path. Accepts UNORM/SRGB and
// requires the requested shared format to match the capture manifest.
bool SharedCaptureFormatMatches(uint32_t capture_format, uint32_t requested_format,
                                std::string* error);

// GPU-checksum variant of the shared render. The helper renders into the
// caller-owned D3D11 shared texture, copies the internal image to a device-local
// buffer, runs the image_checksum compute shader and reads back only 16 bytes.
// No full-frame CPU readback occurs. The checksum must match
// ComputeGpuChecksum() over the captured rtv_after bytes.
bool RenderCapturedDrawToSharedGpuChecksum(
    const std::string& capture_dir, void* shared_handle, uint32_t width,
    uint32_t height, uint32_t dxgi_format, uint64_t adapter_luid,
    bool has_adapter_luid, bool keyed_mutex, GpuChecksum* checksum,
    std::string* error);

// ABI 4 flag variant used by the T-107a post-draw conditional overwrite. Renders
// into the shared color texture, compares the GPU reduction with expected on the
// GPU and writes 1 (match) or 0 (mismatch) into the 1x1 R8_UINT flag texture.
// No checksum is read back to the CPU.
bool RenderCapturedDrawToSharedFlagged(
    const std::string& capture_dir, void* shared_handle, void* flag_handle,
    uint32_t width, uint32_t height, uint32_t dxgi_format, uint64_t adapter_luid,
    bool has_adapter_luid, bool keyed_mutex, const GpuChecksum& expected,
    std::string* error);

// T-107b first increment: the pre-draw RTV is supplied as a D3D11 shared
// texture instead of being uploaded from rtv_before.bin. The helper imports it
// and copies it into its internal color image on the GPU.
bool RenderCapturedDrawToSharedFlaggedLiveBefore(
    const std::string& capture_dir, void* shared_handle, void* flag_handle,
    void* before_handle, uint32_t width, uint32_t height, uint32_t dxgi_format,
    uint64_t adapter_luid, bool has_adapter_luid, bool keyed_mutex,
    const GpuChecksum& expected, std::string* error);

// T-107b texture-backed bundle: live VB/IB/CB bytes are packed into a shared
// D3D11 texture, imported as a Vulkan image, GPU-copied into one buffer and
// bound at the supplied byte offsets.
bool RenderCapturedDrawToSharedFlaggedLiveResources(
    const std::string& capture_dir, void* shared_handle, void* flag_handle,
    void* before_handle, void* bundle_texture, uint32_t bundle_width,
    uint32_t bundle_height, uint32_t vb_offset, uint32_t vb_size,
    uint32_t ib_offset, uint32_t ib_size, uint32_t cb0_offset, uint32_t cb0_size,
    uint32_t cb1_offset, uint32_t cb1_size, uint32_t cb2_offset, uint32_t cb2_size,
    uint32_t width, uint32_t height, uint32_t dxgi_format, uint64_t adapter_luid,
    bool has_adapter_luid, bool keyed_mutex, const GpuChecksum& expected,
    std::string* error);

// ABI 7: live depth-background render. Imports the shared color/flag/before
// textures plus the legacy KMT depth target, reuses the captured (invariant)
// BC3 chain, three vertex streams and four VS constant buffers, renders the
// depth draw and writes the GPU flag.
bool RenderCapturedDepthBackgroundToSharedLive(
    const std::string& capture_dir, void* color_handle, void* flag_handle,
    void* before_handle, void* depth_handle, uint32_t width, uint32_t height,
    uint32_t dxgi_format, uint64_t adapter_luid, bool has_adapter_luid,
    const GpuChecksum& expected, std::string* error);

// ABI 8: same live depth render, but with the optional live 3-VB/IB/4-CB
// bundle packed into bundle_texture. The vb/ib/cb offsets and sizes must match
// the packed bundle extent.
bool RenderCapturedDepthBackgroundToSharedLiveResources(
    const std::string& capture_dir, void* color_handle, void* flag_handle,
    void* before_handle, void* depth_handle, void* bundle_texture,
    uint32_t bundle_width, uint32_t bundle_height, const uint32_t vb_offset[3],
    const uint32_t vb_size[3], const uint32_t vb_stride[3], uint32_t ib_offset,
    uint32_t ib_size, const uint32_t cb_offset[4], const uint32_t cb_size[4],
    uint32_t width, uint32_t height, uint32_t dxgi_format, uint64_t adapter_luid,
    bool has_adapter_luid, const GpuChecksum& expected, std::string* error);

// ABI 9: live depth render compared against a shared copy of the real post-draw
// RTV. The helper writes the GPU flag from the two image checksums; no captured
// expected checksum is used.
bool RenderCapturedDepthBackgroundToSharedLiveReference(
    const std::string& capture_dir, void* color_handle, void* flag_handle,
    void* before_handle, void* depth_handle, void* reference_handle,
    void* bundle_texture, uint32_t bundle_width, uint32_t bundle_height,
    const uint32_t vb_offset[3], const uint32_t vb_size[3],
    const uint32_t vb_stride[3], uint32_t ib_offset, uint32_t ib_size,
    const uint32_t cb_offset[4], const uint32_t cb_size[4], uint32_t width,
    uint32_t height, uint32_t dxgi_format, uint64_t adapter_luid,
    bool has_adapter_luid, std::string* error);

// Test-only capability probe for a legacy D3D11 KMT depth handle. It creates a
// Vulkan instance/device on the matching adapter and imports/binds the handle;
// it does not render or read back.
bool ProbeLiveDepthKmtImport(void* depth_handle, uint32_t width, uint32_t height,
                             uint64_t adapter_luid, bool has_adapter_luid,
                             std::string* error);

// Test-only KMT color import/readback. Imports the legacy D3D11 shared color
// texture into Vulkan, copies it to a host-visible buffer, and returns the same
// four-word checksum used by the proxy. It does not render or write back.
bool ProbeLiveColorKmtImport(void* color_handle, uint32_t width, uint32_t height,
                             uint32_t dxgi_format, uint64_t adapter_luid,
                             bool has_adapter_luid, GpuChecksum* checksum,
                             std::string* error);

// Maps a supported DXGI color format to its Vulkan format value. Returns false
// for formats the color-import probe does not support.
bool DxgiColorFormatToVk(uint32_t dxgi_format, uint32_t* vk_format);

// Test-only Aperture sprite path: replay the captured sprite, upload the
// rendered RGBA pixels into the imported KMT color texture through Vulkan, and
// return the rendered checksum. The proxy reads the same texture back through
// D3D11 and compares it with the live post-draw resolve.
bool RenderCapturedApertureSpriteToKmt(
    const std::string& capture_dir, void* color_handle, uint32_t width,
    uint32_t height, uint32_t dxgi_format, uint64_t adapter_luid,
    bool has_adapter_luid, GpuChecksum* checksum, std::string* error);

// Effective validation-layer state from the last captured-draw Vulkan instance.
bool LiveRenderLastValidationEnabled();
// GPU name selected by the last captured-draw Vulkan render (empty before one).
const char* LiveRenderLastGpuName();
// Validation count, translator identity and denorm fix-up from the last live
// render. Used by the in-game proxy log and the shared-texture harness.
uint32_t LiveRenderLastValidationErrorCount();
const char* LiveRenderLastTranslator();
const char* LiveRenderLastBackendPath();
bool LiveRenderLastDenormFallback();

json::Value CapturedDrawReplayToJson(const CapturedDrawReplayResult& result,
                                     const std::string& build, const std::string& timestamp);

// Gate used by --translation-depth-replay-gate: requires validation to be
// requested and enabled, zero Vulkan validation errors, a completed render and
// an exact byte comparison.
struct CapturedDrawGateResult {
    bool passed = false;
    std::string reason;
};

CapturedDrawGateResult CheckCapturedDrawReplayGate(const CapturedDrawReplayResult& result);

// Gate used by --translation-stencil-replay-gate. A seeded result requires the
// seeded bands to match and the internal NEVER control to preserve them; an
// unseeded result additionally requires the captured stencil to have changed.
CapturedDrawGateResult CheckCapturedStencilReplayGate(
    const CapturedDrawReplayResult& result);

// Gate used by --translation-mrt-replay-gate: requires every target exact,
// every before/after changed, zero validation errors and a non-control replay.
CapturedDrawGateResult CheckCapturedMrtReplayGate(
    const CapturedDrawReplayResult& result);

} // namespace vultra::translate
