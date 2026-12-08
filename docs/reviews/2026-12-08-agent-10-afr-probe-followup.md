# Agent 10 follow-up review — T-122 forced-fallback control

## Scope

Follow-up to `docs/reviews/2026-12-08-agent-10-afr-probe.md`, reviewing commit
`ca5bedb` ("Exercise AFR fallback control (T-122 review fixes)"), parent
`235b0c3`. The scope is the prior review's Medium (fallback substitution was
documented as validated but never exercised) and its actionable Lows: forced
secondary-frame corruption, assigned/effective GPU reporting, fallback outcome,
AFR flag validation, the early-failure JSON path, N-GPU documentation and the
stale known-issues line. The source tree was not modified; verification used the
existing `b883aaca1e34` build and temporary reports.

## Evidence checked

### Forced-fallback control

`AfrRenderOptions::force_secondary_mismatch` (`internal.hpp:25-27`) is wired
from `--afr-force-fallback` (`main.cpp:1887`). After a secondary frame renders
successfully and before the primary-reference comparison, the host frame's first
pixel is XORed only when `slot != 0 && !fell_back`
(`render_bench.cpp:869-872`). Slot 0 (primary) frames skip the hook, and a
secondary frame that already fell back from a render failure also skips it. The
reference is rendered separately on `workers[0]` (`:873-878`), is never mutated,
and a mismatch replaces the secondary frame with the reference (`:879-884`).
`frame_assigned_gpu_indices` records the assigned GPU, while
`frame_gpu_indices` records the primary index when `fell_back`
(`render_bench.cpp:890-892`).

The archived forced run
(`docs/benchmarks/2026-12-08-afr-forced-fallback.json`) reports 1 fallback,
assigned GPUs `0,1,0`, effective GPUs `0,0,0`, fallback flags `0,1,0`, 15/15
presented/validated, 0 readback mismatches and
`outcome=afr-loop-validated-with-fallback`. Its per-unique-frame checksums
(`0x02a387f74fe314e6`, `0xf6fb342d967487af`, `0x85ecb27c2dcee950`) are exactly
the normal run's primary-reference checksums, including frame 0. This confirms
the corrupted secondary frame was replaced before presentation and that no
primary frame was altered.

### Reporting and outcome

`main.cpp:1984-2001` adds `afr_force_fallback`, adds
`afr_frame_assigned_gpu`, keeps `afr_frame_gpu` as the effective GPU after
fallback, and selects `afr-loop-validated-with-fallback` when
`afr_fallback_frames > 0`. The forced and normal reports are coherent:
assigned/effective are equal (`0,1,0`) with no fallback, and diverge to
`0,1,0`/`0,0,0` when the forced secondary frame falls back. `success` remains
true when the paced loop validates every presented frame.

### Validation and early failure

`main.cpp:1712-1715` rejects `--afr-unique-frames` and `--afr-force-fallback`
without `--present-afr` with exit 2; both were tested. The early-failure path
(`main.cpp:1889-1907`) creates a minimal JSON object (`tool`, `success=false`,
`outcome=afr-render-failed`, `error`, `build`, `timestamp`), writes it to the
requested or unique report path, prints that path and returns 3. It does not
check the `WriteTextFile` result (Low 3).

### Tests, evidence and docs

`tests/vultra_tests.cpp:2629-2639` adds `AfrFrameGpu(5, 3) == 2` to the existing
assignment/seed test; the suite remains 87/87. All five AFR reports in
`ca5bedb` carry build `b883aaca1e34`. `b883aaca` is a sibling of `ca5bedb` with
identical source/tests (the diff is only the five benchmark JSONs); its own
JSONs are the older `af0ebb17cb72` set. The build ID therefore identifies the
source commit, not the evidence commit; the regenerated reports live in
`ca5bedb`.

The regenerated 60/60 report is 30.000291 fps with p95 paced 33.0805 ms. The
regenerated RTX 3050+AMD report is still 30/30 validated with 0 mismatches, but
its pacing is 28.71 fps and p95 50.61 ms; the docs make no pacing claim for that
pair. `BENCHMARKS.md`, `DECISIONS.md`, `KNOWN_ISSUES.md` and `TASKS.md` now
document `frame % gpu_count`, N-GPU acceptance with only two-GPU pairs
validated, and the forced-fallback evidence; `KNOWN_ISSUES.md:551` replaces the
stale "AFR is not implemented" line. `BENCHMARKS.md:2160-2161`, `TASKS.md:120`,
`PROJECT_STATE.md:144` and `CHANGELOG.md:799` still cite the earlier
29.95 fps / 33.075 ms numbers (Low 1).

## Findings by severity

### Critical

None.

### High

None.

### Medium

None. Prior Medium 1 is **closed**. The forced control corrupts only a
secondary frame, the primary reference is rendered separately, and the archived
substitution is proven by the fallback flag, the effective-GPU sequence and
checksums that match the normal primary output. This exercises the
mismatch/substitution path end-to-end rather than only by inspection.

### Low 1 — regenerated evidence timing is stale in the docs

The current 60/60 archived report records 30.000291 fps and p95 paced
33.0805 ms, but `BENCHMARKS.md:2160-2161`, `TASKS.md:120`,
`PROJECT_STATE.md:144` and `CHANGELOG.md:799` still cite 29.95 fps / 33.075 ms
(the older `af0ebb17cb72` run). Update the numbers to the regenerated report, or
state explicitly that the quoted timing is from the earlier build. Low
documentation/evidence mismatch; the 60/60 count and zero-fallback claim are
still correct.

### Low 2 — the forced control can silently be a no-op

