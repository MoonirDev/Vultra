# Agent 10 review — T-124 synthetic instanced draw capture/replay

## Scope

Independent review of commit `fdb0f1e0ddc8` ("Add synthetic instanced draw
capture and replay (T-124)") and its evidence commit `cb5e7a7`, at HEAD
`cb5e7a7`. The reviewed build reports `Vultra 0.1.0 (Release, build
2026-12-08T23:00:11Z fdb0f1e0ddc8)`; the working tree was clean before this
review and the suite reports 106 tests.

Reviewed targets:

- `src/translate/device_wrapper.hpp`: `FullDrawState` instance fields,
  `BeginFullDrawCapture` signature/filter, both manifest writers, immediate
  `DrawInstanced`/`DrawIndexedInstanced` hooks.
- `src/apps/d3d11_test_app.cpp`: `kInstancedHlsl`, `RunInstancedProbe`,
  `--instanced` mode.
- `shaders/instanced_probe.vert/.frag`.
- `src/translate/shader_probe.cpp/.hpp`: `RenderSpirv` width/height/count
  parameters, `RunCapturedInstancedReplay`, report JSON.
- `src/cli/main.cpp`: `--translation-instanced-replay`, overrides, validation
  and dispatch.
- `tests/vultra_tests.cpp`, CMake shader plumbing.
- `docs/INSTANCED_REPLAY.md`, TASKS T-124/T-094, BENCHMARKS, CHANGELOG,
  PROJECT_STATE, GOAL_STATUS, KNOWN_ISSUES K-059, ARCHITECTURE.
- `docs/benchmarks/2026-12-08-instanced-replay-*`.

The accepted claim is deliberately narrow: one immediate-context synthetic
non-indexed `DrawInstanced(6,3,0,0)` on a 640x360 `R8G8B8A8_UNORM` target with
no vertex/index/constant buffer, texture, depth or blending. It is not a
real-game instanced draw, not indexed instancing, and not indirect drawing.
No source code was modified. Reproduction used disposable directories under
`%TEMP%`.

## Evidence checked

### Capture path

- `FullDrawState` records `instance_count`, `start_instance` and `instanced`
  (`device_wrapper.hpp:219-221`). `BeginFullDrawCapture` appends those as
  defaulted parameters after the existing arguments
  (`device_wrapper.hpp:945-948`), so the existing `Draw`/`DrawIndexed` call
  sites keep their old behavior (`:2343`, `:2353`).
- `VULTRA_DRAW_FULL_MIN_INSTANCES` is read and applied only when `instanced`
  (`device_wrapper.hpp:1263-1268`). The one-shot `captured` flag is set after
  the filter (`:1269-1270`), so a filtered draw does not consume the capture;
  capture remains immediate-context-only (`:952`) and hooks are installed only
  for immediate contexts (`:3231`). The atomic one-shot prevents two captures
  from entering simultaneously; the immediate context itself is not required to
  be thread-safe by D3D. The immediate `DrawInstanced` and `DrawIndexedInstanced`
  hooks call `BeginFullDrawCapture`/`EndFullDrawCapture` with the correct
  argument order (`:2358-2387`).
- Both manifest writers emit `type`, `vertex_count`, `instances` and
  `start_instance` in the same positions (`device_wrapper.hpp:1449,1471-1477`
  and `:1752,1768-1774`). The deferred writer is still only used by the
  documented-uninstalled deferred path (`WriteFullDrawManifest` at `:1747`,
  called at `:2137`); it is consistent for the new fields.
- `DrawIndexedInstanced` is recorded with `type=DrawIndexedInstanced` and the
  same instance fields (code-verified; there is no indexed-instanced app mode
  to exercise it), but `RunCapturedInstancedReplay` accepts only
  `type=DrawInstanced` (`shader_probe.cpp:9366-9372`), so indexed instancing
  has no replay path.
- Non-instanced capture was regression-checked: a fresh plain `Draw(3,0)`
  capture still produced `type=Draw ... instances=1 start_instance=0`, with
  the same RTV/readback behavior. The token-based manifest additions do not
  affect the existing loaders (all of which compare the `type` value exactly;
  `shader_probe.cpp:1083,1296,1486,1827,2182,2533`).

### App and shader equivalence

- `kInstancedHlsl` (`d3d11_test_app.cpp:75-98`) uses `SV_VertexID` and
  `SV_InstanceID`, draws six vertices per instance, and positions three
  non-overlapping quads with flat red/green/blue output.
- `RunInstancedProbe` creates a 640x360 RGBA8 target, clears it to
  `{0,0,0,1}`, binds only a rasterizer state and the RTV, then calls
  `DrawInstanced(6,3,0,0)` (`d3d11_test_app.cpp:346-421`). There is no input
  layout, vertex buffer, index buffer, constant buffer, texture, depth or blend
  state.
- The GLSL VS uses `gl_VertexIndex % 6` and `gl_InstanceIndex` for the same
  corner table, position and color (`shaders/instanced_probe.vert:11-14`);
  the PS writes the flat color (`shaders/instanced_probe.frag:6-8`).
- The Vulkan replay clears to black, uses a top-left positive-height viewport,
  triangle-list topology, cull none, one sample, no depth/blend and full-target
  scissor (`shader_probe.cpp:321-345,409-436,502-521`). Vertex/instance IDs,
  flat interpolation, clear color and coverage therefore match for the tested
  `start_instance = 0` draw.
- Why the exact match is credible: the shader output is a small set of
  axis-aligned quads with 0/1 colors, no overlapping instances, no buffer
  fetch, no depth/blend and a black clear in both APIs. There are no
  interpolation, format-conversion or ordering effects to diverge. The
  measured 0/230,400 pixels and the exact checksum are consistent with that,
  and I reproduced both independently (below). The one caveat is the nonzero
  `start_instance` mapping in Medium 1.

### `RenderSpirv`

- The new parameters are appended after `uniform_data` with defaults preserving
  every existing caller: 256x256, 3 vertices, 1 instance, first instance 0
  (`shader_probe.cpp:187-194`). Existing calls at `:4115` and `:4504` still use
  the old 256x256, three-vertex path.
- Width/height are used consistently for the image, staging buffer, framebuffer,
  render area, viewport/scissor, readback stride and checksum
  (`shader_probe.cpp:250-256,352-358,504-520,553-568`). `instance_count` and
  `first_instance` reach `vkCmdDraw` (`:521`).
- GPU selection by index is a pure addition: `gpu_index < 0` keeps the old
  first-usable behavior; `gpu_index >= 0` skips GPUs whose `gpu.index` differs
  (`shader_probe.cpp:213-227`). I verified it selects the RTX 5060, RTX 3050
  and AMD iGPU for indices 0, 1 and 2 respectively.

### Loader and replay

- `RunCapturedInstancedReplay` requires `manifest.txt`, exact
  `type=DrawInstanced`, `draw_index`, `vertex_count=6`, `instances`,
  `start_instance`, `rtv_format=28`, nonzero dimensions and a correctly sized
  `rtv_after.bin` (`shader_probe.cpp:9351-9424`). Missing/wrong fields,
  `instances == 0` or zero dimensions return `unsupported-instanced-capture`
  (`:9397-9401`); an effective instance count above 1024 returns
  `instanced-replay-failed` (`:9408-9411`).
- It computes the reference checksum, checks that the captured target is not
  uniformly black, renders the embedded probe pair at the captured dimensions,
  and compares every RGBA byte. `pixels_match` requires zero mismatched pixels
  and equal checksums (`shader_probe.cpp:9426-9482`).
- File size is bounded: binary reads are rejected above 64 MiB and text reads
  above 16 MiB (`shader_probe.cpp:78-88,892-902`), and `rtv_after.bin` must be
  exactly `width*height*4`, so a manifest cannot force an allocation larger
  than the file cap.
- CLI dispatch maps unsupported captures to exit 2, successful replay to exit 0
  and mismatch/other replay failure to exit 3
  (`src/cli/main.cpp:2051-2052`).

### CLI

- `--translation-instanced-replay` is included in the exclusivity counter and
  the "translation mode cannot be combined" checks
  (`src/cli/main.cpp:1525,1563,1568-1571,2443`).
- `--draw-capture-dir` is required (`:1358-1360`); the override flags require
  the replay mode (`:1362-1367`); at most one `--gpus` index is accepted
  (`:2021-2024`). Instance overrides are bounded to 1..1024 and start overrides
  to 0..1024 (`:925-942`).
- The report uses the shared `CapturedDrawReplayToJson` schema and includes the
  new `vertex_count`/`instance_count`/`start_instance` fields
  (`shader_probe.cpp:9643-9646`).

### Tests, CMake and docs

- `instanced_replay_report_shape` checks the new JSON fields
  (`tests/vultra_tests.cpp:1152-1181`); the suite reports 106 tests, 0 failures.
- The two SPIR-V shaders are compiled with `glslc` and embedded with the other
  probe shaders (`CMakeLists.txt:78-79,291-305,345-346,359-360`); the build
  contains the generated SPIR-V.
- `docs/INSTANCED_REPLAY.md` is explicit that this is a synthetic non-indexed
  probe and lists indexed, indirect, per-instance-buffer, depth/blend/MSAA,
  real-game and deferred-context gaps (`:3-4,71-79`). TASKS T-124/T-094,
  BENCHMARKS, CHANGELOG, GOAL_STATUS, K-059 and ARCHITECTURE repeat the same
  scope. The docs do not claim a real-game or indexed result.
- The archived manifest is byte-identical to the manifest from my fresh
  capture; the archived 5060/3050/AMD reports and both controls reproduce
  exactly (below).

## Findings by severity

### Critical

None.

### High

None.

### Medium 1 — nonzero `start_instance` is not a D3D11 `SV_InstanceID`
mapping, and the replay/control claim otherwise

D3D11's `SV_InstanceID` is a zero-based counter for each `Draw*Instanced`
call. The D3D11.3 functional specification says InstanceID "starts at 0 for the
first instance of vertices generated by a `Draw*()` call" and increments per
instance (§8.18); `StartInstanceLocation` only offsets per-instance vertex
fetches. Vulkan's `gl_InstanceIndex` includes `firstInstance`. The replay maps
the captured `start_instance` directly to `firstInstance`
(`shader_probe.cpp:9405-9414,9444-9448,521`) and the probe shader uses
`gl_InstanceIndex` for both position and color
(`shaders/instanced_probe.vert:12-14`). That is correct only while
`start_instance == 0`.

Consequences:

- A capture with a nonzero `start_instance` is accepted by the loader but is
  replayed with shifted instance IDs. For this probe with no per-instance data,
  D3D11 would render the same image for `StartInstanceLocation=1` as for 0; the
  replay instead shifts the quads. I verified this by changing a copy of the
  capture manifest to `start_instance=1` and keeping the zero-based reference
  image: the replay reports `instanced-replay-mismatch`, exit 3, 56,160 pixels
  and max delta 255.
- The documented direct mapping `DrawInstanced(..., start_instance)` →
  `vkCmdDraw(..., start_instance)` (`docs/INSTANCED_REPLAY.md:44-47`) is
  therefore not a D3D `SV_InstanceID` mapping. The `--instanced-replay-start 1`
  "control" (`docs/INSTANCED_REPLAY.md:51-52`) proves that `firstInstance` is
  plumbed through, not that D3D start-instance semantics are preserved.

Fix: map `SV_InstanceID` to `gl_InstanceID` (zero-based) while still passing
`firstInstance` for any future per-instance fetch, or reject captured
`start_instance != 0` with `unsupported-instanced-capture` until per-instance
data is implemented. Update the direct-mapping paragraph and describe the
`start=1` flag as a first-instance plumbing test. The tested
`start_instance = 0` evidence is unaffected.

### Low 1 — `VULTRA_DRAW_FULL_MIN_INSTANCES` parsing is not bounds-checked

The new filter reads into a 16-character buffer and passes it to `wcstoul`
without checking the returned length or the end pointer
(`device_wrapper.hpp:1263-1268`). Unlike the older filters (for example
`:979-987`), a value of 16 or more characters can leave a non-NUL-terminated
buffer and make `wcstoul` read past it; an invalid value silently becomes 0
(no filtering), and a negative value becomes a large threshold. The filter is
also applied only to instanced draws, so a plain `Draw` with an instance count
of 1 still bypasses a `MIN_INSTANCES=2` request. Use the existing
`parse_env_u32`/length checks and state the instanced-only scope.

### Low 2 — validation is reported but never counted on this path

`VulkanRenderResult` has no validation-error count
(`shader_probe.cpp:173-185`). `RunCapturedInstancedReplay` copies only
`validation_enabled` and `validation_note` (`:9449-9451`), so
`result.validation_error_count` stays at its default 0 and the JSON prints
`validation_error_count: 0` (`:9658`) even if the layer recorded errors.
`pixels_match`/`success` (`:9478-9482`) do not check validation either. Other
replay paths do set the count (for example the MRT path at `:9347`). The
archived 3050 and AMD reports were also produced without `--validation`
(`validation_requested=false`); only the 5060 report requested it. I re-ran all
three GPUs with `--validation` and saw no debug-layer errors, but the report
field itself cannot substantiate "validation clean." Return the instance's
validation-error count before destruction and require zero for a
validation-requested success, or label validation as advisory.

### Low 3 — the loader does not pin the synthetic probe state

The loader requires only `type=DrawInstanced`, six vertices, format 28, nonzero
dimensions and `instances >= 1` (`shader_probe.cpp:9366-9401`), then always
renders the embedded probe shaders (`:9438-9448`). It does not reject or pin:

- `start_instance != 0` (Medium 1);
- `rtv_samples != 1`, `rtv_ok`, `rtv_count != 1`;
- topology, full-target viewport, scissor, sample mask;
- depth/stencil, blending, write mask;
- input layout/vertex-buffer presence, shader hashes (zero for the probe);
- a non-black `rtv_before.bin` (the file is not read at all).

The MRT loader pins its equivalent state (`shader_probe.cpp:8828-8858`). Here, a
different six-vertex `DrawInstanced` capture would be replayed with the probe
shaders and reported as `instanced-replay-mismatch` (exit 3) instead of
`unsupported-instanced-capture` (exit 2). I did not find a false "validated"
path in the tested evidence, but the unsupported-versus-mismatch distinction is
weaker than the docs imply. Pin the probe's documented state (including
`rtv_samples=1`, `rtv_ok=1`, `rtv_count=1`, `topology=4`, full-target viewport,
`depth=0`, `blend=0`, `scissor=0`, full sample mask, no VB/input layout, zero
shader hashes) or say the loader is intentionally only a synthetic-shape
check.

