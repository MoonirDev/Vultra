# Vultra SDK (ABI 1)

Status: experimental. The first public SDK surface is a versioned C ABI that
reports what this build can do and its limits. It does not yet expose draw
capture or replay calls; those remain internal CLI paths.

## Header

`src/include/vultra/sdk/vultra_sdk.h`

- Version macros: `VULTRA_SDK_VERSION_MAJOR/MINOR/PATCH` (0.1.0) and
  `VULTRA_SDK_ABI_VERSION` (1).
- `VultraSdkVersion vultra_sdk_version(void)` and
  `const char* vultra_sdk_version_string(void)`.
- `int vultra_sdk_capabilities(VultraSdkCapabilities* out)`: the caller sets
  `out->struct_size = sizeof(VultraSdkCapabilities)`; returns 0 on success and
  -1 on failure.
- `int vultra_sdk_capabilities_json(char* buffer, size_t size)`: writes the
  report as JSON (truncated and NUL-terminated when `size` is too small) and
  returns the required length; `buffer=NULL, size=0` measures it.
- `const char* vultra_sdk_last_error(void)`: thread-local error text.
- `int vultra_sdk_replay_captured_draw(const char* capture_dir, const char*
  shader_dir, const VultraSdkReplayOptions* options, VultraSdkReplayResult*
  result)`: replays one captured D3D11 draw through Vulkan and compares it with
  the captured render target, depth and stencil. `options` may be NULL for
  defaults; it selects the GPU index, validation, split-frame tile count and
  tile GPU list, and the external-backend flag (which requires `shader_dir`).
  Returns 0 when the replay ran (inspect `result->success`) and -1 for invalid
  arguments or an internal failure. `VULTRA_SDK_REPLAY_EDGE_TOLERANCE` and
  `VULTRA_SDK_REPLAY_INTERPOLATION_TOLERANCE` in `options->flags` enable the
  documented comparison tolerances (coverage ties and sub-texel
  interpolation ties); the strict fields are still reported.
- `int vultra_sdk_replay_live_shared(const char* capture_dir, const char*
  shader_dir, const VultraSdkLiveSharedOptions* options, VultraSdkLiveSharedResult*
  result)`: runs the live-shared round-trip harness (shared D3D11 textures plus
  the live renderer ABI). Options select the GPU index, validation, the ABI-7
  depth case, the reference export and the poisoned-before control; the result
  reports success, reference/flag match, validation cleanliness, mismatched
  bytes and delta.
- `int vultra_sdk_translate_d3d9_shader(const uint8_t* bytecode, size_t
  bytecode_size, uint32_t pixel_stage, uint8_t* spirv, size_t spirv_capacity,
  VultraSdkShaderResult* result)`: translates a D3D9 shader token stream with the
  subset translator and copies the module into the caller buffer (capacity may
  be zero to measure; `result->spirv_bytes` always reports the full size).
- `int vultra_sdk_describe_capture_json(const char* capture_dir, char* buffer,
  size_t size)`: describes a single-draw capture directory (every manifest
  key/value plus which expected files are present) as JSON with the same
  measure/truncate semantics; -1 when the manifest is unreadable.
- `int vultra_sdk_read_capture_pixels(const char* capture_dir, uint32_t
  target, uint8_t* buffer, size_t capacity)`: reads the captured post-draw
  render target (RGBA8, validated against the manifest extent) into the caller
  buffer; returns the required size (-1 on failure).
- `int vultra_sdk_enumerate_gpus(VultraSdkGpuInfo* gpus, uint32_t capacity,
  uint32_t* count)`: enumerates the Vulkan GPUs. With `gpus == NULL` it stores
  the count; otherwise it fills up to `capacity` entries (each `struct_size`
  must be set) with index, vendor/device IDs, device type, API/driver
  versions, usability, memory and name/vendor/driver strings.
- `int vultra_sdk_replay_frame_sequence(const char* capture_dir, const char*
  shader_dir, const char* image_path, const VultraSdkSequenceOptions* options,
  VultraSdkSequenceResult* result)`: replays a captured frame range draw by
  draw with per-target color/depth feeds and between-draw clears.
  `VultraSdkSequenceOptions` selects GPU indices (round-robin), validation,
  multi-group mode and the external backend; `VultraSdkSequenceResult` reports
  success/final match/validation cleanliness, draw counts, target groups,
  applied/skipped clears, unhandled events, validation errors, final checksums
  and fixed error text. `image_path` may be NULL.

All structs are C-compatible and carry `struct_size`/reserved fields for future
versions. The export macro is empty for the static library and switches to
`__declspec(dllexport/dllimport)` when built as `VULTRA_SDK_SHARED`.

## Capability report

The flags describe features that exist in this build. They are experimental
unless documented otherwise:

```text
gpu_enumeration, d3d11_draw_capture, captured_draw_replay,
frame_sequence_replay, multi_group_sequence, split_frame_replay,
multi_gpu_replay, external_dxbc_backend, mrt_replay, bc_textures,
depth_stencil_readback, present_overlay
```

Explicitly reported as not implemented: general D3D8-12/OpenGL translation,
live multi-GPU game rendering, a production overlay and a stable API.

Limits reported by the ABI: 4 render targets, 8 texture slots, 4 sampler slots,
16 vertex bindings, 4 external VS input locations, 4 VS and 1 PS constant
buffers.

## Cross-GPU handoff

The per-draw cross-GPU handoff is an ABI capability (`cross_gpu_handoff`): a
captured draw renders on one GPU into a shared texture that another adapter can
consume. Chained replay (`vultra_sdk_replay_chain`) is reported separately as
`chained_cross_gpu_handoff`; `live_multi_gpu_game_rendering` stays `false`
because a chain of captured draws is not a running game frame.

A *chained* cross-GPU handoff was validated experimentally in the benchmark
harness, not (yet) through a C ABI entry point:

```text
vultra_bench --translation-live-shared --draw-capture-dir <draw N>
  --draw-replay-external-backend --draw-replay-shader-dir <shaders>
  --translation-live-shared-flag
  --live-shared-chain-dir <draw N+1> --live-shared-second-gpu <adapter>
```

Draw N renders on the primary adapter, its output is read through host memory,
and draw N+1 renders on a second D3D11 device. Both directions (AMD -> NVIDIA
and NVIDIA -> AMD) validate exactly. Shared NT handles cannot cross adapters,
so the host-memory hop is required.

The chain is exposed through the C ABI as:

```c
VultraSdkChainOptions options = { sizeof(options), first_gpu, second_gpu,
                                  VULTRA_SDK_CHAIN_EXTERNAL_BACKEND, {0}, {0} };
VultraSdkChainResult result = { sizeof(result) };
vultra_sdk_replay_chain(first_capture, second_capture, shader_dir,
                        &options, &result);
```

`result.chain_match` is the first draw's exact match, `result.cross_match`
the second draw's match on the other GPU, and `result.host_round_trip_match`
records that the intermediate survived the host-memory hop exactly. It is
still an experimental capability (`live_multi_gpu_game_rendering` stays
`false`) because it validates chained draws, not a whole game frame.

## Sample

`examples/sdk/sdk_info.cpp` builds as `vultra_sdk_info`:

```text
Vultra SDK 0.1.0 (ABI 1)
{"sdk_version":"0.1.0","abi":1,"experimental":true,...}
Vulkan GPUs: 4
[0] AMD Radeon RX 6500 XT (AMD) type=2 memory=4.0 GiB usable=1
[1] NVIDIA GeForce RTX 5060 (NVIDIA) type=2 memory=7.7 GiB usable=1
[2] AMD Radeon(TM) Graphics (AMD) type=1 memory=10.4 GiB usable=1
[3] NVIDIA GeForce RTX 3050 (NVIDIA) type=2 memory=7.9 GiB usable=1
```

`examples/sdk/sdk_replay.cpp` builds as `vultra_sdk_replay`:

```text
vultra_sdk_replay <capture-dir> [shader-dir] [gpu-index]
success=1 pixels_match=1 depth_match=1 stencil_match=1 mismatched=0
max_delta=0 validation_errors=0
rendered=062c7872e145356d reference=062c7872e145356d
```

`examples/sdk/sdk_sequence.cpp` builds as `vultra_sdk_sequence`
(`VULTRA_SDK_MULTI_GROUP=1` enables multi-group mode):

```text
vultra_sdk_sequence <capture-dir> [shader-dir] [gpu-index ...]
10-draw chain, 3 GPUs:
  success=1 final_match=1 validation_clean=1 draws=10/10 groups=1 skipped_clears=1
  final_rendered=062c7872e145356d final_reference=062c7872e145356d
600-605, multi-group, 2 GPUs:
  success=1 final_match=1 draws=6/6 groups=2
  final_rendered=d3bee66eb0f86325 final_reference=d3bee66eb0f86325
```

## Tests

`tests/vultra_tests.cpp` (`sdk_capability_report`, `sdk_replay_entry_point`,
`sdk_sequence_entry_point`, `sdk_gpu_enumeration`) checks the version fields, capability flags,
limits, not-implemented fields, `struct_size` and null-pointer failures, JSON
content and truncated buffers, and the two replay entry points' argument
validation plus error propagation for a nonexistent capture, and the GPU
enumeration count/fill/short-buffer/struct_size behavior. Suite: 173 tests,
0 failures.
