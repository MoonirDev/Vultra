# Agent 10 follow-up review — T-120 capture-state Lows

## Scope

Independent follow-up verification of commit `6d79d6a` ("Close T-120 review
Lows"), parent `07fe2b1`. The target is the six Low findings from
`docs/reviews/2026-12-08-agent-10-stencil-capture-state.md`:

1. the docs claimed `depth_probe.txt` recorded the sample mask when it did not;
2. the completed TASKS T-120 row was malformed and the T-119 row was lost;
3. `rtv_ok==0` conflated "no RTV" with an unsupported RTV format;
4. rejection reports zeroed the newly added state fields;
5. the docs called a multi-sample target "untested" although the loader rejects
   it; and
6. the sample-mask local default was defensive-only, not initialized full.

Reviewed source/test/docs changes and the refreshed
`docs/benchmarks/2026-12-08-stencil-*.json` evidence. T-119 remains a separate
readback probe and was not re-reviewed. No source code was modified; all copy
tests used disposable captures under `%TEMP%`.

## Evidence checked

### Probe sample mask and defensive default

`CaptureDepthStencil` now queries `OMGetBlendState` while writing the depth
probe and records the sample mask in `depth_probe.txt`
(`device_wrapper.hpp:431-443`):

```
format=20 width=1920 height=1200 samples=1 array=1
read_only_depth=0 read_only_stencil=0 sample_mask=4294967295 mip_slice=0
```

The local is initialized to `0xFFFFFFFF` before the query (`:436`). The
full-draw sample-mask local is also initialized to `0xFFFFFFFF`
(`device_wrapper.hpp:1247-1248`), so the old "0 if the runtime does not fill the
output" concern is closed. The refreshed manifest and probe both contain
`sample_mask=4294967295`; the probe and manifest read-only fields are both 0.

### RTV probe requirement

The stencil loader now reads `rtv_probe.txt` and requires the
`no_render_target` marker (`shader_probe.cpp:3003-3006`); otherwise it fails
with `stencil replay requires a draw with no color render target`. This closes
the `rtv_ok==0` ambiguity: a capture whose probe reports a supported RTV format
is rejected even when the manifest says `rtv_ok=0`. The unit fixture writes
`no_render_target` (`tests/vultra_tests.cpp:2809-2810`) and adds a supported-RTV
case (`:2852-2858`).

I also replaced the live capture's `rtv_probe.txt` with a supported-format
probe (`texture_format=28 rtv_format=28 ...`) and ran the replay: it exited
**2** with `stencil replay requires a draw with no color render target`, as
expected. The JSON still echoed `draw_index=926`, `width=1920`, `height=1200`,
`stencil_read_only=0`, `stencil_sample_mask=4294967295`, topology 4 and the
full viewport because the RTV check runs after those fields are parsed.

### Rejection-state echo

`FillStencilReplayState` copies the parsed draw state into
`CapturedDrawReplayResult` on both success and loader failure
(`shader_probe.cpp:8448-8498`). The read-only rejection JSON now contains
`"stencil_read_only": 1`, `"stencil_read_mask": 18`,
`"stencil_sample_mask": 4294967295`, `draw_index=926`, `width=1920`,
`height=1200` (`docs/benchmarks/2026-12-08-stencil-reject-readonly.json:50-53`
and surrounding fields); the sample-mask rejection contains
`"stencil_sample_mask": 0`. The core Low 4 request — echo the new fields — is
satisfied.

There is a residual: the loader assigns `draw->topology`/`scissor_enable` and
parses the viewport only after the read-only/sample-mask checks
(`shader_probe.cpp:2961-2970`). The read-only and sample-mask rejection reports
therefore still show `stencil_topology=0`, `stencil_scissor=0` and zero
viewport fields; the topology and scissor mutations likewise show 0 rather than
the mutated value. See Low 1 below. The user-requested read-only check
(`stencil_read_only=1`, `stencil_read_mask=18`) passes.

### Refreshed capture and reports

The live capture is the final draw 926:

```
manifest: draw_index=926 ... stencil_read_only=0 sample_mask=4294967295 ...
          stencil_read=18 stencil_write=18 stencil_ref=16
          viewport=0,0,1920x1200 topology=4 scissor=0
depth_probe: ... read_only_stencil=0 sample_mask=4294967295 ...
rtv_probe: no_render_target
```

The stencil bytes of both planes are still all zero across 2,304,000 pixels,
and the stencil state/VS/PS/masks/reference/topology/scissor/viewport are
unchanged. The seeded and gate reports carry `stencil_read_only=0` and
`stencil_sample_mask=4294967295`
(`docs/benchmarks/2026-12-08-stencil-seeded-rtx5060.json:49,51`;
`...-stencil-gate-rtx5060.json:51,53`) and the usual
`0x5b9d714f89dab325` seeded checksum. All regenerated T-120 replay, gate,
reject, badref, static and synthetic reports reference clean build
`a341e72389a5`; that commit's source/tests/non-evidence docs are identical to
`6d79d6a` (only the evidence JSONs differ), so the provenance is sound. The
separate T-119 readback reports remain on their earlier build and were not
regenerated (out of scope).

### TASKS and documentation wording

The completed table now has a separate T-119 row (`TASKS.md:110`) and T-120 row
(`:111`) under the three-column header (`:20`). The T-120 row says "stencil
state unchanged" rather than "all other state", names draw 926, and states that
mutating either field is rejected. `BENCHMARKS.md:2066` now says a multi-sample
target is rejected by the loader (`depth_samples` must be 1) and only a real
partial stencil write remains untested. The T-120 section says the manifest and
probe now record both fields, which is true. The docs do not claim a
game-authored stencil change or multi-sample coverage.

## Findings by severity

### Critical

None.

### High

None.

### Medium

None. All six original Lows are addressed; the remaining issues are evidence
completeness and naming polish.

### Low 1 — early rejection JSONs still zero topology/scissor/viewport

The new `FillStencilReplayState` correctly echoes the fields that have already
been assigned, but the loader performs the read-only and sample-mask checks
before assigning `draw->topology`/`draw->scissor_enable` and before parsing the
viewport (`shader_probe.cpp:2961-2970`). Consequently:

- `...-stencil-reject-readonly.json` has `stencil_read_only=1` but
  `stencil_topology=0`, `stencil_scissor=0`, `viewport_width=0`, although the
  manifest is topology 4/1920x1200;
- `...-stencil-reject-samplemask.json` has `stencil_sample_mask=0` but the same
  zero topology/viewport;
- `...-stencil-reject-topology.json` shows `stencil_topology=0` rather than the
  mutated 5 (`:56`), and `...-stencil-reject-scissor.json` shows
  `stencil_scissor=0` rather than 1.

The rejection reason is specific and the mutated field that matters for the
new checks is echoed, so this is Low evidence completeness, not a loader defect.
Populate the locals/fields before the checks (or fill them from the locals in
`FillStencilReplayState`) so every rejection report is self-describing.

### Low 2 — probe field name does not match the manifest/JSON name

The probe records `read_only_stencil`, while the manifest, JSON and most docs
use `stencil_read_only`. `TASKS.md:111` and the T-120 summary say the probe
records `stencil_read_only`; the value is present, but the field name differs.
This is cosmetic naming; either rename the probe field or document both names.

## Verification performed

1. Inspected `git show 6d79d6a` and the focused source/test/docs diff, including
   the `CaptureDepthStencil` sample-mask query, the full-draw `0xFFFFFFFF`
   default, the `rtv_probe.txt` requirement, `FillStencilReplayState`, the
   fixture probe, the supported-RTV case and the TASKS row split.
2. Inspected the final capture's `manifest.txt`, `depth_probe.txt` and
   `rtv_probe.txt`: draw 926, `stencil_read_only=0`,
   `sample_mask=4294967295`, probe `read_only_stencil=0`,
   `sample_mask=4294967295`, `no_render_target`; verified both stencil planes
   are all zero across 2,304,000 pixels and the expected stencil state is
   unchanged.
3. Ran `build\bin\vultra_tests.exe`: **84 tests, 0 failures**.
4. Ran the real seeded gate on GPU 0:
   `vultra_bench --translation-stencil-replay-gate --draw-capture-dir
   %TEMP%\vultra-stencil-lc-clear --stencil-replay-seed --gpus 0`
   → **GATE PASS**, exit 0, `0x5b9d714f89dab325` in both seeded checksums,
   `stencil_read_only=0`, `stencil_sample_mask=4294967295`,
   `validation_error_count=0`.
5. Checked the rejection reports and a live read-only mutation:
   `stencil_read_only=1` and `stencil_read_mask=18` are echoed; the loader
   exits 2 with `stencil replay requires writable stencil`. The sample-mask
   mutation echoes `stencil_sample_mask=0` and exits 2 with
   `stencil replay requires the full sample mask`.
6. Replaced the live `rtv_probe.txt` with a supported-format probe and ran the
   replay: exit **2**, error `stencil replay requires a draw with no color
   render target`.
7. Verified the TASKS table has separate T-119/T-120 rows with three cells,
   the T-120 row says "stencil state unchanged", and BENCHMARKS says
   multi-sample targets are rejected (`depth_samples` must be 1). Confirmed all
   refreshed T-120 reports use clean build `a341e72389a5`, whose
   code/test/non-evidence tree matches `6d79d6a`; the T-119 readback reports
   remain on their earlier build and were not regenerated.

## Disposition of the six original Lows

| Original Low | Status |
|---|---|
| 1. Probe sample mask / docs claim | **Closed.** The probe now records `sample_mask` and `read_only_stencil`; the manifest also records both. Cosmetic field naming remains (Low 2). |
| 2. TASKS malformed row / lost T-119 | **Closed.** Separate T-119 and T-120 rows under the three-column header; T-120 says "stencil state unchanged." |
| 3. RTV ambiguity | **Closed.** The loader requires `rtv_probe.txt` with `no_render_target`; a supported-RTV copy exits 2. |
| 4. Rejection state echo | **Closed for the new fields.** `stencil_read_only`/`stencil_sample_mask` now echo on rejection. Early reports still zero topology/scissor/viewport (Low 1). |
| 5. Multi-sample wording | **Closed.** BENCHMARKS says the loader rejects multi-sample targets; `depth_samples` must be 1. |
| 6. Sample-mask default | **Closed.** The full-draw local and the depth-probe local are initialized to `0xFFFFFFFF`. |

## Decision

**Accept as experimental. All six original Lows are addressed; no Critical, High
or Medium findings remain.** The refreshed final capture records the writable
stencil flag and full sample mask in both the manifest and depth probe, the
loader requires both plus an `rtv_probe.txt` reporting `no_render_target`, the
supported-RTV copy is rejected, the rejection reports echo the new fields, the
TASKS table is repaired and the multi-sample wording is accurate. The seeded
gate is unchanged.

Two Low residuals remain: early rejection JSONs still zero topology/scissor/
viewport before those fields are assigned (Low 1), and the probe field is named
`read_only_stencil` while the manifest/JSON/docs use `stencil_read_only` (Low 2).
Neither affects the capture/loader validation for this single-sample draw. A
real game-authored partial stencil write remains unobserved, and multi-sample
targets remain unsupported (the loader requires `depth_samples=1`); T-119 is
separate and was not re-reviewed.
