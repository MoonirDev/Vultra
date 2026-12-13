#ifndef VULTRA_SDK_H
#define VULTRA_SDK_H

// Vultra SDK - public C ABI.
//
// This is the first, deliberately small, versioned SDK surface. It reports the
// SDK version and the capabilities and limits that are actually implemented.
// It does not yet expose draw capture or replay calls; see the capability flags
// for what exists and the Vultra documentation for the experimental status.

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VULTRA_SDK_VERSION_MAJOR 0
#define VULTRA_SDK_VERSION_MINOR 1
#define VULTRA_SDK_VERSION_PATCH 0
#define VULTRA_SDK_ABI_VERSION 1

#if defined(_WIN32) && defined(VULTRA_SDK_SHARED)
#if defined(VULTRA_SDK_BUILD)
#define VULTRA_SDK_API __declspec(dllexport)
#else
#define VULTRA_SDK_API __declspec(dllimport)
#endif
#else
#define VULTRA_SDK_API
#endif

typedef struct VultraSdkVersion {
    uint32_t major;
    uint32_t minor;
    uint32_t patch;
    uint32_t abi;
} VultraSdkVersion;

// Capability flags. A set flag means the feature exists in this build; it does
// not mean it is production ready. Everything here is experimental unless the
// documentation says otherwise.
enum VultraSdkCapability {
    VULTRA_SDK_CAP_GPU_ENUMERATION = 1u << 0,
    VULTRA_SDK_CAP_D3D11_DRAW_CAPTURE = 1u << 1,
    VULTRA_SDK_CAP_CAPTURED_DRAW_REPLAY = 1u << 2,
    VULTRA_SDK_CAP_FRAME_SEQUENCE_REPLAY = 1u << 3,
    VULTRA_SDK_CAP_MULTI_GROUP_SEQUENCE = 1u << 4,
    VULTRA_SDK_CAP_SPLIT_FRAME_REPLAY = 1u << 5,
    VULTRA_SDK_CAP_MULTI_GPU_REPLAY = 1u << 6,
    VULTRA_SDK_CAP_EXTERNAL_DXBC_BACKEND = 1u << 7,
    VULTRA_SDK_CAP_MRT_REPLAY = 1u << 8,
    VULTRA_SDK_CAP_BC_TEXTURES = 1u << 9,
    VULTRA_SDK_CAP_DEPTH_STENCIL_READBACK = 1u << 10,
    VULTRA_SDK_CAP_PRESENT_OVERLAY = 1u << 11,
    VULTRA_SDK_CAP_D3D9_SUBSET_TRANSLATION = 1u << 12,
    VULTRA_SDK_CAP_CROSS_GPU_HANDOFF = 1u << 13,
    VULTRA_SDK_CAP_LIVE_DEPTH_REPLACEMENT = 1u << 14,
    // Chained replay: draw N output feeds draw N+1, optionally across GPUs
    // through host memory (vultra_sdk_replay_chain).
    VULTRA_SDK_CAP_CHAINED_CROSS_GPU_HANDOFF = 1u << 15
};

typedef struct VultraSdkCapabilities {
    // Must be set by the caller to sizeof(VultraSdkCapabilities).
    uint32_t struct_size;
    uint32_t flags;
    uint32_t max_render_targets;
    uint32_t max_texture_slots;
    uint32_t max_sampler_slots;
    uint32_t max_vertex_bindings;
    uint32_t max_external_input_locations;
    uint32_t max_vs_constant_buffers;
    uint32_t max_ps_constant_buffers;
    uint32_t max_sequence_draws;
    uint32_t general_d3d_translation;
    uint32_t live_multi_gpu_game_rendering;
    uint32_t production_overlay;
    uint32_t stable_api;
    uint32_t reserved[4];
} VultraSdkCapabilities;

// Returns the SDK version. The ABI field is the layout version of the structs
// and functions in this header.
VULTRA_SDK_API VultraSdkVersion vultra_sdk_version(void);

// Returns a static "major.minor.patch" string.
VULTRA_SDK_API const char* vultra_sdk_version_string(void);

// Fills the capability/limit report. `out->struct_size` must be set to
// sizeof(VultraSdkCapabilities) by the caller. Returns 0 on success and -1 on
// failure (see vultra_sdk_last_error).
VULTRA_SDK_API int vultra_sdk_capabilities(VultraSdkCapabilities* out);

// Writes the capability report as JSON into `buffer` (NUL-terminated when
// `size` is non-zero). Returns the number of bytes required excluding the NUL
// terminator, or -1 on failure. A `buffer` of NULL/0 measures the size.
VULTRA_SDK_API int vultra_sdk_capabilities_json(char* buffer, size_t size);

