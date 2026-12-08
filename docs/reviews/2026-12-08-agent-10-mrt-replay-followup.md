# Agent 10 follow-up review — T-121 MRT replay fixes

## Scope

Independent follow-up verification of commit `692dc44` ("Harden MRT replay
barriers and filter (T-121 review fixes)"), parent `a3ababb`. The target is the
two Medium findings and the cheap Low findings from
`docs/reviews/2026-12-08-agent-10-mrt-replay.md`:

1. the before-image transition did not make the upload visible to the render
   pass `loadOp=LOAD`;
2. the MRT filter accepted 3+ bound targets but captured only slots 0/1;
3. the before-image/orientation path was not observable;
4. slot-1 blend capture did not handle `IndependentBlendEnable=FALSE`;
5. the loader did not pin scissor/sample-mask/rasterizer state or target
   distinctness;
6. the original design doc and the direct-readback/viewport JSON evidence had
   stale or incomplete claims; and
7. the pinned DXBC pair was not archived.

This remains the synthetic 640x360 two-target RGBA8 probe, not a real-game
G-buffer replay. No source code was modified; all reproduction used the
existing captures and disposable targets under `%TEMP%`.

## Evidence checked

### Barrier fix

The `TRANSFER_DST_OPTIMAL -> COLOR_ATTACHMENT_OPTIMAL` transitions now use:

```
VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
```

for both images (`shader_probe.cpp:9226-9238`). The render pass still uses
`loadOp=LOAD` (`9058`), so the load is now covered by the destination access
mask. The external subpass dependency (`9078`) remains read|write; the manual
barrier now supplies the missing read visibility. This closes Medium 1. The
fullscreen shader still overwrites every pixel, so the fix is not observable in
the after-image comparison, but the dependency itself is now correct.

### Exact-two-target filter

`require_mrt` now rejects `bound_targets != 2`
(`device_wrapper.hpp:1106`) rather than accepting every draw with two or more
RTVs. The app's `--mrt-extra-target` mode creates/binds three targets
(`d3d11_test_app.cpp:243,253,292,335`).

I ran the extra-target app through `scripts/run-with-proxies.ps1` with
`VULTRA_DRAW_FULL_MRT=1` and a fresh/cleared capture target. The app wrote
`mrt0.bin`/`mrt1.bin` to its direct output, and the capture target remained
empty: **no `manifest.txt` was produced**. The existing
`%TEMP%\vultra-mrt-three-out` also has only the two direct files and no
manifest. This closes Medium 2. (The wrapper's post-run cleanup checker
separately flagged a pre-existing `build\bin\vultra_live_render.dll` marker;
this was not produced by the run, and the staged d3d11/dxgi proxies were
removed.)

### IndependentBlend inheritance and loader pins

The capture now records `independent_blend`; when it is false, slot-1 blend
fields are inherited from `RenderTarget[0]`
(`device_wrapper.hpp:1366-1369`), and the manifest contains
`independent_blend=%d` (`1441`, argument at `1477`). The app binds no blend
state, so `independent_blend=0` and slot-1 values default to write mask 15.

The MRT loader now requires:
- `scissor=0`;
- `sample_mask=0xFFFFFFFF`;
- `fill=3`, `cull=1`;
- `independent_blend=0`;
- distinct target0/target1 after images.

(`shader_probe.cpp:8826-8831`, `8883-8885`). The parsed viewport is copied into
`CapturedDrawReplayResult` (`8911-8914`), so the JSON now reports
`viewport 0,0,640x360` instead of zeros.

### Final capture and reports

The live capture manifest records:

```
rtv_count=2 rtv_ok=1 rtv1_ok=1 blend=0 write_mask=15
independent_blend=0 blend1=0 write_mask1=15
scissor=0 sample_mask=4294967295 fill=3 cull=1
viewport=0,0,640x360 topology=4
```

Both probes are format 28, 640x360, samples 1. The direct-check report
`docs/benchmarks/2026-12-08-mrt-direct-check.txt` contains matching SHA-256
values for both slots:

```
slot0 capture = slot0 app = 0F29A3FC9A39C1A5BBDEDBBBB43DD97136C24ED03AF690278C8C3395527A43A2
slot1 capture = slot1 app = 7E30440936FC8BEF95E3B908F2A7A173CD491C3AB11AA5983B358494CA6A3D95
```

The seeded/gate reports use clean build `36d1da32eb6a`; the gate JSON has
`mrt_reference0/rendered0 = 0x9d121f29b37f2b25`,
`mrt_reference1/rendered1 = 0x459a5e98ca69cb25`, 0 mismatches and
`viewport 0,0,640x360`. The source/tests/non-evidence docs in that build are
identical to `692dc44`; only the evidence JSONs differ.

## Findings by severity

### Critical

None.

### High

None.

### Medium

None. Both prior Medium findings are closed and independently verified.

### Low 1 — the before-image load and orientation are still not observable in
the evidence

The barrier is fixed, but the probe still writes a constant fullscreen result
and overwrites every pixel; `mrt_probe.frag`/`mrt_probe_control.frag` ignore the
interpolated `vUV`. A broken before upload, a wrong UV/orientation mapping or a
wrong attachment load would not affect the compared after images. The VS/PS
pair and the two-attachment routing are validated; the before-image load path
is not. A partial-coverage or blended probe would exercise it. This is a Low
evidence-coverage residual, not a barrier defect.

### Low 2 — the historical design prose still says ">= 2" and per-slot blending

`docs/MRT_REPLAY.md` now has correct acceptance criteria: controls change both
targets and exactly two bound targets are captured (`:143,147`). The original
design sections still say `rtv_count >= 2` (`:74`), "at least two" (`:27`), a UV
gradient (`:88-89`) and "Apply per-slot blend state" (`:109`). The document
labels the remainder as the original design, so this is historical context, but
the `>= 2` bullet conflicts with the implemented exact-two filter. Low
documentation polish.

### Low 3 — the new loader pins and filter have no unit coverage

The rejection fixture manifest was updated with `independent_blend=0`
(`tests/vultra_tests.cpp:2925`), but there are no `run(...)` cases for
`scissor=1`, non-full `sample_mask`, `fill`/`cull` changes,
`independent_blend=1` or identical target images. The exact-two filter is
exercised only by the external `--mrt-extra-target` run, and the barrier only
by GPU validation. The code and current evidence are correct; future
regressions in these new validations would not be caught by the 86-test suite.
Low test-coverage residual.

### Low 4 — the extra-target no-capture result is not archived

The `--mrt-extra-target` capture attempt produced no `manifest.txt`, as
claimed, but no capture-attempt report or archived directory is in
`docs/benchmarks`; the existing `%TEMP%\vultra-mrt-three-out` is a temporary
artifact. The direct-readback SHA report is archived, so this is a small
evidence hygiene gap rather than a correctness issue. Low.

### Low 5 — the pinned DXBC pair is still not archived

The loader pins `0xc24cda9fb6e606e2`/`0xa8a7d9a6f76dc561`
(`shader_probe.cpp:8832-8836`), but the app compiles its HLSL at runtime with
the system `d3dcompiler`. A different compiler version could change the DXBC
and reject a future capture. The current evidence is reproducible here; Low
reproducibility residual.

## Verification performed

1. Inspected `git show 692dc44` and the barrier, filter, independent-blend,
   loader-pin, viewport, app-extra-target, test and docs changes. Verified the
   manifest now has **99/99** format conversions and arguments.
2. Inspected the final capture manifest and probes: `independent_blend=0`,
   `write_mask1=15`, `rtv_count=2`, `scissor=0`, `sample_mask=4294967295`,
   `fill=3`, `cull=1`, viewport `0,0,640x360`, both format 28/640x360/samples 1.
3. Ran `build\bin\vultra_tests.exe`: **86 tests, 0 failures**.
4. Ran the MRT gate on GPU 0:
   `vultra_bench --translation-mrt-replay-gate --draw-capture-dir
   %TEMP%\vultra-mrt-capture --gpus 0`
   → **GATE PASS**, exit 0, both checksums exact, 0/230,400 each, both changed,
   `validation_error_count=0`, `viewport 0,0,640x360`.
5. Ran the control replay: exit 0, `control-detected`, 230,400 pixels/max 255
   on both targets, zero validation errors.
6. Ran the missing-slot capture: gate exit **2**, `MRT replay requires four RTV
   before/after files`.
7. Inspected the archived badref report: target0 1 byte/max 255, target1 exact,
   gate exit 3.
8. Ran the extra-target app through `scripts/run-with-proxies.ps1` with
   `VULTRA_DRAW_FULL_MRT=1`: the app wrote its direct `mrt0.bin`/`mrt1.bin`,
   and the fresh capture target remained empty (no `manifest.txt`). The wrapper's
   cleanup checker flagged a pre-existing `vultra_live_render.dll` build
   artifact, unrelated to this run.
9. Compared the capture after images to the app readbacks; both SHA-256 values
   match the archived `mrt-direct-check.txt`.
10. Inspected the archived RTX 5060/3050/AMD gate reports; all use build
    `36d1da32eb6a`, both checksums, zero mismatches, zero validation errors.
    The control and missing-slot JSONs match the independent runs; the archived
    badref report remains target0 1 byte/max 255 and target1 exact. The gate
    JSON viewport is 640x360.

## Disposition of the prior findings

| Prior finding | Status |
|---|---|
| Medium 1 — before-image load barrier | **Closed.** Both transitions now include `COLOR_ATTACHMENT_READ`; validation clean. |
| Medium 2 — filter accepts 3+ targets | **Closed.** `bound_targets != 2` rejects; the three-target app produced no manifest. |
| Low 1 — before-load/orientation not observable | **Still open (Low).** Barrier fixed, but the constant-color probe cannot observe the load or orientation. |
| Low 2 — independent blend state | **Closed.** Slot 1 inherits slot 0 when independent blending is off; `independent_blend` is emitted and pinned. |
| Low 3 — loader pins/target distinctness | **Mostly closed.** Scissor, sample mask, fill, cull and independent blend are pinned; identical targets are rejected. New pins lack unit cases (Low 3). |
| Low 4 — design doc and direct/JSON evidence | **Mostly closed.** Acceptance criteria and viewport JSON are fixed; the direct SHA report is archived. Historical design prose still has superseded `>= 2`/per-slot/gradient text (Low 2). |
| Low 5 — extra-target evidence | **Open (Low).** Verified no manifest, but the capture attempt is not archived. |
| Low 6 — DXBC pair not archived | **Still open (Low).** Fixed hashes are pinned; the compiled DXBC is external. |

## Decision

**Accept as experimental for the synthetic two-target 640x360 RGBA8 probe. No
Critical, High or Medium defects remain.** The two prior Mediums are closed:
the before-image barrier now includes color-attachment read access, the filter
requires exactly two bound targets, and the three-target probe is not captured.
The cheap Lows are largely closed: independent-blend inheritance, scissor/
sample-mask/fill/cull/independent-blend pins, distinct-target rejection,
viewport JSON and the direct SHA-256 report are in place and verified.

Remaining residuals are Low: the constant-color probe still cannot observe the
before-image load or orientation; the historical design prose retains superseded
`>= 2`/per-slot/gradient wording; the new loader pins and filter lack unit
cases; the extra-target no-capture attempt is not archived; and the pinned DXBC
pair is not archived. None of these invalidates the archived synthetic result.

T-121 remains one synthetic two-target probe, not a real-game G-buffer
translator; the docs continue to state that scope honestly.