### Low 4 — report metadata is incomplete or set before validation

`result.draw_type = "DrawInstanced"` is assigned before the manifest type check
(`shader_probe.cpp:9356`), so an unsupported capture is reported with
`draw_type=DrawInstanced` even when its manifest says
`type=DrawIndexedInstanced` (I verified this: exit 2,
`outcome=unsupported-instanced-capture`, `draw_type=DrawInstanced`). `format`
is never set by this path and stays empty in JSON (`:9650`); `rtv_samples`
stays at the default 1 instead of being parsed. `docs/INSTANCED_REPLAY.md:40`
says a 640x360 target is required, but the code accepts any nonzero
width/height (`:9397`). Captured `instances > 1024` returns
`instanced-replay-failed` rather than unsupported, and a captured
`start_instance` is unbounded (I passed `0xFFFFFFFF`; no crash, exit 3).
These are consistency/polish issues, not evidence failures.

### Low 5 — no unit coverage for the new loader or filter

The only new test, `instanced_replay_report_shape`, builds a result structure
and checks five JSON fields (`tests/vultra_tests.cpp:1152-1181`). There is no
negative test for a missing/wrong manifest type, missing fields, wrong format,
wrong dimensions, zero/large instances, nonzero start, truncated
`rtv_after.bin`, or the `VULTRA_DRAW_FULL_MIN_INSTANCES` filter. The MRT and
stencil paths have fake-capture rejection tests; this path should get the same
cheap coverage, especially for the unsupported-versus-mismatch exits.

