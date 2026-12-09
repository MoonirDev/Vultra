# Agent 10 review — T-124 non-indexed indirect instanced replay

## Scope

Independent review of the non-indexed `DrawInstancedIndirect` extension to
T-124 at HEAD `e916567` ("Archive non-indexed indirect instanced replay
evidence") and source commit `a087925` ("Add non-indexed indirect instanced
draw replay"). The tree was clean. The archived reports carry
`Vultra 0.1.0 (Release, build 2026-12-09T13:03:44Z a087925ecd6b)`; a fresh
rebuild from HEAD reports `...2026-12-09T13:08:36Z e9165679f386`. `e916567`
changes only archived evidence, so the code under review is `a087925`. No
source code was modified by this review.

Reviewed:

- `src/apps/d3d11_test_app.cpp`: `--instanced-indirect-vertices`, the 16-byte
  `D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS` buffer `{6,3,0,0}`,
  `DrawInstancedIndirect` and the absence of an index buffer.
- `src/translate/device_wrapper.hpp`: 16-byte non-indexed argument readback,
  manifest derivation (`vertex_count`, `start_vertex`, `instances`,
  `start_instance`, `indirect`, `indirect_bytes`), indirect type strings,
  `VULTRA_DRAW_FULL_MIN_INSTANCES` filtering and bounds checking.
- `src/translate/shader_probe.cpp` and
  `src/include/vultra/translate/shader_probe.hpp`: loader acceptance of
  `type=DrawInstancedIndirect`, 16-byte argument validation against the
  manifest, `start_vertex` requirement, `--instanced-replay-vertex-count`
  patching, indirect buffer creation/upload/cleanup,
  `vkCmdDrawIndirect(...,1,16)`, report fields and direct/indexed regressions.
- `src/include/vultra/vulkan/loader.hpp`: `vkCmdDrawIndirect` loading.
- `src/cli/main.cpp`: `--instanced-replay-vertex-count` help and validation.
- `tests/vultra_tests.cpp`: report-shape and rejection/override tests.
- `docs/INSTANCED_REPLAY.md`, `TASKS.md`, `BENCHMARKS.md`, `CHANGELOG.md`,
  `PROJECT_STATE.md`, `docs/GOAL_STATUS.md`, `KNOWN_ISSUES.md` (K-059) and
  `ARCHITECTURE.md`.
- `docs/benchmarks/2026-12-08-instanced-replay-*`, including the four refreshed
  direct/indexed/indexed-indirect report sets and the six new non-indexed
  indirect reports.

The reviewed feature remains the synthetic immediate-context probe: six
vertices, three instances, one 16-byte non-indexed argument record at offset 0,
640x360 `R8G8B8A8_UNORM`, no vertex buffer, index buffer, constant-buffer data,
texture, depth, blending or MSAA. It is not multiple indirect records,
arbitrary argument values, per-instance vertex data, a real-game draw or
deferred-context capture.

## Verification

### Build, tests and provenance

- Clean tree at `e9165679f38665f6b788b1a84314fde846f89168`.
- `scripts/build.ps1 -Configuration Release -RunTests` rebuilt all 59 targets
  with `/W4 /permissive- /utf-8 /WX` and passed CTest **1/1** in 2.50 s.
- `build\bin\vultra_tests.exe` → **109 test(s), 0 failure(s)**, exit 0.
- `vultra_bench --list-gpus` reports build `e9165679f386`; GPUs 0/1/2 enumerate
  as RTX 5060, RTX 3050 and AMD Radeon(TM) Graphics, all benchmark-usable.
- The archived reports use `a087925`; `git show e916567` contains only evidence
  and no source change, so the archived build is the reviewed source.

### Fresh captures

I staged `d3d11.dll`, `dxgi.dll` and `d3dcompiler_47.dll` from `build\bin` in
fresh directories and ran `vultra_d3d11_app` with fresh empty
`VULTRA_DRAW_FULL_DIR` values. All four modes exited 0. Their manifests are
byte-identical to the archived manifests:

| Mode | Manifest SHA-256 | Files |
|---|---|---|
| `--instanced` | `7A866757F162A4D3CF58CD981479DC0ABE9F87F6783233452BD2D2CA39A2A195` | no VB/IB |
| `--instanced-indexed` | `73F7FBC0FFEC1A434CBDA0B26DEB0C1EC9AA454AE738CC0E57B3376BFECFBE55` | 12-byte `ib.bin` |
| `--instanced-indirect` | `50221EF778A165C8EFFF48CE34E25ACC97D6CC38224F297AC1CEA922DCD2B61B` | 20-byte args |
| `--instanced-indirect-vertices` | `BAAD8458DA4585052D4E78FBBC5D468EE68252887AE1A4DBC8FCE45F8058B265` | 16-byte args, no `ib.bin` |

The non-indexed indirect manifest records `type=DrawInstancedIndirect`,
`vertex_count=6`, `start_vertex=0`, `instances=3`, `start_instance=0`,
`indirect=1`, `indirect_bytes=16`, `stride=0`, `vb_bytes=0`, `ib_format=0`,
`ib_bytes=0`, `input_elements=0`, `rtv_format=28`, 640x360, `rtv_samples=1`,
`depth=0`, `blend=0`, `cull=1`, `fill=3`, `texture_ok=0`, `stencil=0`,
`sample_mask=4294967295`, `vs=0x0 ps=0x0`. `indirect_args.bin` is exactly
16 bytes containing `06 00 00 00 03 00 00 00 00 00 00 00 00 00 00 00`
(SHA-256 `C79C9C7263FCD152BA06B0E318A7A6FE135FA54EA22CE55CD3B277CF0E1AA3CC`).
There is no `ib.bin`; the loader does not request one for this type.

`rtv_after.bin` is 921,600 bytes, FNV-1a `0xb4475d7c25a9e625`, SHA-256
`0962150A709FC94FEC525345055C80B28E22EDE282D15A3B10F327035C5082D0`;
`rtv_before.bin` is uniformly black (0 non-black pixels of 230,400).

`VULTRA_DRAW_FULL_MIN_INSTANCES=3` captured the three-instance non-indexed
indirect draw with the same 9 files; `=4` produced no manifest and no capture
files in a fresh directory while the app still exited 0 and wrote its direct
output. The filter uses the instance count read from the 16-byte argument
buffer.

### Replay and controls

All runs used `--translation-instanced-replay --validation`. Base matrix after
rebuilding from HEAD:

| Mode | GPUs | Exit | Outcome | Mismatch | Max delta | Checksum | Validation |
|---|---|---:|---|---:|---:|---|---:|
| DrawInstanced | 5060 / 3050 / AMD | 0 | validated | 0 | 0 | `0xb4475d7c25a9e625` | 0 errors |
| DrawIndexedInstanced | 5060 / 3050 / AMD | 0 | validated | 0 | 0 | `0xb4475d7c25a9e625` | 0 errors |
| DrawIndexedInstancedIndirect | 5060 / 3050 / AMD | 0 | validated | 0 | 0 | `0xb4475d7c25a9e625` | 0 errors |
| DrawInstancedIndirect | 5060 / 3050 / AMD | 0 | validated | 0 | 0 | `0xb4475d7c25a9e625` | 0 errors |

Controls (all with validation, zero errors):

| Control | Scope | Exit | Result |
|---|---|---:|---|
| `--instanced-replay-instances 2` | all four modes, GPU 0 | 3 | `instanced-replay-mismatch`, 43,200 px, max 255, rendered `0x03d27ef23d6d19a5` |
| `--instanced-replay-index-count 3` | indexed indirect, GPU 0 | 3 | mismatch, 64,800 px, max 255, rendered `0x7d324d5de2603b15` |
| `--instanced-replay-vertex-count 3` | non-indexed indirect, GPU 0 | 3 | mismatch, 64,800 px, max 255, rendered `0x7d324d5de2603b15` |
| `--instanced-replay-start 1` | all four modes, GPU 0 | 0 | exact, 0 mismatches |
| `--instanced-replay-start 1` | non-indexed indirect, GPUs 1/2 | 0 | exact, 0 mismatches |
| `--instanced-replay-index-count 3` | non-indexed indirect, GPU 0 | 3 | `instanced-replay-failed`, index-count override requires an index-indirect capture |
| `--instanced-replay-vertex-count 3` | indexed indirect, GPU 0 | 3 | `instanced-replay-failed`, vertex-count override requires a non-indexed indirect capture |
| CLI `instances` 0/1025, `start` 1025, `vertex-count` 0/7 | non-indexed indirect | 2 | CLI invalid |

The non-indexed indirect report exposes `draw_type=DrawInstancedIndirect`,
`indirect=true`, `indirect_bytes=16`, `vertex_count=6`, `start_vertex=0`,
`instance_count=3`, `start_instance=0`, `index_count=0` and
`pixels_match=true`. The vertex-count=3 control report shows `vertex_count=3`
and 64,800 mismatched pixels. The start=1 control report shows
`start_instance=1` with the exact checksum. All control runs in the table were
repeated against the rebuilt `e916567` binary with the same results.

### Loader rejection and bounds

Fresh mutations of the valid 16-byte capture:

| Mutation | Exit | Reason |
|---|---:|---|
| remove `start_vertex` | 2 | `missing required fields` |
| truncate `indirect_args.bin` to 8 or 12 bytes | 2 | `missing or has the wrong size` |
| grow `indirect_args.bin` to 20 bytes | 2 | `missing or has the wrong size` |
| change argument `startVertex` to 1 while manifest says 0 | 2 | `does not match the manifest draw arguments` |
| manifest `indirect=0` | 2 | `indirect capture requires indirect=1 and a 16/20-byte argument buffer` |
| manifest `indirect_bytes=20` | 2 | same |
| manifest `start_vertex=1` with matching args | 2 | `requires exactly six vertices and start_vertex 0` |
| direct `DrawInstanced` manifest with `indirect=1` | 2 | `indirect flag does not match the draw type` |
| manifest `instances=1025` with matching args | 3 | `instanced replay instance count is out of range` |

The hook's `ReadBufferBytes` (`device_wrapper.hpp:345-379`) checks
`desc.ByteWidth < offset || desc.ByteWidth - offset < bytes` before the staging
copy, so a 16-byte read from a 16-byte buffer at offset 0 is in bounds. The
loader uses fixed filenames under the capture directory; no manifest value is
used as a path. `ReadText` caps the manifest at 16 MiB and `ReadFile` caps
binary files at 64 MiB. A `vs=0junk` mutation still replays exactly (see Low 3);
this is the pre-existing `zero_hash` suffix gap, not an argument-path issue.

### Code inspection

- **D3D layout.** `D3D11_DRAW_INSTANCED_INDIRECT_ARGS` is
  `{VertexCountPerInstance, InstanceCount, StartVertexLocation,
  StartInstanceLocation}`, four `UINT`s (16 bytes), matching
  `VkDrawIndirectCommand` field-for-field. The app's `UINT args[4] = {6,3,0,0}`
  is created with `D3D11_USAGE_DEFAULT`, `BindFlags=0`,
  `MiscFlags=D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS` and initial data, and the
  draw is `DrawInstancedIndirect`. The proxy reads exactly 16 bytes and maps
  `values[0..3]` to `vertex_count`, `instance_count`, `start_vertex` and
  `start_instance`; the indexed 20-byte mapping is unchanged. The hook passes
  the D3D offset through to `ReadBufferBytes`, but the probe exercises offset 0
  only (documented).
- **No index-buffer assumption.** For non-indexed indirect, `indexed` is false,
  so the manifest writer leaves `index_count=0`, `ib_format=0`, `ib_bytes=0` and
  writes no `ib.bin`; the loader requires `ib_bytes=0`/`ib_format=0`, does not
  read `ib.bin`, and `RenderSpirv` creates no index buffer. The replay binds a
  vertex buffer (the shared dummy stream) but no index buffer.
- **Argument validation.** `RunCapturedInstancedReplay` accepts
  `DrawInstancedIndirect`, computes `expected_indirect_bytes` as 16 for
  non-indexed and 20 for indexed, requires `indirect=1` and the exact byte
  count, reads the file, and compares the recorded words against
  `{vertex_count, instances, start_vertex, start_instance}` (indexed:
  `{index_count, instances, start_index, base_vertex, start_instance}`). It
  requires six vertices and `start_vertex=0` for non-indexed captures and
  rejects `vertex_count_override` outside `1..captured` or on any indexed/direct
  capture. All argument-field mutations above fail closed.
- **Indirect buffer and draw.** `RenderSpirv` creates the buffer only when
  `indirect_args` is non-empty, with `VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT` and
  host-visible/coherent memory, maps and copies exactly 16 bytes, and in the
  non-indexed branch calls
  `vkCmdDrawIndirect(command_buffer, buffer, 0, 1, sizeof(VkDrawIndirectCommand))`
  — offset 0, one draw, stride 16. The indexed branch still calls
  `vkCmdDrawIndexedIndirect(...,1,sizeof(VkDrawIndexedIndirectCommand))`
  (stride 20). The push-constant base is `first_instance`, and the shader uses
  `gl_InstanceIndex - pc.baseInstance`, matching zero-based `SV_InstanceID`.
- **Cleanup.** The indirect allocation is destroyed in the shared `destroy()`
  lambda and in the buffer/image creation failure path; every error return
  after buffer creation calls `destroy()`. The success path frees the command
  buffer, fence and descriptor pool before `destroy()`. `vkDestroyBuffer` /
  `vkFreeMemory` are null-safe. No leak or double-free was found.
- **Feature support.** `gpu_info.cpp` queries `drawIndirectFirstInstance` and
  `Device::Create` enables it only when supported. Nonzero `firstInstance`
  replay is documented as a control that requires the feature; all three test
  GPUs support it, and start=1 is exact with zero validation errors.
- **Direct/indexed regression.** The new parameter is appended last with a
  default; the non-instanced call sites keep the default `vkCmdDraw` /
  `vkCmdDrawIndexed` branches. Fresh direct and indexed captures replay exactly
  on all three GPUs.

### Documentation

`docs/INSTANCED_REPLAY.md` correctly limits the claim to synthetic probes,
documents the 16-byte `DrawInstancedIndirect` record, the
`vkCmdDrawIndirect(...,16)` mapping, the controls, the start=1 equivalence and
the remaining gaps. K-059, `TASKS.md` T-124/T-094, `BENCHMARKS.md` T-124,
`CHANGELOG.md`, `PROJECT_STATE.md`, `docs/GOAL_STATUS.md` and
`ARCHITECTURE.md` all now say multiple indirect argument records,
arbitrary/per-instance index buffers, per-instance data, real-game draws and
deferred-context capture remain open. The evidence table matches the archived
reports. The only wording issue found is that the design doc says the
instances/vertex-count controls "prov[e] the indirect path consumes the
captured buffer"; see Low 1.

## Findings

### Critical

None.

### High

None.

### Medium

None. The 16-byte D3D layout, capture derivation, loader validation, indirect
buffer lifetime, draw submission and cleanup are correct for the documented
probe. Fresh replays are exact on all three GPUs with zero validation errors,
and the controls reproduce the claimed mismatches and equivalence.

### Low

1. **The controls do not by themselves isolate the indirect command.** The
   overrides patch both the uploaded argument buffer and the derived values
   passed to `RenderSpirv`: `shader_probe.cpp:9694-9711` patches the buffer and
   `:9771-9774` passes the derived `vertex_count`/`instance_count`/
   `first_instance`; the direct `vkCmdDraw` branch would consume those same
   values. Thus a hypothetical regression that ignored the indirect buffer and
   called `vkCmdDraw` would still reproduce the instances=2, vertex-count=3 and
   start=1 control results. The actual command selection is unambiguous by code
   inspection (`:580-587` branches on `indirect_buffer.buffer` and calls
   `vkCmdDrawIndirect(...,1,16)`), so this is an evidence-strength issue, not an
   implementation failure. A test that mutates only `indirect_args.bin` after
   loader validation, or asserts the indirect branch, would make the runtime
   proof independent. The design doc's "proving" wording should be softened
   until then.

2. **New loader paths lack direct unit tests for several rejection cases.** The
   added `instanced_replay_rejects_unsupported_capture` assertions cover
   missing/oversized/mismatched 16-byte args and invalid overrides, but not
   truncated 8/12-byte args, missing `start_vertex`, `start_vertex != 0`,
   `indirect=0` on an indirect type, or `indirect=1` on a direct type. I
   verified all of these manually with exit 2 and the expected reasons; adding
   them to the existing test would prevent regressions. Low test-coverage gap.

3. **`zero_hash` still accepts trailing characters.** `vs=0junk` (and the
   analogous `ps` value) passes the synthetic shader-hash guard because the
   `std::stoull` call at `shader_probe.cpp:9572-9580` does not check the
   consumed suffix; a valid non-indexed indirect capture with `vs=0junk`
   replayed exactly. This is a pre-existing residual from the prior follow-up
   review, not introduced by this extension, and required argument fields are
   strict, but the loader's strictness is not uniform.

4. **The public declaration comment is stale.** The comment above
   `RunCapturedInstancedReplay` (`shader_probe.hpp:314-322`) still describes
   only the synthetic `DrawInstanced` probe and the
   `instance_override`/`start_override` controls; it does not mention the
   indexed/indexed-indirect/non-indexed-indirect variants or
   `vertex_count_override`. The implementation and design doc are correct;
   update the API comment for callers. Low documentation nit.

Residual risks accepted by the prior indexed-indirect reviews remain: the
shared `RenderSpirv` binds a 36-byte dummy vertex buffer while the probe draws
six vertices (the probe shader fetches no vertex attributes), `rtv_before.bin`
is size-checked but the replay clears black (the probe before-image is black),
only offset 0 is exercised, and nonzero `start_override` depends on
`drawIndirectFirstInstance` support (queried and enabled where available). None
of these affects the documented synthetic result.

## Decision

**Accept as experimental** for the documented synthetic scope: immediate
context, six vertices, one 16-byte `DrawInstancedIndirect` argument record
`{6,3,0,0}` at offset 0, three instances, 640x360 RGBA8, no VB/IB, constant
buffer, texture, depth, blending or MSAA.

The D3D11 non-indexed argument order and 16-byte capture are correct; the
manifest fields are derived from the argument buffer and match
`indirect_args.bin` byte-for-byte; the loader rejects missing, truncated,
oversized, mismatched and wrong-flag records and out-of-range overrides; the
indirect buffer is created with `VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT`, uploaded
and drawn with `vkCmdDrawIndirect(...,1,16)`; cleanup covers success and error
paths; and direct/indexed behavior is unchanged. Fresh captures match the
archived manifests, and fresh replays are exact `0xb4475d7c25a9e625` with
0/230,400 mismatches and zero validation errors on the RTX 5060, RTX 3050 and
AMD iGPU. The instances=2, vertex-count=3 and start=1 controls reproduce the
claimed results, including non-indexed indirect start=1 on all three GPUs.

The four Lows are evidence strength, test coverage, residual parser strictness
and an API comment; they do not block acceptance. This acceptance does not
cover multiple argument records, arbitrary argument values, per-instance vertex
data, nonzero indexed base vertex/start index, real-game instanced draws or
deferred-context capture. TASKS should link this review as the independent
review for the non-indexed indirect extension.