// Last error message for the calling thread, or an empty string.
VULTRA_SDK_API const char* vultra_sdk_last_error(void);

// Replay flags for VultraSdkReplayOptions::flags.
enum VultraSdkReplayFlag {
    // Translate the captured DXBC through the configured external backend
    // instead of the hand-written shader paths.
    VULTRA_SDK_REPLAY_EXTERNAL_BACKEND = 1u << 0,
    // Accept coverage-only edge mismatches (documented rasterizer tie-break).
    VULTRA_SDK_REPLAY_EDGE_TOLERANCE = 1u << 1,
    // Accept sub-texel interpolation ties between adjacent colors.
    VULTRA_SDK_REPLAY_INTERPOLATION_TOLERANCE = 1u << 2
};

typedef struct VultraSdkReplayOptions {
    // Must be set by the caller to sizeof(VultraSdkReplayOptions).
    uint32_t struct_size;
    // Vulkan GPU index (see vultra_bench --list-gpus); -1 selects the first
    // usable GPU.
    int32_t gpu_index;
    // 0 or 1: enable Vulkan validation layers.
    uint32_t validation;
    // Split-frame row bands; 1 replays the whole draw on one GPU.
    uint32_t tile_count;
    // GPU indices used round-robin for split-frame tiles. Ignored when
    // tile_count is 1.
    uint32_t gpu_count;
    int32_t gpu_indices[8];
    uint32_t flags;
    uint32_t reserved[4];
} VultraSdkReplayOptions;

typedef struct VultraSdkReplayResult {
    // Must be set by the caller to sizeof(VultraSdkReplayResult).
    uint32_t struct_size;
    int32_t success;
    int32_t pixels_match;
    int32_t depth_match;
    int32_t stencil_match;
    int32_t validation_clean;
    uint32_t mismatched_pixels;
    uint32_t max_delta;
    uint32_t validation_error_count;
    uint32_t tile_count;
    uint64_t rendered_checksum;
    uint64_t reference_checksum;
    uint64_t depth_rendered_checksum;
    uint64_t depth_reference_checksum;
    uint64_t stencil_rendered_checksum;
    uint64_t stencil_reference_checksum;
    uint32_t reserved[4];
    char error[256];
} VultraSdkReplayResult;

// Replays one captured D3D11 draw through Vulkan and compares it with the
// captured render target (and captured depth/stencil when present).
//
// `capture_dir` is required. `shader_dir` is required when the external
// backend flag is set. `options` may be NULL for defaults (first GPU, no
// validation, one tile, no external backend). `result->struct_size` must be
// set by the caller. Returns 0 when the replay ran (inspect result->success)
// and -1 for invalid arguments or an internal failure (see
// vultra_sdk_last_error). Experimental: the same one-title limits as the CLI.
VULTRA_SDK_API int vultra_sdk_replay_captured_draw(
    const char* capture_dir, const char* shader_dir,
    const VultraSdkReplayOptions* options, VultraSdkReplayResult* result);

typedef struct VultraSdkSequenceOptions {
    // Must be set by the caller to sizeof(VultraSdkSequenceOptions).
    uint32_t struct_size;
    int32_t gpu_index;
    uint32_t validation;
    // GPU indices assigned round-robin to the draws (or chains). Empty means
    // gpu_index for every draw.
    uint32_t gpu_count;
    int32_t gpu_indices[8];
    // 0 or 1: replay interleaved render targets with one color/depth feed per
    // resource instead of requiring a single target group.
    uint32_t multi_group;
    uint32_t flags;
    uint32_t reserved[4];
} VultraSdkSequenceOptions;

typedef struct VultraSdkSequenceResult {
    // Must be set by the caller to sizeof(VultraSdkSequenceResult).
    uint32_t struct_size;
    int32_t success;
    int32_t final_match;
    int32_t validation_clean;
    uint32_t draw_count;
    uint32_t matched_draws;
    uint32_t target_groups;
    uint32_t applied_clears;
    uint32_t skipped_clears;
    uint32_t unhandled_events;
    uint32_t validation_error_count;
    uint64_t final_rendered_checksum;
    uint64_t final_reference_checksum;
    uint32_t reserved[4];
    char error[256];
} VultraSdkSequenceResult;