### Low 6 — `PROJECT_STATE.md` contains raw control bytes in the T-124 row

The T-124 row at `PROJECT_STATE.md:79` contains a raw `0x0B` (vertical tab) at
byte 5803 and a raw `0x00` at byte 5851. The intended text is
`through vkCmdDraw(6,3,0,0)` and `Exact 0xb4475d7c25a9e625`; the control bytes
replace the leading `v` and `0`, so the row renders as `kCmdDraw` and
`xb4475...`, and Git treats the file as binary. The parent commit `fbd7da5` has
neither byte; this was introduced by `fdb0f1e`. Replace the escapes with plain
text.

### Low 7 — `RenderSpirv` draws six vertices against its three-vertex default
buffer

For the instanced call, `uniform_data` is empty, so `RenderSpirv` uses the
default three-vertex buffer (`shader_probe.cpp:257,280-282`) and still declares
vertex binding 0/attribute 0 (`:397-408`) while `vkCmdDraw` now requests six
vertices (`:521,9444-9448`). The probe shader has no vertex inputs, so no fetch
occurs and no validation-layer error text was observed on any of the three
GPUs. It is still fragile: a future probe input or a stricter/different
implementation could fetch attribute 0 for vertices 3-5 out of bounds. Size the
buffer from `vertex_count` or clear the vertex input state for the instanced
path.

