# Agent 10 review — T-122 deterministic AFR presentation probe

## Scope

Independent review of commit `235b0c3` ("Add deterministic AFR presentation
probe (T-122)"), parent `7c78257`. Reviewed `AfrFrameGpu`/`AfrFrameSeed`/
`RenderAfrFrames` in `src/benchmark/render_bench.cpp` and
`src/benchmark/internal.hpp`, the precomputed `frame_sequence` mode in
`src/present/present_loop.cpp`/`present_loop.hpp`, the `--present-afr` CLI
branch, `afr_frame_assignment`, and the T-122 docs/evidence.

This is a precomputed, host-staged diagnostic: unique frames are rendered
before presentation, alternate across selected GPUs with frame-specific seeds,
are checked against primary-GPU references, and are then uploaded/presented
through the primary swapchain. It is not live game AFR. No source code was
modified; reproduction used the existing build and temporary reports.

## Evidence checked

### Frame assignment and seed

`AfrFrameGpu(frame, gpu_count)` returns `frame % gpu_count` (0 for a zero GPU
count); `AfrFrameSeed(seed, frame)` returns
`seed ^ (frame * 0x9E3779B9u)` (`render_bench.cpp:786-792`). The unit test
checks 0/1/2 alternation, the zero-GPU case, a different seed for frame 1 and
seed preservation for frame 0 (`tests/vultra_tests.cpp:2629-2638`).
`RenderAfrFrames` uses the same `frame_seed` for the assigned worker and for the
primary reference (`render_bench.cpp:858-879`), so a secondary frame is
meaningfully compared with the same deterministic workload.

### RenderAfrFrames

- GPU selection honors usable GPUs and optional `gpu_indices`, then sorts by the
  stable PCI-based order (`render_bench.cpp:794-817`). Workers are created per
  selected GPU and allocated a **full-frame** tile (`AllocateTile(options.height,
  0)`, `:821-836`).
- A primary worker/device/full-frame failure before any worker exists returns an
  error; it is never treated as success. A secondary worker failure is excluded
  and, if fewer than two workers remain, sets `single_gpu_fallback=true`
  (`:817-836`).
- `render_frame` runs the existing integer render path with the frame seed,
  resizes the output to `width*height`, and composes the full frame
  (`:838-856`). Every secondary frame gets a primary reference with the same
  seed; a render failure or pixel mismatch substitutes the primary reference and
  increments `fallback_frames` (`:858-890`). A primary slot-0 render or
  primary-reference render failure returns an error.
- Frames, assigned GPU indices, fallback flags, checksums and the frame count
  are recorded (`:881-892`). Worker ownership is `unique_ptr`; full frames are
  host vectors. No leak/use-after-free was found in this path.

### PresentLoop frame_sequence

`PresentLoop` accepts an optional frame sequence (`present_loop.hpp:18-21`).
It validates the sequence, requires each frame to be at least
`width*height` pixels, and defaults `base_checksum` to the first sequence frame
when no base frame is supplied (`present_loop.cpp:689-711`). The loop copies
`sequence[frame_index % sequence.size()]` and skips the animated base-frame bar
when a sequence is present (`:809-826`). Pacing, swapchain recreation and
per-frame readback validation are unchanged; success still requires all
requested frames presented, all validated and zero readback mismatches
(`:920-922`). With `base_pixels` and `frame_sequence` both set, the sequence
wins.

### CLI and reports

`--present-afr` and `--afr-unique-frames` are parsed with nonzero and upper
bounds (`main.cpp:362-363,516-525`). Invalid GPU indices and zero dimensions are
rejected with exit 2 (`main.cpp:1855-1868`); render failure and a missing
primary return 3 (`main.cpp:1877-1893`). `--present-afr` is exclusive with
`--present-distributed`/`--present-loop`
(`main.cpp:1702`), but intentionally not subject to the multi-GPU-only
presentation check, allowing the single-GPU fallback. The report adds
`afr_primary_gpu`, `afr_gpus`, `afr_unique_frames`, `afr_fallback_frames`,
`afr_single_gpu_fallback`, `afr_frame_gpu`, `afr_frame_fallback`,
`afr_frame_checksums`, `base_checksum`, the loop frame/readback fields and a
host-staged note (`main.cpp:1948-1984`). Success maps to exit 0, loop failure to
3.

### Evidence

The archived RTX 5060+RTX 3050 report has 60/60 presented and validated, 0
readback mismatches, 0 fallback frames, unique frame GPUs `0,1,0,1`, 29.954 fps
and p95 paced 33.075 ms (`docs/benchmarks/2026-12-08-afr-rtx5060-rtx3050.json`).
RTX 5060+AMD and RTX 3050+AMD each report 30/30, 0 mismatches/fallbacks; the
single RTX 5060 report has 30/30, `single_gpu_fallback=true` and frame GPUs
`0,0,0`. The checksums are deterministic across runs.
The current short runs (`--gpus 0,1 --frames 15 --fps 30
--afr-unique-frames 3`, and `--gpus 0`) reproduce 15/15 with 0
mismatches/fallbacks, frame GPUs `0,1,0`/`0,0,0`, unique-frame checksums
`0x02a387f74fe314e6`, `0xf6fb342d967487af`, `0x85ecb27c2dcee950`, and
`single_gpu_fallback` true only for the single-GPU run.

The archived reports use build `af0ebb17cb72`, whose source/tests are identical
to `235b0c3`; only docs/evidence differ. Tests are **87/87**.

## Findings by severity

### Critical

None.

### High

None.

### Medium 1 — the fallback substitution path is not exercised, but the docs
say it is validated

The code implements both fallback cases: a secondary render failure re-renders
the same seed on the primary, and a pixel mismatch substitutes the primary
reference and increments `fallback_frames` (`render_bench.cpp:858-890`). No
archived run has a fallback: `afr_fallback_frames=0` and
`afr_frame_fallback=0,0,0,0` on RTX 5060+3050, and 0/0,0,0 on both AMD pairs and
the single-GPU run. The single-GPU result is a **mode-level** fallback (only one
GPU exists); it does not exercise the per-frame substitution path. The one new
AFR test only checks `AfrFrameGpu`/`AfrFrameSeed`; it does not induce a mismatch
or secondary render failure, and no other test covers AFR.

`BENCHMARKS.md:2164-2166` says "The probe validates alternating-GPU execution,
primary-reference equivalence, fallback substitution, frame ordering, paced
presentation and per-frame readback validation", and `DECISIONS.md:329-331`
says it "validates ... fallback behavior". The fallback substitution is
code-inspected but not demonstrated. Add a forced-mismatch/failure control (for
example an injected secondary output corruption or a worker failure hook) and
archive 1-frame fallback evidence, or narrow the docs to "fallback is
implemented; the archived runs had zero fallbacks." Until then the fallback
claim is an overclaim.

### Low 1 — fallback frame metadata is ambiguous

For a fallback frame, `frame_gpu_indices` still records the **assigned**
secondary GPU even though the stored pixels came from the primary
(`render_bench.cpp:881-890`), and the report has no per-frame reference checksum
or fallback reason. The `fallback` flag distinguishes the case, but a consumer
reading `afr_frame_gpu` alone would conclude the frame ran on the secondary.
Low report-semantics gap; no archived fallback frame exercises it.

### Low 2 — unit coverage is limited to the two helpers

`afr_frame_assignment` covers only `AfrFrameGpu`/`AfrFrameSeed`
(`tests/vultra_tests.cpp:2629-2638`). There is no unit test for
`RenderAfrFrames` primary-worker failure, secondary exclusion, fallback on
error/mismatch or `fail`-count bookkeeping, and no unit/API test for
`PresentLoop`'s frame-sequence validation, cyclic indexing, checksum or
no-bar behavior. The primary worker/full-frame failure, secondary-worker
exclusion and primary-reference failure branches are correct by inspection
(`render_bench.cpp:821-836`, `858-879`) but untested; the primary failure is not
silently treated as success, which is the important behavior. The current
GPU/evidence runs cover the happy path; the failure paths are code-only. Low.

### Low 3 — CLI failure/report and option semantics

Early AFR failures (no frames, no primary GPU) print an error and return 3
without writing the JSON report (`main.cpp:1879`, `1892`); a report with the
AFR fields would make failures auditable. `--afr-unique-frames` is accepted
without `--present-afr` and has no effect. `base_checksum` for a sequence is the
first frame only (`present_loop.cpp:708-711`), not a sequence/cycle checksum;
the per-unique-frame checksums are in `afr_frame_checksums`, so this is mostly a
field-name/documentation nuance. Low.

### Low 4 — N-GPU support is broader than the documented two-GPU probe

`AfrFrameGpu`/`RenderAfrFrames` use modulo over all successfully created
workers, so `--present-afr` with three selected GPUs alternates 0,1,2; the docs
and test cover two. With no `--gpus`, all usable GPUs are selected, so the
documented single-GPU fallback requires an explicit `--gpus 0`. This is a
scope/documentation gap, not a correctness defect in the two-GPU evidence. Low.

### Low 5 — fallback success semantics

`result.success` is based on the frame count, and the CLI's success is
`loop.success`, so a run with fallback frames still reports
`success=true`/exit 0 and `outcome=afr-loop-validated`. `afr_fallback_frames`
records the degradation, but the outcome name suggests full AFR equivalence.
Low report-semantics issue; the archived runs have zero fallbacks.

### Low 6 — stale "AFR is not implemented" statement

`KNOWN_ISSUES.md:548` still says "AFR is not implemented; temporal effects
require compatibility detection first." That contradicts K-055 in the same file
(`KNOWN_ISSUES.md:529-535`) and the partial status in `TASKS.md:21-26,137`.
Reword it to "live game AFR is not implemented" so the absolute claim does not
contradict the precomputed probe. Low documentation consistency issue.

## Verification performed

1. Inspected `git show 235b0c3` and the helper, renderer, presentation, CLI,
   test and docs changes. Verified the helper test and the frame/seed formulas.
2. Ran `build\bin\vultra_tests.exe`: **87 tests, 0 failures**.
3. Ran `vultra_bench --present-afr --gpus 0,1 --frames 15 --fps 30
   --afr-unique-frames 3`: exit 0, 15/15 presented and validated, 0 readback
   mismatches, 0 fallbacks, unique frame GPUs `0,1,0`, 30.000 fps, p95 paced
   33.081 ms.
4. Ran `vultra_bench --present-afr --gpus 0 --frames 15 --fps 30
   --afr-unique-frames 3`: exit 0, 15/15, 0 mismatches/fallbacks, frame GPUs
   `0,0,0`, `single_gpu_fallback=true`.
5. Inspected the archived 60/60, 30/30, 30/30 and single-GPU JSONs: frame
   counts, checksums, frame-GPU sequences, pacing and readback fields match the
   claims; all fallback fields are zero except the single-GPU mode flag.
6. Verified `PresentLoop`'s sequence validation, cyclic copy, no-bar branch,
   first-frame `base_checksum` and success criteria by inspection; the short
   runs exercise five cycles of the three unique frames.
7. Reviewed `RenderAfrFrames` ownership: `unique_ptr<RenderWorker>` workers,
   full-frame image/staging allocations, host frame vectors and checksum
   bookkeeping; no leak or dangling reference was found. The primary worker
   failure path returns an error, not a successful single-GPU result.
8. Confirmed the evidence build `af0ebb17cb72` has the same source/tests as
   `235b0c3`; only docs/evidence differ.
9. Cross-checked T-122 wording in `TASKS.md`, `PROJECT_STATE.md`,
   `docs/GOAL_STATUS.md`, `KNOWN_ISSUES.md` and `CHANGELOG.md`; found the stale
   "AFR is not implemented" line at `KNOWN_ISSUES.md:548`.

## Decision

**Accept as experimental for the deterministic precomputed AFR probe.** No
Critical or High defects. The alternating-frame assignment, frame-specific
seeds, primary-reference rendering, full-frame composition, precomputed
sequence presentation, cyclic ordering, pacing and per-frame readback all work
on the archived and independently reproduced two-GPU and single-GPU runs. The
docs are honest that this is precomputed/host-staged and not live game AFR,
temporal-compatible, concurrent or zero-copy.

The one Medium finding is the unexercised fallback substitution path combined
with the docs' claim that fallback is validated. Before calling fallback
validated, add a forced-mismatch/failure control and archive at least one
fallback frame, or soften `BENCHMARKS.md`/`DECISIONS.md` to say fallback is
implemented and the archived runs had zero fallbacks. The remaining findings
are Low: fallback-frame GPU metadata, limited unit coverage (including the
code-only worker-failure paths), CLI failure-report and option semantics, N-GPU
scope, fallback success semantics and the stale `KNOWN_ISSUES.md` AFR statement.
None of these invalidates the archived zero-fallback result.