// Replays a captured frame range draw by draw (chaining each target's rendered
// image and depth into the next draw, applying between-draw clears).
//
// `capture_dir` is required, `shader_dir` is required with the external
// backend flag, and `image_path` may be NULL (no image export). `options` may
// be NULL for defaults (first GPU, no validation, one target group, no
// external backend). `result->struct_size` must be set by the caller. Returns
// 0 when the sequence ran (inspect result->success) and -1 for invalid
// arguments or an internal failure. Experimental.
VULTRA_SDK_API int vultra_sdk_replay_frame_sequence(
    const char* capture_dir, const char* shader_dir, const char* image_path,
    const VultraSdkSequenceOptions* options, VultraSdkSequenceResult* result);

// Flags for VultraSdkChainOptions::flags.
enum VultraSdkChainFlag {
    // Translate the captured DXBC through the configured external backend.
    VULTRA_SDK_CHAIN_EXTERNAL_BACKEND = 1u << 0
};

typedef struct VultraSdkChainOptions {
    // Must be set by the caller to sizeof(VultraSdkChainOptions).
    uint32_t struct_size;
    // GPU that renders the first draw.
    int32_t first_gpu_index;
    // GPU that renders the second draw from the host-memory intermediate.
    // -1 skips the cross-GPU half (use with chain2_capture_dir for a same-GPU
    // multi-hop chain).
    int32_t second_gpu_index;
    // Optional third draw: the second draw's output becomes its before image.
    const char* chain2_capture_dir;
    // Optional fourth draw, continuing from the third draw's output.
    const char* chain3_capture_dir;
    // Optional fifth draw, continuing from the fourth draw's output.
    const char* chain4_capture_dir;
    // Optional sixth draw, continuing from the fifth draw's output.
    const char* chain5_capture_dir;
    uint32_t flags;
    uint32_t reserved[4];
} VultraSdkChainOptions;

typedef struct VultraSdkChainResult {
    // Must be set by the caller to sizeof(VultraSdkChainResult).
    uint32_t struct_size;
    // First draw rendered and matched its captured reference.
    int32_t chain_match;
    // Second draw, rendered on the other GPU, matched its captured reference.
    int32_t cross_match;
    // Second and third hops on the other GPU matched their captured references.
    int32_t cross_chain2_match;
    int32_t cross_chain3_match;
    // Fourth hop on the other GPU matched its captured reference.
    int32_t cross_chain4_match;
    // Fifth hop on the other GPU matched its captured reference.
    int32_t cross_chain5_match;
    // The intermediate survived the host-memory round trip exactly.
    int32_t host_round_trip_match;
    // Second hop matched its captured reference (0 when not requested).
    int32_t chain2_match;
    // Third hop matched its captured reference (0 when not requested).
    int32_t chain3_match;
    // Fourth hop matched its captured reference (0 when not requested).
    int32_t chain4_match;
    // Fifth hop matched its captured reference (0 when not requested).
    int32_t chain5_match;
    uint32_t first_flag_value;
    uint32_t cross_flag_value;
    uint32_t reserved[4];
    char error[256];
} VultraSdkChainResult;

// Chained cross-GPU replay: renders `first_capture_dir` on
// options->first_gpu_index, reads the result to host memory, uploads it to a
// second D3D11 device on options->second_gpu_index and renders
// `second_capture_dir` there against its captured reference.
//
// `shader_dir` is required when VULTRA_SDK_CHAIN_EXTERNAL_BACKEND is set.
// `options` may be NULL (GPUs 0 and 1, external backend off).
// `result->struct_size` must be set by the caller. Returns 0 when the chain
// ran (inspect chain_match/cross_match) and -1 for invalid arguments or an
// internal failure (see vultra_sdk_last_error). Experimental: the chain is
// validated on this machine only and shared handles cannot cross adapters, so
// the intermediate moves through host memory.
VULTRA_SDK_API int vultra_sdk_replay_chain(
    const char* first_capture_dir, const char* second_capture_dir,
    const char* shader_dir, const VultraSdkChainOptions* options,
    VultraSdkChainResult* result);

typedef struct VultraSdkGpuInfo {
    // Must be set by the caller to sizeof(VultraSdkGpuInfo).
    uint32_t struct_size;
    uint32_t index;
    uint32_t vendor_id;
    uint32_t device_id;
    // VkPhysicalDeviceType value (0 other, 1 integrated, 2 discrete, ...).
    uint32_t device_type;
    uint32_t api_version;
    uint32_t driver_version;
    uint32_t usable;
    uint64_t device_local_memory;
    uint64_t total_memory;
    char name[128];
    char vendor[64];
    char driver[128];
    uint32_t reserved[4];
} VultraSdkGpuInfo;