## Verification performed

All reproduction used the current `build\bin` binaries and disposable
directories under `%TEMP%`; no repository source was changed.

1. **Suite:** `build\bin\vultra_tests.exe` → `106 test(s), 0 failure(s)`,
   exit 0.
2. **Build/GPU provenance:** `vultra_bench --list-gpus` printed
   `build 2026-12-08T23:00:11Z fdb0f1e0ddc8`, with GPU 0 RTX 5060, GPU 1
   RTX 3050, GPU 2 AMD iGPU, all benchmark-usable. The evidence commit
   `cb5e7a7` adds only the archived JSON/manifest files; the implementation and
   evidence describe the same `fdb0f1e` source.
3. **Capture through staged proxies:** staged `d3d11.dll`/`dxgi.dll`, ran
   `vultra_d3d11_app.exe --instanced`, `VULTRA_DRAW_FULL_DIR=<fresh>`.
   - `VULTRA_DRAW_FULL_MIN_INSTANCES=4` produced **no manifest** (draw filtered);
     the app still wrote its direct `instanced.bin`.
   - `VULTRA_DRAW_FULL_MIN_INSTANCES=2` produced a manifest **byte-identical**
     to `docs/benchmarks/2026-12-08-instanced-replay-manifest.txt` (SHA-256
     `88A8773C05B6269F21AEE3BE82BC34CF2ED27BF924759497FDBC4B131FB9B066`
     for both): `type=DrawInstanced`, `vertex_count=6`, `instances=3`,
     `start_instance=0`, 640x360, format 28, samples 1, no VB/IB/CB/texture,
     depth 0, blend 0.
   - The captured `rtv_after.bin` SHA-256 is
     `0962150A709FC94FEC525345055C80B28E22EDE282D15A3B10F327035C5082D0`;
     the app's `instanced.bin` has the same SHA-256. FNV-1a over the 921,600
     bytes is `0xb4475d7c25a9e625`. `rtv_before.bin` is uniformly
     `00 00 00 FF` (SHA-256
     `B2EAB2E96E1C94751425A42D1E435E41F8C48A5F1CD41FF4DEFB3931323DDC07`).