The corruption hook requires `slot != 0` (`render_bench.cpp:869`). A single-GPU
run, or a run with only one unique frame, has no secondary frame to corrupt.
The CLI accepts the flag in those cases. A reproduced
`--present-afr --gpus 0 ... --afr-force-fallback` run exits 0 with
`afr_force_fallback=true`, `afr_fallback_frames=0`,
`afr_single_gpu_fallback=true` and `outcome=afr-loop-validated`. The report
exposes the absence of a fallback, but a "forced fallback" run that verifies
nothing is easy to misread. Consider rejecting the flag when fewer than two
workers or fewer than two unique frames are available, or add an
`afr_force_fallback_exercised` field and fail/warn when it is false. Low.

### Low 3 — early-failure report write result is ignored, and the report is minimal

`main.cpp:1902` calls `WriteTextFile` without checking the result, while the
normal path checks it and returns 2 on failure (`main.cpp:2010-2013`). The error
message at `main.cpp:1905-1906` still prints `(report: <path>)` even if writing
failed. The failure object also omits `afr`, `schema`, dimensions, GPU names,
requested unique-frame count and the force-fallback flag, so an early failure is
less auditable than a completed run. Check the write result and include the AFR
context. Low.

### Low 4 — unit coverage is still limited

The suite remains 87 tests; the only new assertion is the three-GPU modulo case
(`tests/vultra_tests.cpp:2633`). There is no unit test for the forced-mismatch
hook, assigned/effective bookkeeping, the `afr-loop-validated-with-fallback`
outcome, or the early-failure report. The forced control is exercised by the
archived GPU run, but the secondary render-failure fallback and
primary-reference-failure branches remain code-inspected only. Extracting small
pure helpers for effective-GPU/outcome calculation and testing them would
reduce regression risk. Low.

### Low 5 — single-GPU mode fallback still reports a normal outcome

The outcome branch depends only on `afr.fallback_frames`
(`main.cpp:1997-2001`), not `afr.single_gpu_fallback`. The regenerated
single-GPU report has `afr_single_gpu_fallback=true` but
`outcome=afr-loop-validated`, which still reads like a normal alternating-AFR
validation. The flag distinguishes the case, but an outcome such as
`afr-loop-validated-single-gpu` (or an explicit note) would be clearer. Low.

### Low 6 — report semantics: base checksum and schema version

`base_checksum` for a sequence remains the checksum of the first frame only
(`present_loop.cpp:708-711`), not a sequence/cycle checksum; the per-unique-frame
checksums are in `afr_frame_checksums`, so this is mostly a documentation
nuance carried over from the prior review. Also, `afr_frame_gpu` changed
meaning from assigned to effective while the report still says `schema: 1`; the
new `afr_frame_assigned_gpu` field mitigates this, but external consumers keyed
to schema 1 may need a schema bump or a note. The forced report records only
post-substitution checksums, so the JSON alone shows that a fallback occurred
but not the corrupted secondary checksum; recording the pre-substitution
checksum would make the forced mismatch independently auditable. Low.

## Verification performed

1. Inspected `git show ca5bedb` and the complete source, test, docs and evidence
   diff; verified the forced-corruption condition, reference render and
   assigned/effective bookkeeping.
2. Ran `build\bin\vultra_tests.exe`: **87 tests, 0 failures**.
3. Ran `vultra_bench --present-afr --gpus 0,1 --frames 15 --fps 30
   --afr-unique-frames 3 --afr-force-fallback`: exit 0, 15/15 presented and
   validated, 0 readback mismatches, 1 fallback, assigned `0,1,0`, effective
   `0,0,0`, fallback `0,1,0`, outcome `afr-loop-validated-with-fallback`, and
   checksums identical to the normal run.
4. Ran the same command without `--afr-force-fallback`: exit 0, 15/15, 0
   mismatches/fallbacks, assigned = effective `0,1,0`, outcome
   `afr-loop-validated`.
5. Confirmed `--afr-unique-frames 3` and `--afr-force-fallback` without
   `--present-afr` both print the requirement error and exit 2.
6. Ran a forced single-GPU probe to test the no-op case: exit 0,
   `afr_force_fallback=true`, 0 fallbacks, `afr_single_gpu_fallback=true`,
   effective `0,0,0`, outcome `afr-loop-validated` (Low 2).
7. Inspected all five archived AFR JSONs: fields and counts are coherent, all
   carry build `b883aaca1e34`, the forced run has 1 fallback with assigned
   `0,1,0`/effective `0,0,0`, and the normal/AMD/single-GPU runs have matching
   assigned/effective sequences.
8. Compared the regenerated 60/60 timing (30.000291 fps, p95 33.0805 ms) with
   the docs' 29.95/33.075 ms and checked the 3050+AMD pacing outlier (28.71 fps,
   p95 50.61 ms); the docs do not claim pacing for that pair.
9. Confirmed `b883aaca` has the same source/tests as `ca5bedb` (only the five
   benchmark JSONs differ) and that its own JSONs are the older
   `af0ebb17cb72` evidence.

## Decision

**Accept as experimental; prior Medium 1 is closed.** The forced-fallback
control is correctly scoped to secondary frames, the primary reference and
primary frames are unchanged, the substituted frame is the primary reference,
and the effective/assigned GPU and outcome fields report the degradation
coherently. The archived 15/15 run with 1 fallback and 0 readback mismatches is
the evidence the prior review asked for.

No Critical, High or Medium defects remain. The Lows are report/docs/test
hygiene: stale timing in the docs, a forced control that can be a no-op,
ignored early-failure write errors, limited unit coverage, the single-GPU
outcome label and report-schema/base-checksum semantics. None invalidates the
forced-fallback evidence or the experimental scope. Recommended follow-up:
update the timing citations, check the early-failure write result, warn or fail
when `--afr-force-fallback` cannot exercise a secondary frame, and add unit
coverage for effective-GPU/outcome calculation.
