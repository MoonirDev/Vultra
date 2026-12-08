# Agent 10 review — T-120 DSV read-only-stencil and sample-mask capture

## Scope

Independently reviewed commit `07fe2b1` ("Capture DSV read-only-stencil and
sample mask (T-120)"), parent `5c0b06f`. The target is the capture-side gap left
by the T-118 follow-up: `D3D11_DSV_READ_ONLY_STENCIL` and the OM sample mask were
not recorded, so a read-only or sample-masked stencil draw could be replayed as
if all samples/stencil writes were enabled.

Reviewed changes: `src/translate/device_wrapper.hpp`,
`src/include/vultra/translate/shader_probe.hpp`, `src/translate/shader_probe.cpp`,
`tests/vultra_tests.cpp`, the T-120 docs, and the refreshed
`docs/benchmarks/2026-12-08-stencil-*.json` reports. The parent `5c0b06f`
already closed the earlier target-dimension/note/specific-error follow-up Lows;
this review confirms those remain in place but does not re-review them as T-120
work. T-119 is a separate readback probe and was not re-reviewed. No source code
was modified; mutation tests used disposable copies of the refreshed capture
under `%TEMP%`.

## Evidence checked

### Capture fields and manifest format

- `FullDrawState` now has `om_sample_mask` (default `0xFFFFFFFF`),
  `stencil_read_only`, and the existing `depth_read_only`
  (`device_wrapper.hpp:235,245`).
- `CaptureDepthStencil` reads `D3D11_DSV_READ_ONLY_DEPTH` and
  `D3D11_DSV_READ_ONLY_STENCIL` from `dsv_desc.Flags` and writes both into
  `depth_probe.txt` (`device_wrapper.hpp:428-441`).
- `BeginFullDrawCapture` stores the `OMGetBlendState` sample-mask output in
  `g_full_draw.om_sample_mask` (`device_wrapper.hpp:1239-1242`). The refreshed
  capture proves this path records `0xFFFFFFFF`, not a stale/default zero.
- The full-draw manifest format adds `stencil_read_only=%d sample_mask=%u`
  between `stencil_ref` and `front_func` (`device_wrapper.hpp:1317`), with the
  matching two arguments at `:1354`. I counted **84 format conversions and 84
  arguments**; the order and types match. The depth-probe format has **8
  conversions and 8 arguments** and also matches. No format/argument count
  mismatch was found.

### Refreshed capture

The live capture in `%TEMP%\vultra-stencil-lc-clear` is the refreshed draw 837:

```
draw_index=837 type=Draw vertex_count=3 viewport=0,0,1920x1200 topology=4
rtv_ok=0 depth=1 depth_write=0 depth_func=8 dsv_ok=1 depth_format=20
depth_width=1920 depth_height=1200 depth_samples=1
depth_read_only=0 depth_mip_slice=0 stencil=1 stencil_read=18 stencil_write=18
stencil_ref=16 stencil_read_only=0 sample_mask=4294967295
front/back EQUAL/ZERO/KEEP fill=3 cull=1 scissor=0
vs=0x98109168e808bc85 ps=0x6d792fb83abb726c
```

`rtv_probe.txt` is still `no_render_target`; the stencil bytes of both
`depth_before.bin` and `depth_after.bin` (byte 4 of each 8-byte D32S8 texel) are
all zero across 2,304,000 pixels. The VS/PS, masks, reference, topology, scissor
and viewport match the previous T-118 capture. `depth_probe.txt` contains:

```
format=20 width=1920 height=1200 samples=1 array=1
read_only_depth=0 read_only_stencil=0 mip_slice=0
```

Note that the probe records `read_only_stencil` but **does not contain
`sample_mask`**; only the manifest does (see Low 1).

### Loader and JSON

`CapturedStencilClearDraw` parses `stencil_read_only` and `sample_mask`
(`shader_probe.cpp:852-853`, `2912-2913`) and the loader now rejects:

- `stencil_read_only != 0` → `stencil replay requires writable stencil`
  (`shader_probe.cpp:2961-2964`);
- `sample_mask != 0xFFFFFFFF` → `stencil replay requires the full sample mask`
  (`2965-2968`).

The fields are copied into the result (`8470-8471`) and emitted as
`stencil_read_only` and `stencil_sample_mask` (`8928-8929`). The test
`captured_draw_replay_report` checks both values
(`tests/vultra_tests.cpp:2601-2602,2621-2622`), and
`stencil_replay_rejects_unsupported_capture` now mutates both fields and expects
the specific errors (`2791-2792,2841-2844`).

### Archived reports and build

The seeded and gate reports carry `"stencil_read_only": 0` and
`"stencil_sample_mask": 4294967295`
(`docs/benchmarks/2026-12-08-stencil-seeded-rtx5060.json:49,51`;
`...-stencil-gate-rtx5060.json:51,53`), and the RTX 3050/AMD reports match. The
rejection reports carry the specific errors
(`...-stencil-reject-readonly.json:9,13,20`, `...-stencil-reject-samplemask.json`
likewise). All reports reference clean build `48a873578b03`; that commit's
source/tests/non-evidence docs are identical to `07fe2b1` (only the evidence
JSONs differ), so the clean-build provenance is sound.

## Findings by severity

### Critical

None.

### High

None.

### Medium

None. The targeted capture-state gap — writable stencil and full sample mask for
this single-sample draw — is implemented and validated. The remaining issues are
documentation/evidence polish and one pre-existing RTV ambiguity (Low).

### Low 1 — the docs say `depth_probe.txt` records the sample mask; it does not

`BENCHMARKS.md:2054-2058`, `CHANGELOG.md:753-755`, `PROJECT_STATE.md:144` and
`TASKS.md:110` say the full-draw manifest **and** `depth_probe.txt` record both
`stencil_read_only` and the OM sample mask. The actual refreshed probe contains
`read_only_stencil=0` but no `sample_mask`; only `manifest.txt` contains
`sample_mask=4294967295`. The field names also differ: manifest
`stencil_read_only`, probe `read_only_stencil`.

This does not affect the replay: the loader reads the manifest, and the capture
itself records the manifest value correctly. It is a documentation/evidence
claim error (the probe is a depth-stencil probe, not a full OM-state dump). Either
add the sample mask to the probe or correct the docs to say the manifest records
both and the probe records only the DSV read-only flags.

### Low 2 — the TASKS completed-row is malformed and the T-119 row is lost

`TASKS.md` has a three-column Completed table (`TASKS.md:20`), but the T-120 row
(`TASKS.md:110`) has four cells: the fourth cell contains the old T-119
`--stencil-readback-probe` description. The T-119 row itself is gone. The extra
cell will render as an unnamed fourth column and mixes T-119 evidence into the
T-120 row. The T-120 description also says "all other state unchanged"; the
refreshed capture changed `sampler_filter` (20 → 21) and the constant-buffer
list, although the stencil state, VS/PS, masks, reference, topology, scissor and
viewport are unchanged. Split T-119 and T-120 into proper rows and narrow the
"all other state" claim to the stencil state.

### Low 3 — RTV ambiguity from the prior capture-state Low remains

The prior follow-up's Low 4 also noted that `rtv_ok==0` is written both when
there is no RTV and when the RTV format is unsupported
(`device_wrapper.hpp:457,556`), while the loader treats it as "no color RTV"
(`shader_probe.cpp:2929`). T-120 does not address that. The refreshed capture's
`rtv_probe.txt` still says `no_render_target`, so the claim is true for this
draw, but the loader does not read the probe and a capture with an
unsupported-format color RTV could still pass. This is a Low validation/report
residual, not a stencil-state defect.

### Low 4 — rejection reports zero the new state fields

The loader returns before assigning `CapturedDrawReplayResult`, so the two new
rejection reports show `stencil_read_only=0` and `stencil_sample_mask=0` even
though the mutations were `1` and `0`
(`...-stencil-reject-readonly.json:51,53`;
`...-stencil-reject-samplemask.json:51,53`). The error and gate reason are
specific, and the replay-mode runs reproduce the rejections, but the JSON cannot
show the offending value. A parsed-state or `reject` object would improve
observability.

### Low 5 — "multi-sample target ... still untested" vs. the loader rejecting it

`BENCHMARKS.md:2065-2066` says a multi-sample target is still untested. The
loader already rejects it with `depth_samples != 1`
(`shader_probe.cpp:2932`), so "unsupported/rejected" is more accurate than
"untested." The docs do **not** claim multi-sample coverage, and the replay is
explicitly single-sample; this is a wording precision issue.

### Low 6 — defensive sample-mask default

`BeginFullDrawCapture` uses `UINT sample_mask = 0` and assigns it
unconditionally after `OMGetBlendState` (`device_wrapper.hpp:1240-1242`). The
refreshed capture records `4294967295`, proving the runtime supplied the
default full mask on this path, but initializing the local to `0xFFFFFFFF` (or
assigning only when a blend state is bound) would avoid a future path recording
zero and failing the loader for a default-state draw. This is a defensive nit,
not a demonstrated bug.

## Verification performed

1. `git show 07fe2b1` and the focused source/test/device diffs; verified the
   manifest and depth-probe format/argument lists (84/84 and 8/8), the DSV flag
   reads, the `OMGetBlendState` sample-mask path, loader rejections and JSON
   fields.
2. Inspected the refreshed live manifest and `depth_probe.txt`: draw 837,
   `stencil_read_only=0`, `sample_mask=4294967295`,
   `read_only_stencil=0`; verified both stencil planes are all zero and the
   stencil-state/VS/PS/masks/reference/topology/scissor/viewport are unchanged.
3. Ran `build\bin\vultra_tests.exe`: **84 tests, 0 failures**.
4. Ran the real seeded gate on GPU 0:
   `vultra_bench --translation-stencil-replay-gate --draw-capture-dir
   %TEMP%\vultra-stencil-lc-clear --stencil-replay-seed --gpus 0`
   → **GATE PASS**, exit 0, `0x5b9d714f89dab325` in both seeded checksums,
   0/2,304,000 bytes, `validation_error_count=0`, and JSON
   `stencil_read_only=0`, `stencil_sample_mask=4294967295`.
5. On a copy of the refreshed capture, set `stencil_read_only=1`:
   replay mode and gate mode both exit **2** with
   `stencil replay requires writable stencil`. Set `sample_mask=0`: both exit
   **2** with `stencil replay requires the full sample mask`.
6. Checked the archived seeded/gate reports for the new fields and the
   read-only/sample-mask rejection reports for the specific errors. Confirmed
   all reports use clean build `48a873578b03`, whose code/test/non-evidence-doc
   tree matches `07fe2b1`; only the evidence JSONs differ.
7. Re-confirmed the parent `5c0b06f` target pin (`width==1920 && height==1200`),
   conditional stencil-plane note, split topology/scissor/mask/reference errors
   and setup-failure gate reason remain present in the current tree.

## Decision

**Accept as experimental. The targeted capture-state Low (DSV read-only-stencil
and OM sample mask for this single-sample draw) is closed.** No Critical, High
or Medium findings remain. The manifest captures both fields, the loader
requires writable stencil and the full sample mask, the JSON reports both, and
the two mutations are rejected with exit 2 and specific reasons. The refreshed
capture keeps the previous T-118 stencil state/content and the seeded gate is
unchanged.

The documentation correctly limits T-120 to capture/loader validation for this
single-sample draw: it does not claim a game-authored stencil change or
multi-sample coverage, and `KNOWN_ISSUES.md:513-516` keeps the nonzero
game-authored/partial-write gaps open. Remaining items are Low: the inaccurate
"depth_probe records sample_mask" claim (Low 1), the malformed TASKS T-120 row
and lost T-119 row (Low 2), the pre-existing RTV ambiguity (Low 3), rejection
reports that zero the new state fields (Low 4), the "untested" vs. rejected
multi-sample wording (Low 5), and the defensive sample-mask default (Low 6).

T-119 remains a separate follow-up and was not re-reviewed.
