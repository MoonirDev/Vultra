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

Limits reported by the ABI: 4 render targets, 4 texture slots, 4 sampler slots,
16 vertex bindings, 4 external VS input locations, 4 VS and 1 PS constant
buffers.

## Sample

`examples/sdk/sdk_info.cpp` builds as `vultra_sdk_info`:

```text
Vultra SDK 0.1.0 (ABI 1)
{"sdk_version":"0.1.0","abi":1,"experimental":true,...}
```

## Tests

`tests/vultra_tests.cpp` (`sdk_capability_report`) checks the version fields,
the capability flags, the limits, the not-implemented fields, the
`struct_size` and null-pointer failures, the JSON content and the truncated
buffer behavior. Suite: 170 tests, 0 failures.