// Writes tightly packed RGBA8 pixels to a 32-bit BMP (the same format as
// --draw-replay-image). Returns 0 on success and -1 on failure.
VULTRA_SDK_API int vultra_sdk_write_bmp(const char* path, uint32_t width,
                                         uint32_t height, const uint8_t* rgba);

// Describes a single-draw capture directory (manifest fields plus which
// expected files are present) as JSON, with the same measure/truncate
// semantics as the other JSON entry points. Returns the required length, or -1
// when the directory has no readable manifest.
VULTRA_SDK_API int vultra_sdk_describe_capture_json(const char* capture_dir,
                                                    char* buffer, size_t size);

typedef struct VultraSdkLiveSharedOptions {
    // Must be set by the caller to sizeof(VultraSdkLiveSharedOptions).
    uint32_t struct_size;
    int32_t gpu_index;
    uint32_t validation;
    // Run the ABI-7 depth case (color/flag/before/KMT depth textures).
    uint32_t depth_live;
    // Also create a reference texture and call the reference export.
    uint32_t depth_reference;
    // Seed the shared before texture with non-capture content (a control).
    uint32_t poison_before;
    uint32_t flags;
    uint32_t reserved[4];
} VultraSdkLiveSharedOptions;

typedef struct VultraSdkLiveSharedResult {
    // Must be set by the caller to sizeof(VultraSdkLiveSharedResult).
    uint32_t struct_size;
    int32_t success;
    int32_t reference_match;
    int32_t flag_match;
    int32_t validation_clean;
    uint32_t mismatched_bytes;
    uint32_t max_delta;
    uint32_t validation_error_count;
    uint32_t reserved[4];
    char error[256];
} VultraSdkLiveSharedResult;

// Runs the live-shared round-trip harness: shared D3D11 textures are created
// and the live renderer (vultra_live_render.dll) is called through its ABI, then
// the shared target is read back and compared with the capture. Requires the
// helper next to the executable. Returns 0 when the harness ran (inspect
// result->success) and -1 for invalid arguments.
VULTRA_SDK_API int vultra_sdk_replay_live_shared(
    const char* capture_dir, const char* shader_dir,
    const VultraSdkLiveSharedOptions* options, VultraSdkLiveSharedResult* result);

typedef struct VultraSdkShaderResult {
    // Must be set by the caller to sizeof(VultraSdkShaderResult).
    uint32_t struct_size;
    int32_t success;
    uint32_t instruction_count;
    uint32_t spirv_bytes;
    uint32_t reserved[4];
    char error[256];
} VultraSdkShaderResult;

// Translates a D3D9 shader token stream (vs/ps 2_0 or 3_0 subset) to SPIR-V and
// copies it into `spirv` (up to `spirv_capacity`; `spirv` may be NULL).
// result->spirv_bytes always receives the full module size. Returns 0 when the
// translation ran (inspect result->success) and -1 for invalid arguments.
VULTRA_SDK_API int vultra_sdk_translate_d3d9_shader(
    const uint8_t* bytecode, size_t bytecode_size, uint32_t pixel_stage,
    uint8_t* spirv, size_t spirv_capacity, VultraSdkShaderResult* result);

// Reads the captured post-draw render target of a single-draw capture as
// tightly packed RGBA8 pixels into `buffer` (up to `capacity` bytes; `buffer`
// may be NULL). Returns the required size, or -1 on failure (the pixel size is
// validated against the manifest).
VULTRA_SDK_API int vultra_sdk_read_capture_pixels(const char* capture_dir,
                                                 uint32_t target,
                                                 uint8_t* buffer,
                                                 size_t capacity);

// Enumerates the Vulkan GPUs. With `gpus == NULL` it stores the GPU count in
// `count`. Otherwise up to `capacity` entries are filled (each entry's
// struct_size must be set) and `count` receives the number written. Returns 0
// on success and -1 on failure.
VULTRA_SDK_API int vultra_sdk_enumerate_gpus(VultraSdkGpuInfo* gpus,
                                             uint32_t capacity,
                                             uint32_t* count);

// Validates a captured frame range and writes the JSON report (frame.txt plus
// every draw manifest and RTV before/after chain) into `buffer`, truncated and
// NUL-terminated when `size` is too small. Returns the required length, or -1
// on failure. `buffer == NULL, size == 0` measures the size.
VULTRA_SDK_API int vultra_sdk_validate_frame_capture_json(
    const char* capture_dir, char* buffer, size_t size);

#ifdef __cplusplus
} // extern "C"
#endif

#endif // VULTRA_SDK_H
