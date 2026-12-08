# Agent 10 follow-up review — T-118 seeded stencil-state replay fixes

## Scope

Independent follow-up verification of commit `6692e7a` ("Harden stencil replay
state validation (T-118 review fixes)"), addressing the Medium and actionable
Low findings in `docs/reviews/2026-12-08-agent-10-stencil-state.md`.

Reviewed diff: `git show 6692e7a` (29 files). The changes are loader pinning,
the `BuildSeededStencilBands` extraction, result/JSON state fields, dynamic
notes, early gate rejection reasons, tests, docs and refreshed evidence. The
T-119 readback probe is a separate follow-up and was not reviewed; its evidence
is only referenced by the updated docs. The prior review file is an independent
artifact outside the implementation diff. No source code was modified. All
mutations were made on disposable copies of the real capture under `%TEMP%`.

## Verification performed

1. **84/84 unit tests pass** on the current build. The new tests
   `seeded_stencil_bands` (`tests/vultra_tests.cpp:2728-2765`) and
   `stencil_replay_rejects_unsupported_capture`
   (`tests/vultra_tests.cpp:2767-2833`) pass; the gate test now also covers the
   early loader-error reason (`2663-2726`).

2. **Real seeded gate on GPU 0 passes.** Using the real capture in
   `%TEMP%\vultra-stencil-lc-clear`:

   - `GATE PASS: seeded stencil state match with zero validation errors`
   - exit 0, build `584e2e28556d`, RTX 5060
   - seeded checksums both `0x5b9d714f89dab325`, 0/2,304,000 bytes,
     `validation_error_count=0`

3. **The requested replay-mode mutations are rejected with exit 2.** I copied
   the real capture, mutated only `manifest.txt`, and ran
   `vultra_bench --translation-stencil-replay --stencil-replay-seed`:

   | Mutation | Exit | Rejection reason |
   |---|---|---|
   | foreign VS hash (`0x1111111111111111`) | 2 | `stencil replay requires the captured Lethal Company VS/PS pair` |
   | `viewport=0,0,100x100` | 2 | `stencil replay requires the captured full-target viewport` |
   | `topology=5` | 2 | `stencil replay requires triangle-list topology and no scissor` |
   | `scissor=1` | 2 | `stencil replay requires triangle-list topology and no scissor` |
   | read mask 19 (0x13) | 2 | `stencil replay requires read/write mask 0x12 and reference 16` |
   | reference 15 | 2 | `stencil replay requires read/write mask 0x12 and reference 16` |

   The failures occur in the loader before Vulkan initialization, so they are
   fail-closed and GPU-independent. The archived `...-stencil-reject-*.json`
   files are gate-mode reports; the same errors were reproduced in replay mode
   above.

4. **Gate-mode failures are now explained by the loader error.** An unseeded
   gate run on the static capture exits 2 with
   `GATE FAIL: stencil capture did not change the stencil buffer`; a scissor=1
   gate run exits 2 with the topology/no-scissor error. The previous
   "validation layer is not enabled" misattribution is gone for
   `unsupported-capture` (`shader_probe.cpp:8905-8911`, `8955-8961`).

5. **The altered-stencil-after control still fails closed.** One stencil byte
   changed in `depth_after.bin` produces `captured stencil mismatch: 1 bytes,
   max delta 1`, exit 3, and the seeded probe/control still pass. This matches
   the archived badref report.

6. **Archived reports inspected.** The seeded and gate reports carry
   `stencil_read_mask=18`, `stencil_write_mask=18`, `stencil_reference=16`,
   `stencil_topology=4`, `stencil_scissor=0`, viewport `0,0,1920x1200` and the
   front/back func/pass/fail/zfail values
   (`docs/benchmarks/2026-12-08-stencil-seeded-rtx5060.json:48-65`,
   `...-stencil-gate-rtx5060.json:50-65`). The note is generated from the
   parsed state and now names the fullscreen SV_VertexID triangle and
   full-target viewport (`shader_probe.cpp:8528-8531`, `8673-8676`). The RTX
   3050/AMD reports carry the same fields. The `...-stencil-reject-*.json`
   reports are the exception: they carry zero state fields because the loader
   fails before assigning them (Low 3).

7. **Loader pinning verified.** The loader now parses and rejects topology,
   scissor, masks, reference, viewport and shader-hash mismatches
   (`shader_probe.cpp:2924-2945`, `2950-2979`), bounds dimensions to 8192
   (`2928`, `2985`), rejects non-finite/out-of-range viewports (`2954-2962`),
   and requires the exact full-target viewport (`2963-2968`). The JSON fields
   are populated after a successful load (`8444-8460`, emitted at
   `8884-8900`). The helper bounds and clamps viewport coverage
   (`8360-8417`).

8. **Clean-build provenance is improved.** The archived reports all reference
   build `584e2e28556d`, a real commit whose source, tests and non-evidence docs
   are identical to `6692e7a`; the only differences between `584e2e2` and
   `6692e7a` are the archived evidence JSONs. The previous `-dirty` evidence
   provenance issue is closed.

## Disposition of the prior findings

| Prior finding | Status |
|---|---|
| **Medium 1** — loader/gate accepted foreign VS, 100x100 viewport, topology 5, scissor 1 and labeled them Lethal Company/fullscreen | **Closed** for the reported mutation/identity surface. All five requested replay mutations (plus reference 15) exit 2 with specific loader errors; the shader pair, viewport, topology, scissor, masks/ref are pinned. |
| **Medium 1 residual** — capture omits OM sample mask and `D3D11_DSV_READ_ONLY_STENCIL`; `rtv_ok==0` conflates "no RTV" with "unsupported RTV" | **Remaining Low**, see Low 4. The actual capture's `rtv_probe.txt` still says `no_render_target`, but the loader does not prove it. |
| **Medium 1 residual** — target dimensions themselves are not pinned | **Remaining Low**, see Low 2. A 2x2 copy with the pinned state/hashes and 32-byte planes still passes; the report self-reports 2x2, so the state math remains valid. |
| **Medium 2** — JSON did not emit captured masks/reference, note hard-coded 0x12/16 | **Closed.** The seeded/gate JSON carries the full state and viewport; the note uses the parsed values. A read-mask 0x13 mutation is now rejected before the gate instead of producing a passing report with a 0x12 note. |
| **Low 1** — early gate reason | **Closed for unsupported captures.** Verified with static and scissor mutations. Setup failures still get a generic gate reason (Low 6). |
| **Low 2** — documentation wording/ADR status | **Mostly closed.** BENCHMARKS/CHANGELOG/PROJECT_STATE/TASKS now say synthetic fullscreen triangle, and CHANGELOG says stencil-after. `DECISIONS.md:327-328` still says "captured state and geometry" (Low 5). |
| **Low 3** — no band/loader tests | **Closed.** Two new tests cover the band expectation and loader rejection. Minor specificity gaps remain (new Low 3). |
| **Low 4** — malformed viewport/dimension hardening | **Closed for the reported UB.** Non-finite viewports, >8192 dimensions/viewports and non-0x12 masks are rejected. Target-size identity remains minor (Low 2). |
| **Low 5** — evidence hygiene/JSON semantics | **Improved.** Clean build `584e2e2`; rejection evidence archived. Remaining: reject reports zero the state fields (Low 3), the badref note contradicts its own `stencil_capture_changed` (Low 1), and the synthetic fixture is still external (minor evidence residual). |

## Findings by severity

### Critical

None.

### High

None.

### Medium

None remaining. The two original Medium findings are closed for the reported
scope, as described above.

### Low 1 — the badref report note contradicts its own data

`docs/benchmarks/2026-12-08-stencil-badref.json:17` says "The captured
stencil-before and stencil-after planes are identical (all zero), so the exact
pass is non-diagnostic", but the same report has `stencil_capture_changed:
true` (`:43`), `mismatched_pixels: 1`, `max_delta: 1` and `outcome: failed`.
The gate-fail report repeats the same note. The state text is dynamic now, but
the static-content assertion is still hard-coded. For the successful seeded
capture the note is true; for the negative control, which intentionally alters
one stencil-after byte, it is false.

This is report text, not a correctness defect: the gate correctly fails at
1 byte/max 1. The note should be conditional on `stencil_capture_changed` and,
if desired, on whether the packed planes are all zero.

### Low 2 — target dimensions are not pinned to 1920x1200

The loader pins the viewport to the target (`shader_probe.cpp:2963-2968`) but
still accepts any target width/height up to 8192 (`2924-2936`). A disposable
copy of the real capture with `depth_width/height=2`, `viewport=0,0,2x2` and
32-byte depth planes passed the seeded gate with exit 0, reported width/height
2, and passed all state checks. The report is self-consistent (it says 2x2), and
the state math is resolution-independent, so this is not a false 1920x1200
claim. If the loader is intended to identify the one captured draw exactly,
pin width/height to 1920x1200 (and update the 2x2-based fixture test
accordingly). The loader's dimension bound alone does not exclude a crafted
small target with matching depth files.

### Low 3 — rejection reports do not echo the rejected state; test assertions are
broader than the actual reasons

The loader returns before assigning `CapturedDrawReplayResult` fields, so every
`...-stencil-reject-*.json` report has `stencil_read_mask=0`,
`stencil_reference=0`, `stencil_topology=0` and zero viewport fields, while
`outcome=unsupported-capture` and the error/gate_reason identify the rejection
(e.g. `docs/benchmarks/2026-12-08-stencil-reject-scissor.json:9,13,20,50-54,65`).
The report is not self-describing: the mutated value can only be inferred from
the filename and prose. Emitting the parsed manifest values before the state
validation, or a small `reject` object, would make the rejection evidence
stronger.

The new rejection test has the same observability limit. It asserts the
topology error for the scissor case and the mask error for the reference case
(`tests/vultra_tests.cpp:2819-2831`), so it does not prove the scissor and
reference branches independently of the combined messages. The runtime errors
do include "no scissor" and "reference 16", so the behavior is correct; this is
test specificity, not a functional gap.

### Low 4 — remaining capture-state omissions and RTV ambiguity

The capture still does not record the OM sample mask (`device_wrapper.hpp:1235-1236`
stores it in a local only) or the `D3D11_DSV_READ_ONLY_STENCIL` flag
(`device_wrapper.hpp:427-428` records only `READ_ONLY_DEPTH`). The stencil replay
pipeline uses the default sample mask and assumes a writable stencil DSV. For
the reviewed draw the state (pass ZERO) strongly implies write intent and the
captured planes are all zero anyway, but the capture does not prove either
condition.

Similarly, `rtv_ok==0` is set both when there is no RTV and when the RTV format
is unsupported (`device_wrapper.hpp:450-456`, `487-492`); the loader treats it
as "no color RTV" (`shader_probe.cpp:2925`). The real capture's
`rtv_probe.txt` says `no_render_target`, so the evidence claim is true for this
draw, but the loader does not read the probe file. These are Low capture-side
residuals, not defects in the stencil-state mapping.

### Low 5 — documentation and naming residuals

`DECISIONS.md:327-328` still says the seeded mode "runs the captured state and
geometry"; the geometry is the synthetic fullscreen triangle. BENCHMARKS,
CHANGELOG, PROJECT_STATE, TASKS and GOAL_STATUS now use the accurate wording.
The archived file is still named `...stencil-badref...` even though it changes a
stencil-after byte, not the stencil reference value; the CHANGELOG wording is
fixed. These are documentation/naming issues only.

### Low 6 — setup-failure gate reasons remain generic

The new early gate check handles `unsupported-capture` and
`unsupported-shaders`, but not `setup-failed`. With a valid capture and
`--gpus 99`, the gate reports "pipeline was not created" while the error is
"Vulkan GPU index 99 is out of range"; if the instance itself cannot be created,
the old "validation layer is not enabled" reason can still appear. This is a
diagnostic nit in a failure path, not a T-118 correctness issue.

## Decision

**Accept as experimental. The follow-up is accepted; no Critical or High
defects remain.** Medium 1 and Medium 2 from the original review are closed for
the reported scope: the loader now pins the requested state/identity, the gate
returns the loader error for unsupported captures, the JSON reports the captured
stencil state and viewport, the note uses the parsed state, and every requested
mutation was independently rejected with exit 2. The seeded gate still passes
with the original checksums, and the altered-stencil-after control still exits 3.

Remaining items are Low and do not block experimental status:

1. Make the badref note conditional on whether the planes actually changed/are
   all zero.
2. Decide whether the one-draw loader should pin target dimensions to
   1920x1200; document the resolution-independent state-probe intent if not.
3. Emit parsed state in rejection reports (or a `reject` object) and make the
   scissor/reference test assertions match the actual reasons.
4. Capture the sample mask and `READ_ONLY_STENCIL`, or explicitly document that
   the replay assumes the default sample mask and a writable stencil DSV.
5. Correct the remaining DECISIONS "geometry" wording and the historical
   `badref` filename.
6. Optionally let the gate report `setup-failed` errors directly.

T-119 remains a separate follow-up. Its synthetic nonzero-uniform readback
evidence is referenced by the updated docs and narrows the old residual, but a
nonzero game-authored stencil change is still unobserved; that code and evidence
were not re-reviewed here.
