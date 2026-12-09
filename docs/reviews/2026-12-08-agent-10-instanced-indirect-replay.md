# Agent 10 review — T-124 indexed indirect instanced replay

## Scope

Independent review of `4a83b08` ("Add indexed indirect instanced draw replay
(T-124 indirect)") and its evidence commit `7b70009` at the requested HEAD
`7b70009`. The tree was clean and the binaries report
`Vultra 0.1.0 (Release, build 2026-12-09T00:12:43Z 4a83b0881bd9)`. During
verification HEAD advanced by one docs-only commit, `eca8e78` ("Clarify
remaining indirect scope"), which changes one GOAL_STATUS line from "indirect
draws" to "real-game indirect draws"; no source, test or evidence file changed.
All code and evidence statements below refer to `4a83b08`/`7b70009`.

Reviewed:

- `src/apps/d3d11_test_app.cpp`: `--instanced-indirect`, the six R16 indices and
  the 20-byte `D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS` buffer `{6,3,0,0,0}`.
- `src/translate/device_wrapper.hpp`: `ReadBufferBytes`, indirect argument
  capture (20/16 bytes), `indirect`/`indirect_bytes` manifest fields,
  `indirect_args.bin`, indirect draw type strings, the indirect hooks, the
  direct/indexed hook behavior and `VULTRA_DRAW_FULL_MIN_INSTANCES`.
- `src/translate/shader_probe.cpp/.hpp`: the indirect loader, 20-byte argument
  validation, the `--instanced-replay-*` overrides, optional indirect/index
  buffers, upload, `vkCmdDrawIndexedIndirect`, cleanup and report fields.
- `src/include/vultra/vulkan/loader.hpp`, `src/vulkan/device.cpp`,
  `src/gpu/gpu_info.cpp`, `src/include/vultra/gpu/gpu_info.hpp`:
  `vkCmdDrawIndexedIndirect` loading and `drawIndirectFirstInstance` plumbing.
- `src/cli/main.cpp`, `tests/vultra_tests.cpp`.
- `docs/INSTANCED_REPLAY.md`, BENCHMARKS, TASKS, CHANGELOG, PROJECT_STATE,
  GOAL_STATUS, K-059 and ARCHITECTURE.
- `docs/benchmarks/2026-12-08-instanced-replay-indirect-*` and the refreshed
  direct/indexed reports.

The reviewed scope is still the synthetic immediate-context probe: six
vertices, six `R16_UINT` indices pinned to `0..5`, one 20-byte indexed-indirect
argument record at offset 0, three instances, a 640x360 RGBA8 target, no vertex
buffer, constant buffer, texture, depth, blending or MSAA. It is not
non-indexed indirect replay, multiple argument records, arbitrary index
buffers/types, per-instance vertex data, a real-game draw or deferred-context
capture. No source code was modified.

## Verification

### Build, tests and provenance

- `ninja -C build -n` reports **no work to do**; the binaries are the current
  source at `4a83b0881bd9`.
- `build\bin\vultra_tests.exe` → **108 test(s), 0 failure(s)**, exit 0.
- CTest → **1/1 passed**.
- `vultra_bench --list-gpus` prints build `4a83b0881bd9`; GPUs 0/1/2 enumerate
  as RTX 5060, RTX 3050 and AMD Radeon(TM) Graphics, all benchmark-usable.
- All archived indirect reports carry the same build string; `git show 7b70009`
  contains only the new/refreshed evidence and manifest files.

### Fresh capture

I staged `d3d11.dll`/`dxgi.dll` from the current `build\bin` through the proxy
and ran `vultra_d3d11_app` with fresh `%TEMP%` directories:

- `--instanced`, `--instanced-indexed` and `--instanced-indirect` all produce a
  manifest **byte-identical** to the archived one:
  - direct: SHA-256 `7A866757F162A4D3CF58CD981479DC0ABE9F87F6783233452BD2D2CA39A2A195`;
  - indexed: SHA-256 `73F7FBC0FFEC1A434CBDA0B26DEB0C1EC9AA454AE738CC0E57B3376BFECFBE55`;
  - indirect: SHA-256 `50221EF778A165C8EFFF48CE34E25ACC97D6CC38224F297AC1CEA922DCD2B61B`
    (`docs/benchmarks/2026-12-08-instanced-replay-indirect-manifest.txt`).
- The indirect manifest records `type=DrawIndexedInstancedIndirect`,
  `index_count=6`, `start_index=0`, `base_vertex=0`, `vertex_count=0`,
  `instances=3`, `start_instance=0`, `indirect=1`, `indirect_bytes=20`,
  `ib_format=57`, `ib_bytes=12`, `vb_bytes=0`, 640x360 RGBA8.
- `indirect_args.bin` is 20 bytes, SHA-256
  `D0966A809E2BBCBAFBBFF55F1F8A4B9AA32DE4CF294ED94341AC82EC1749B9B7`,
  values `{6,3,0,0,0}`. `ib.bin` is 12 bytes containing little-endian
  `R16` indices `0,1,2,3,4,5`.
- `rtv_after.bin` is 921,600 bytes, SHA-256
  `0962150A709FC94FEC525345055C80B28E22EDE282D15A3B10F327035C5082D0`,
  FNV-1a `0xb4475d7c25a9e625`; it is byte-identical to the app's own
  `instanced.bin` readback. `rtv_before.bin` is uniformly `00 00 00 FF`.
- `VULTRA_DRAW_FULL_MIN_INSTANCES=3` captured the 3-instance indirect draw
  (manifest and 20-byte args identical to the default capture);
  `=4` produced no manifest and no capture files in a fresh directory, while
  the app still exited 0 and wrote its direct output.

### Replay

All runs used `--translation-instanced-replay --validation` and a fresh capture
directory. Base matrix:

| Mode | GPU | Exit | Outcome | Mismatch | Max delta | Checksum | Validation errors |
|---|---|---:|---|---:|---:|---|---:|
| DrawInstanced | RTX 5060 | 0 | validated | 0 | 0 | `0xb4475d7c25a9e625` | 0 |
| DrawInstanced | RTX 3050 | 0 | validated | 0 | 0 | `0xb4475d7c25a9e625` | 0 |
| DrawInstanced | AMD iGPU | 0 | validated | 0 | 0 | `0xb4475d7c25a9e625` | 0 |
| DrawIndexedInstanced | RTX 5060 | 0 | validated | 0 | 0 | `0xb4475d7c25a9e625` | 0 |
| DrawIndexedInstanced | RTX 3050 | 0 | validated | 0 | 0 | `0xb4475d7c25a9e625` | 0 |
| DrawIndexedInstanced | AMD iGPU | 0 | validated | 0 | 0 | `0xb4475d7c25a9e625` | 0 |
| DrawIndexedInstancedIndirect | RTX 5060 | 0 | validated | 0 | 0 | `0xb4475d7c25a9e625` | 0 |
| DrawIndexedInstancedIndirect | RTX 3050 | 0 | validated | 0 | 0 | `0xb4475d7c25a9e625` | 0 |
| DrawIndexedInstancedIndirect | AMD iGPU | 0 | validated | 0 | 0 | `0xb4475d7c25a9e625` | 0 |

Controls:

| Control | Mode / GPU | Exit | Result |
|---|---|---:|---|
| `--instanced-replay-instances 2` | direct / indexed / indirect, GPU 0 | 3 | `instanced-replay-mismatch`, 43,200 px, max 255 |
| `--instanced-replay-index-count 3` | indirect, GPU 0 | 3 | `instanced-replay-mismatch`, 64,800 px, max 255 |
| `--instanced-replay-start 1` | direct / indexed, GPU 0 | 0 | exact, 0 mismatches, `0xb4475d7c25a9e625` |
| `--instanced-replay-start 1` | indirect, GPUs 0/1/2 | 0 | exact on all three, 0 mismatches |
| `--instanced-replay-index-count 3` | indexed (non-indirect) | 3 | `instanced-replay-failed`, "index-count override requires an indirect capture" |

For the indirect instances=2 control the override patches the uploaded argument
buffer; for index-count=3 it patches `indexCount`; for start=1 it patches
`firstInstance`. The start=1 indirect result is exact on all three GPUs with
validation enabled. If the indirect command's `firstInstance` were ignored, the
shader would receive `gl_InstanceIndex` 0/1/2 while subtracting a push-constant
base of 1, producing shifted/incorrect quads; the exact match therefore
exercises `firstInstance`. Zero validation errors with `firstInstance=1` also
shows the feature was enabled on each device.

### Loader rejection and bounds

| Mutation / input | Exit | Outcome / reason |
|---|---:|---|
| missing `indirect_args.bin` | 2 | `unsupported-instanced-capture`, "missing or has the wrong size" |
| 19-byte or 21-byte `indirect_args.bin` | 2 | same |
| args instance field changed to 4 while manifest says 3 | 2 | "does not match the manifest draw arguments" |
| manifest `indirect=0` on indirect type | 2 | "requires indirect=1 and a 20-byte argument buffer" |
| manifest `indirect_bytes=16` | 2 | same |
| missing `manifest.txt` | 2 | `unsupported-instanced-capture` |
| `type=DrawInstancedIndirect` | 2 | rejected as not a supported replay type |
| missing or 10-byte `ib.bin` | 2 | `unsupported-instanced-capture` |
| manifest `instances=1025` with matching args | 3 | `instanced-replay-failed`, "instance count is out of range" |
| direct capture with `indirect=1` | 2 | "indirect flag does not match the draw type" |
| `--instanced-replay-index-count 0/7/text` | 2 | CLI "invalid --instanced-replay-index-count" |
| `--instanced-replay-instances 0/1025` | 2 | CLI invalid |
| `--instanced-replay-start 1025` | 2 | CLI invalid |
| override without `--translation-instanced-replay` | 2 | CLI requires the replay mode |
| missing capture directory | 2 | report says `manifest.txt is missing` |
| capture path containing spaces | 0 | exact replay |

The loader uses fixed filenames under the capture directory
(`manifest.txt`, `indirect_args.bin`, `ib.bin`, `rtv_after.bin`,
`rtv_before.bin`); no manifest value is used as a path. `ReadText` caps the
manifest at 16 MiB and `ReadFile` caps binary captures at 64 MiB.

### Code inspection

- **D3D argument layout.** `DrawIndexedInstancedIndirect` is captured as
  `{IndexCountPerInstance, InstanceCount, StartIndexLocation,
  BaseVertexLocation, StartInstanceLocation}` (20 bytes), matching both D3D11
  and `VkDrawIndexedIndirectCommand`. The non-indexed path uses the 16-byte
  `{vertexCount, instanceCount, startVertex, startInstance}` order, matching
  `VkDrawIndirectCommand`. Values are copied directly from the little-endian
  buffer.
- **Readback and offsets.** `ReadBufferBytes`
  (`device_wrapper.hpp:345-379`) bounds-checks `offset + bytes` against
  `ByteWidth`, copies the whole resource to a staging buffer, maps it, and
  returns exactly the requested bytes. The hook passes the D3D
  `AlignedByteOffsetForArgs` into the capture. The synthetic app exercises
  offset 0 only.
- **Manifest mapping.** `BeginFullDrawCapture` derives `index_count`,
  `instances`, `start_index`, `base_vertex` and `start_instance` from the
  captured args (`device_wrapper.hpp:1335-1375`) and writes
  `indirect_args.bin`; both manifest writers place `indirect` and
  `indirect_bytes` in the correct format/argument positions
  (`:1536-1575`, `:1844-1875`). The direct/indexed manifests remain
  byte-identical to the archived files.
- **Capture latch.** Every new indirect early return resets the one-shot
  `captured` latch (`:1342`, `:1364`, `:1370`); see Low 1 for the one
  pre-existing exception.
- **`RenderSpirv`.** The indirect buffer is created only when args are present,
  with `VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT`, host-visible/coherent memory,
  mapped and filled before submit (`shader_probe.cpp:299-331`). The draw uses
  `vkCmdDrawIndexedIndirect(..., 1, sizeof(VkDrawIndexedIndirectCommand))`
  (`:567-582`), i.e. stride 20. The index buffer is bound first. No explicit
  barrier is needed for coherent host writes issued before queue submission.
  Both the buffer-creation failure path and the shared `destroy()` lambda
  release the indirect allocation; the same is true for the index buffer.
- **Direct/indexed callers.** The new `indirect_args` parameter is appended
  last with a default; the two non-instanced `RenderSpirv` call sites use the
  default, and the direct/indexed instanced caller passes an empty vector.
  Both take the unchanged `vkCmdDraw`/`vkCmdDrawIndexed` branches. Fresh
  direct/indexed captures and replays are exact.
- **Feature plumbing.** `gpu_info.cpp:200-204` queries
  `VkPhysicalDeviceFeatures2::drawIndirectFirstInstance`;
  `device.cpp:55-58` enables it only when the query reports support. The
  instance requests at least Vulkan 1.1, so the core query is valid.
  `loader.hpp:75` adds `vkCmdDrawIndexedIndirect` to the dynamic device table.
  `start=1` indirect replays are exact with zero validation errors on all
  three GPUs.

### Documentation

`docs/INSTANCED_REPLAY.md`, K-059, BENCHMARKS, TASKS, CHANGELOG, ARCHITECTURE
and GOAL_STATUS describe the synthetic scope, the 20-byte record, the
`vkCmdDrawIndexedIndirect(...,20)` mapping, the controls and the remaining
gaps. The docs explicitly state that non-indexed indirect replay, multiple
argument records, arbitrary/per-instance indices, per-instance data, real-game
draws, depth/blend/MSAA and deferred contexts remain open, and that the shader
hashes are pinned to zero. GOAL_STATUS now says "real-game indirect draws"
after `eca8e78`. The remaining documentation inconsistencies are Low 7 and
Low 8.

## Findings

### Critical

None.

### High

None.

### Medium

None. The capture layout, readback, manifest values, loader validation,
indirect-buffer lifetime, draw command and feature plumbing are correct for
the documented probe; the replay is byte-exact on all three GPUs and the
controls behave as claimed.

### Low

1. **The capture latch is not reset when `CreateDirectoryW` fails.**
   `BeginFullDrawCapture` sets `captured` before creating the directory
   (`device_wrapper.hpp:1318-1322`); a failed `CreateDirectoryW` returns
   without `captured.store(false)`, permanently disabling capture for that
   process. All new indirect early returns do reset it
   (`:1342`, `:1364`, `:1370`). Reset before the directory-failure return, or
   move the one-shot exchange after directory creation.

2. **A reused `VULTRA_DRAW_FULL_DIR` can retain stale capture files.** The
   proxy does not clear the directory. I ran `MIN_INSTANCES=4` into a directory
   that already held the `MIN_INSTANCES=3` capture: the old manifest mtime and
   bytes were unchanged and the directory still replays, even though the new
   draw was correctly filtered. The `=4` result in this review used a fresh
   directory. Document the fresh-directory requirement or remove/rename the
   previous manifest at capture start. Also, the `WriteRawFile` result for
   `indirect_args.bin` is ignored; a failed write leaves a manifest claiming
   20 bytes (the loader rejects the missing/short file, but the capture has no
   `capture_error.txt` marker).

3. **Manifest numeric parsing is permissive.** `ParseU32`/`ParseI32`
   (`shader_probe.cpp:978-1008`) call `std::stoul`/`std::stol` without checking
   the consumed suffix. Mutants `indirect_bytes=20junk`, `index_count=6junk`
   and `instances=3junk` still replay exactly, and `vs=0xyz` would parse as
   zero. A direct/indexed manifest with `indirect=0 indirect_bytes=20` is also
   accepted and normalized in the report. The important indirect fields remain
   fail-closed; check `consumed == text.size()` and reject nonzero
   `indirect_bytes` for non-indirect captures if the metadata is meant to be
   strict.

4. **The archived 3050/AMD reports do not request validation.** The
   `...-3050.json` and `...-amd.json` base reports, and all archived control
   reports, have `validation_requested=false`/`validation_enabled=false`; only
   the three 5060 base reports are validation-enabled. My independent
   `--validation` reruns on both GPUs (and every control) were exact with zero
   layer errors, so the claim is true, but the archived evidence alone does not
   show it. Refresh those reports with `--validation` or state the asymmetry.

5. **Residual `RenderSpirv` dummy vertex buffer and latent non-indexed
   indirect use.** The indexed/instanced path still binds the default 36-byte
   three-vertex buffer while drawing six vertices/indices. The probe shader
   consumes no vertex attributes and validation is clean, but a future
   attribute-reading shader would read out of bounds. Separately,
   `RenderSpirv` only uses `indirect_args` inside the `index_buffer.buffer`
   branch; a caller passing args without index data would silently fall back
   to `vkCmdDraw`. The loader prevents that today. Size the buffer from
   `vertex_count` (or clear vertex input) and reject/ignore indirect args
   without an index buffer explicitly. The loader also only size-checks
   `rtv_before.bin`; the replay clears black rather than uploading it. The
   probe app always clears black, so this is within the documented scope, but
   a capture with a non-black before would not be reproduced faithfully.

6. **Nonzero indirect offset and non-indexed 16-byte indirect capture are
   untested.** The hook passes the D3D offset and `ReadBufferBytes` is
   bounds-checked, but the app only issues offset 0/indexed. The 16-byte
   `DrawInstancedIndirect` capture path has no app mode or GPU test; the docs
   correctly say it has no replay path, but "recorded" is code-inspected only.
   `DrawInstancedIndirect` also gets the generic "not a
   DrawInstanced/DrawIndexedInstanced(Indirect) capture" rejection rather than
   an explicit "non-indexed indirect replay is unsupported" message.

7. **PROJECT_STATE still underclaims offline replay coverage.**
   `PROJECT_STATE.md:333` lists "instancing, indirect draws" among items not
   covered by the replay paragraph. Synthetic instanced and indexed-indirect
   replay now exists; the intended limitation is real-game instancing/indirect
   draws. `eca8e78` fixed the analogous GOAL_STATUS line but not this one.

8. **The new flag is in the synopsis but not the option descriptions.**
   `main.cpp:91` lists `--instanced-replay-index-count`, and `main.cpp:945-953`
   validates it, but the option-description block at `:148` does not explain
   that it patches `indexCount` and requires an indirect capture. The two older
   override flags are also undocumented there; one line would make the new
   control discoverable.

## Decision

**Accept as experimental** for the documented synthetic scope: immediate
context, six vertices, six `R16_UINT` indices pinned to `0..5`, one 20-byte
`DrawIndexedInstancedIndirect` argument record at offset 0, three instances,
640x360 RGBA8, no vertex/constant buffers, texture, depth, blending or MSAA.

The D3D11 argument layout and 20-byte readback are correct, the manifest and
`indirect_args.bin` are consistent and byte-identical to the archived evidence,
the loader rejects missing, truncated, oversized and mismatched argument files,
the indirect buffer is created with the correct usage, uploaded, drawn with
stride 20 and released on success and error paths, `drawIndirectFirstInstance`
is queried and enabled only when supported, and the start=1 control genuinely
exercises `firstInstance`. Fresh replays are exact on the RTX 5060, RTX 3050
and AMD iGPU with validation clean; the instances=2 and index-count=3 controls
mismatch 43,200 and 64,800 pixels respectively and exit 3; the direct/indexed
paths remain exact.

The Low findings are capture-directory hygiene, parser strictness, residual
buffer/test coverage and documentation polish. They do not block acceptance of
this synthetic probe. This acceptance does not cover non-indexed indirect
replay, multiple argument records, arbitrary argument/index data, per-instance
vertex data, real-game draws or deferred-context capture. The TASKS line
should replace "indirect review pending" with this review, and PROJECT_STATE
should say "real-game instancing/indirect draws" in its remaining-coverage
paragraph.