4. **Replay on all three GPUs with validation:**
   `--translation-instanced-replay --draw-capture-dir <fresh> --validation
   --gpus n --json <report>`.

   | GPU                       | Exit | Outcome                     | Mismatched | Max delta | Checksum           |
   |---|---|---:|---|---:|---:|---|
   | RTX 5060                  | 0    | `instanced-replay-validated` | 0          | 0         | `0xb4475d7c25a9e625` |
   | RTX 3050                  | 0    | `instanced-replay-validated` | 0          | 0         | `0xb4475d7c25a9e625` |
   | AMD Radeon(TM) Graphics   | 0    | `instanced-replay-validated` | 0          | 0         | `0xb4475d7c25a9e625` |

   Each report had `reference_checksum == rendered_checksum`, `rtv_changed=true`,
   `pixels_match=true`, `validation_enabled=true`, and no validation-layer
   error text was emitted.
5. **Controls (GPU 0):** `--instanced-replay-instances 2` → exit 3,
   `instanced-replay-mismatch`, 43,200 pixels, max 255, rendered checksum
   `0x03d27ef23d6d19a5`; `--instanced-replay-start 1` → exit 3, 56,160 pixels,
   max 255, rendered checksum `0x435e556618250065`. Both match the archived
   reports.
6. **Unsupported/bounds:** a plain `type=Draw` capture → exit 2,
   `unsupported-instanced-capture`; a manifest changed to
   `type=DrawIndexedInstanced` → exit 2; missing `manifest.txt` → exit 2.
   `--instanced-replay-instances 0` and `1025` → exit 2; `1024` → exit 3;
   `--instanced-replay-start 1025` → exit 2; `--gpus 9` → exit 3,
   `instanced-replay-failed` (`no usable Vulkan GPU found`).
