# Agent 10 review — T-121 synthetic two-target MRT capture/replay

## Scope

Independent review of commit `a3ababb` ("Add synthetic two-target MRT
capture/replay (T-121)"), parent `b4678ae`. Reviewed the slot-aware RTV capture
in `src/translate/device_wrapper.hpp`, the `--mrt` mode in
`src/apps/d3d11_test_app.cpp`, `LoadCapturedMrtDraw`/`RunCapturedMrtReplay`/
`CheckCapturedMrtReplayGate` in `src/translate/shader_probe.cpp`, the CLI,
`shaders/mrt_probe.*`, tests, CMake, and the T-121 docs/evidence.

This is one synthetic 640x360 two-target RGBA8 probe. It is not a real-game
G-buffer replay, and the docs say so. No source code was modified; all
reproduction used the existing capture directories under `%TEMP%`.

## Evidence checked

### Slot-aware capture

- `CaptureRTVView` is the old slot-0 resolve/staging/readback helper with the
  `ID3D11RenderTargetView*` passed in; it no longer releases the view
  (`device_wrapper.hpp:477-583`). `CaptureRTVSlot` obtains all eight RTVs and
  the DSV with `OMGetRenderTargets`, releases the DSV and the seven unselected
  views, captures the selected view, and releases it
  (`device_wrapper.hpp:585-609`). I found no leaked or double-released view:
  every AddRef'ed view is released, including on texture/format/device failure.
- `CaptureRTVs` requests slot 0 only for normal captures and slots 0/1 for MRT;
  slot 0 keeps `rtv_before/after.bin` and `rtv_probe.txt`, slot 1 uses
  `rtv1_before/after.bin` and `rtv1_probe.txt` (`device_wrapper.hpp:618-656`).
  The refused/missing-slot cases write a probe and break; the loader rejects
  them.
- `FullDrawState` now has `rtv_count`, per-slot `CapturedRTVSlot` metadata,
  slot-1 blend fields, and defaults `blend_write_mask`/`blend1_write_mask` to
  `D3D11_COLOR_WRITE_ENABLE_ALL` (`device_wrapper.hpp:198-253`).
- The `VULTRA_DRAW_FULL_MRT` filter counts the bound RTVs with
  `OMGetRenderTargets(8, views, &dsv)` and requires at least two
  (`device_wrapper.hpp:1016-1020,1090-1103`). See Medium 2 for the exact-count
  gap.
- The refreshed capture has `rtv_count=2`, both formats 28, both 640x360,
  samples 1, `rtv_ok=rtv1_ok=1`, `blend=blend1=0`, `write_mask=write_mask1=15`,
  `depth=0`, viewport `0,0,640x360`, topology 4, and the expected pinned VS/PS
  pair (`docs/benchmarks/2026-12-08-mrt-capture-manifest.txt`). Both probes are
  `texture_format=28 rtv_format=28 width=640 height=360 samples=1 bind=0x28`.

### Manifest format and single-RTV paths

The full-draw format now has 98 conversions, including the slot-1
format/extent/sample/ok and blend fields (`device_wrapper.hpp:1426-1448`). I
counted **98 format conversions and 98 arguments**; order and types match, and
the capture manifest parses cleanly. Slot-0 filenames/fields are unchanged.
The suite's single-RTV tests pass, and I re-ran the T-118 stencil gate on the
existing single-RTV capture: **GATE PASS**, exit 0. The added manifest fields
are token-based and ignored by the existing loaders.

### App-side probe

`RunMrtProbe` creates two 640x360 `R8G8B8A8_UNORM` textures/RTVs, clears both
to black, binds both, draws a fullscreen triangle, and writes `mrt0.bin`/
`mrt1.bin` via a staging readback (`d3d11_test_app.cpp:241-305`). The HLSL
writes red to `SV_Target0` and blue to `SV_Target1`
(`d3d11_test_app.cpp:62-68`). I compared the capture's after images to
`%TEMP%\vultra-mrt-direct5`: SHA-256 is identical for target 0 and target 1.
The older `vultra-mrt-direct*` gradient outputs differ, as the docs explain
(the gradient was replaced before the archived evidence).

### Loader, replay and gate

`LoadCapturedMrtDraw` pins:
- `type=Draw`, 3 vertices, no VB/input layout, `rtv_count=2`;
- both formats 28, both 640x360, samples 1, both ok;
- topology 4, blend 0, write masks 15, depth 0, exact full-target viewport;
- the synthetic VS/PS hashes;
- both `rtv*_probe.txt` files reporting `rtv_format=28`;
- all four before/after files at 640x360 RGBA8;
- both targets changed.

(`shader_probe.cpp:8756-8867`). `RunCapturedMrtReplay` creates two
`R8G8B8A8_UNORM` images with color-attachment/transfer-src/transfer-dst usage,
two upload and two readback buffers, a two-attachment render pass and
framebuffer, and a two-attachment pipeline with two color blend states (both
blend disabled, color write mask 0xF). It uploads both before images, uses a
dynamic full-target negative-height viewport, draws `mrt_probe.vert/frag`,
copies both attachments back and compares each independently
(`shader_probe.cpp:8870-9318`). Cleanup destroys the pipeline, framebuffer,
render pass, pipeline layout, both images, all four buffers and both shader
modules on every failure return and on success (`8956-8975`); submit/wait
failure frees the fence/command buffer before cleanup (`9250-9259`). No leak
was found.

The gate requires unsupported/setup failures surfaced, validation enabled and
zero errors, pipeline/render/comparison, no control, both targets changed and
both exact (`shader_probe.cpp:9686-9742`).

## Findings by severity

### Critical

None.

### High

None.

### Medium 1 — the before-image transition does not make the upload visible to
the render pass `loadOp=LOAD`

The two images are transitioned from `TRANSFER_DST_OPTIMAL` to
`COLOR_ATTACHMENT_OPTIMAL` with `dstAccessMask =
VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT` only
(`shader_probe.cpp:9202-9213`), while the render pass attachments use
`loadOp = VK_ATTACHMENT_LOAD_OP_LOAD` (`9030-9039`). The load is a color
attachment **read**; the render pass external dependency has
`srcAccessMask=0` and does not make the transfer writes visible to that read
(`9048-9062`). The barrier should include
`VK_ACCESS_COLOR_ATTACHMENT_READ_BIT` (other replay paths in this file do, e.g.
`3769`, `5228`, `5776`) or the loadOp should be `DONT_CARE` if the before
images are not meant to be read.

The exact synthetic result is unaffected because the fullscreen shader
overwrites every pixel; validation_error_count=0 does not prove the load was
synchronized. This is a real Vulkan memory-dependency error in a path that
claims to upload and load the before images.

### Medium 2 — the MRT filter accepts 3+ bound targets but captures only slots
0 and 1

`require_mrt` counts bound views and rejects only `bound_targets < 2`
(`device_wrapper.hpp:1090-1103`). `CaptureRTVs` always requests exactly two
slots when MRT is enabled (`618-656`), and the manifest records
`rtv_count=2` for the captured pair. A draw with three or four bound RTVs is
therefore captured as a two-target pair; the extra targets are not recorded,
and the loader/gate can pass while silently ignoring them. The archived
synthetic app has exactly two targets, so its evidence is valid, but the filter
is not fail-closed for the documented "at least two" design. Require exactly
two bound targets for this path, or record the bound count and reject anything
greater than two.

### Low 1 — the before-image load/upload and output orientation are not
observable in the evidence

The render pass loads the before images, but the fragment shader writes a
constant fullscreen result, so a broken before upload, a stale load, or even a
wrong viewport/UV orientation would not change the compared after images. The
`vUV` output is unused by `mrt_probe.frag`/`mrt_probe_control.frag`. The exact
test proves two-attachment routing (red vs blue) and independent comparison,
not the before-image path or orientation. The earlier gradient probe would have
covered UV/orientation but was replaced for cross-vendor UNORM exactness. This
is an evidence-coverage gap; a partial-coverage or blended probe would exercise
the load.

### Low 2 — per-slot blend capture does not handle `IndependentBlendEnable=FALSE`

When a blend state is present, the capture reads `desc.RenderTarget[1]`
unconditionally (`device_wrapper.hpp:1362-1371`). D3D11 ignores entries beyond
0 when `IndependentBlendEnable=FALSE`, so slot 1 should inherit slot 0. The
synthetic app binds no blend state and the loader pins blend disabled/write
mask 15, so this is fail-closed rather than a false pass, but a legitimate
non-independent MRT blend state could be captured with misleading slot-1
metadata and rejected.

### Low 3 — the loader does not pin scissor, sample mask, rasterizer state or
target distinctness

The MRT loader pins the synthetic state but does not parse `scissor`,
`sample_mask`, `fill`, `cull`, `front_ccw` or whether the two after images
differ (`shader_probe.cpp:8756-8867`). Most deviations change the captured
after image and are caught by the independent exact comparison (fail-closed).
A capture whose two after images are identical could only pass if the replay
also wrote the same content to both attachments; the current correct replay
would fail it. This is a validation/test gap, not a demonstrated false pass.

### Low 4 — the original design doc has stale acceptance criteria

`docs/MRT_REPLAY.md` says the original design used a UV gradient, per-slot
blending and a control that changes exactly one target
(`docs/MRT_REPLAY.md:88-89,109,143`). The implemented probe uses pure red/blue,
hard-codes blending disabled/write masks 15, and the control changes both
targets (230,400 px each/max 255). The "Implemented synthetic path" section and
`BENCHMARKS` are accurate, and the document labels the remainder as the
original design, but the acceptance criteria should be updated to the
implemented control and no-per-slot-blending scope.

### Low 5 — direct readback comparison and JSON completeness

The claim that the captured after images match the app's staging readbacks was
verified against `%TEMP%\vultra-mrt-direct5`, but the direct readback files or
their hashes are not archived; the evidence relies on the capture checksums and
prose. The MRT gate JSON also reports `viewport_*` as 0/0/0/0 even though the
loader pins 640x360 (`docs/benchmarks/2026-12-08-mrt-gate-rtx5060.json:78-81`);
the MRT result never copies the parsed viewport into `CapturedDrawReplayResult`.
Cosmetic evidence/JSON issues.

### Low 6 — fixed DXBC hashes are pinned but the DXBC is not archived

The loader pins `0xc24cda9fb6e606e2`/`0xa8a7d9a6f76dc561`
(`shader_probe.cpp:8832-8836`), but the app compiles its HLSL at runtime with
the system `d3dcompiler`; a different compiler version could produce different
DXBC and reject a future capture. The evidence is reproducible in this
environment; archiving the DXBC or documenting the compiler version would make
the synthetic pair fully self-contained.

## Verification performed

1. Inspected `git show a3ababb` and the slot-aware capture, app, loader, replay,
   gate, CLI, shaders, CMake, tests and docs. Verified the manifest has **98/98**
   conversions/arguments and audited `OMGetRenderTargets` reference release in
   the filter and `CaptureRTVSlot`.
2. Inspected the live capture: manifest `rtv_count=2`, both RGBA8 640x360,
   `rtv_ok=rtv1_ok=1`, `blend=blend1=0`, `write_mask=write_mask1=15`,
   `depth=0`, full-target viewport, expected shader hashes; both probes report
   `rtv_format=28`; before images black; both after images changed.
3. Compared the capture's `rtv_after.bin`/`rtv1_after.bin` to
   `%TEMP%\vultra-mrt-direct5\mrt0.bin`/`mrt1.bin`: **SHA-256 equal for both**.
4. Ran `build\bin\vultra_tests.exe`: **86 tests, 0 failures**.
5. Ran the MRT gate on GPU 0:
   `vultra_bench --translation-mrt-replay-gate --draw-capture-dir
   %TEMP%\vultra-mrt-capture --gpus 0`
   → **GATE PASS**, exit 0, target0 `0x9d121f29b37f2b25`, target1
   `0x459a5e98ca69cb25`, 0/230,400 each, both changed,
   `validation_error_count=0`.
6. Ran the control replay: exit 0, `control-detected`, 230,400 pixels/max 255
   on both targets.
7. Ran the one-byte altered target0 capture: gate exit **3**,
   `target0 1 bytes/max 255, target1 0 bytes/max 0`.
8. Ran the missing-`rtv1_after.bin` capture: gate exit **2**,
   `MRT replay requires four RTV before/after files`.
9. Inspected the archived RTX 5060/3050/AMD gate JSONs: same checksums, zero
   mismatches, zero validation errors. Inspected the control/badref/missing-slot
   JSONs; they match the independent runs.
10. Re-ran the single-RTV stencil gate as a regression: **GATE PASS**, exit 0.
11. Confirmed all T-121 reports reference clean build `a4cce6723d9c`, whose
   source/tests/non-evidence docs are identical to `a3ababb` (only the evidence
   JSONs differ).

## Decision

**Accept as experimental for the synthetic two-target 640x360 RGBA8 probe. No
Critical or High defects.** Slot-aware capture, reference ownership, the
two-output app probe, the two-attachment Vulkan replay, independent per-target
comparison and the fail-closed gate all work for the archived capture; the
capture after images match the app's staging readbacks and the control/badref/
missing-slot cases behave as claimed. The docs correctly limit the claim to a
synthetic two-target probe with no depth, MSAA, per-slot blending, encoded
outputs, real G-buffer shaders or general MRT translation.

Two Medium findings should be fixed before extending this beyond the synthetic
pair: the before-image transition needs color-attachment **read** access (or
the loadOp should be `DONT_CARE`), and the MRT filter should require exactly two
bound targets or record/reject extras so a 3+ target draw cannot be silently
captured as two. The Low residuals are: the before-load/orientation path is not
observable, non-independent blend state is not modelled, the loader does not
pin every raster/sample field or target distinctness, the original design doc
has stale acceptance criteria, the direct readback comparison is not archived
and the JSON viewport fields are zero, and the pinned DXBC pair is not
archived. None of these invalidates the archived synthetic result.