7. **CLI:** multiple `--gpus` indices, an override without
   `--translation-instanced-replay`, missing `--draw-capture-dir`, and combining
   with `--translation-mrt-replay` all return exit 2 with the expected message.
8. **Regression check:** a fresh plain `Draw(3,0)` capture still produced
   `type=Draw`, `instances=1`, `start_instance=0`; the capture path and
   manifest format remain usable for non-instanced draws.
9. **Cleanup:** the proxy wrapper reported `cleanup-check=ok`,
   `staged-proxies=0`, `game-processes=0`, `tracked-dxbc=0`, `temp-bgra=0`,
   `temp-frames=0`; no game or bench process was left running, and
   `git status` was clean before the review file was added.

## Decision

**Accept as experimental** for the exact scope demonstrated here: an
immediate-context, synthetic, non-indexed `DrawInstanced(6,3,0,0)` on a 640x360
RGBA8 target, with no VB/IB/CB/texture/depth/blend, replayed with the embedded
probe shaders and compared byte-for-byte. The core evidence is exact,
independently reproducible on the RTX 5060, RTX 3050 and AMD iGPU, and the
controls exit 3 as claimed. The documentation is generally honest about the
synthetic and non-indexed limitations.

This acceptance does **not** cover nonzero `start_instance` captures or
real-game instancing until Medium 1 is fixed (use `gl_InstanceID` or reject
nonzero start), and it does not imply indexed/indirect/per-instance/depth/blend/
MSAA support. Low 1 through Low 5 should be addressed before this path is
promoted as a validation gate or extended with real captures; Low 6 is a
localized documentation corruption that should be fixed in the next docs
commit, and Low 7 is a latent robustness fix for the reused `RenderSpirv`
vertex buffer.
