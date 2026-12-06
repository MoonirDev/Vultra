# Independent follow-up review — fix pass

- Date: 2026-12-06
- Reviewer role: Agent 10 (Security / Compatibility / Review)
- Reviewed commit: `2081c7c` (initial experimental milestone plus the first
  fix pass)
- Verdict at review time: **conditional experimental acceptance only**.
  No Critical findings; one High finding, seven Medium findings, and a set of
  Low/documentation issues.

This record summarizes the reviewer's findings and the implementer's response.
The reviewer did not approve the response; a further independent pass is still
required before the milestone is described as reviewed.

## High finding

| ID | Finding | Response |
|----|---------|----------|
| H-1 | With fewer image rows than calibrated GPUs, the scheduler emitted one tile for one GPU while the benchmark still set `distributed=true` / `distributed_validated=true`. `--width 64 --height 1` exited 0 and claimed distributed validation. | **Fixed.** Added `DistributedCoverageComplete()`; both compute and render now require at least two participating tiles and full calibrated-GPU coverage before marking a distributed run. The same workload now reports `distributed-skipped`, `success=false`, `distributed_validated=false` and exits 3. Unit test covers the one-row plan. |

## Medium findings

| ID | Finding | Response |
|----|---------|----------|
| M-1 | Legacy reports (no `multi_gpu_requested` / `distributed_validated`) could still show green validated cards for a requested-but-skipped run. | **Fixed.** Report schema is now 2; the launcher marks missing schema/workload/multi-GPU fields as legacy, shows an amber `unverified` pill and a legacy message, and never claims suite-level validation for them. Screenshot evidence added. |
| M-2 | Report GPU state conflated `selected`, `usable` and `participated`; the launcher could show a usable GPU as UNAVAILABLE or overwrite live scan state. | **Fixed.** Reports now serialize `usable`, `selected` and `participated`; the launcher uses `usable` for hardware state and only copies report GPU entries when no live scan exists. Benchmark results record `participating_gpus`. |
| M-3 | Launcher did not consume `build`, `workload`, `multi_gpu_requested`, per-result `distributed_validated` or `summary.all_valid`; schema stayed at 1. | **Fixed.** Parser/model/UI consume all fields, display the loaded workload and build, gate validation on the suite fields, and schema is 2. |
| M-4 | `build` was a compile-time `__DATE__`/`__TIME__` string and could identify a stale object rather than the linked binary. | **Fixed at configure time.** CMake now embeds an ISO timestamp and short git commit (with `-dirty` when applicable). `build.ps1` configures on every build. A direct `ninja` invocation without reconfiguring can still carry the previous ID (documented). |
| M-5 | CLI exited 0 when the JSON report could not be written. | **Fixed.** Report-write failure now exits 2. Verified with a valid run targeting `Z:\no-such-drive\report.json`. |
| M-6 | Cited evidence did not prove the launcher's full-suite argument path because it used `--quick`. | **Fixed evidence.** A launcher full-suite run with a temporary 320x256 configuration recorded `compute_passes=3`, `render_passes=5`, `render_layers=2` and validated both workloads. Screenshot and report archived. |
| M-7 | Kill-on-close job attachment was best-effort and failure was not surfaced. | **Improved.** The child is now created suspended, attached to the job, then resumed; `ProcessResult::kill_on_close` records success and the launcher logs a warning when attachment fails. The residual suspended-creation window is documented. |

## Low findings addressed

- Use-after-move report path in the launcher status messages: fixed.
- `--quick` overriding explicit workload options: documented in `--help`.
- `validation_requested` now records the request; `validation_enabled` records
  the effective layer state.
- `single.executed` / `multi.executed` are set only after the corresponding
  measurement completes.
- `LoadProfiles` now detects iterator/increment errors.
- Profile filenames use a stable hash suffix for unsafe IDs and prefix Windows
  reserved device names; the profile test uses an injected temporary directory
  and checks collisions/reserved names.
- Initial window size is DPI-scaled.
- Activity panel height follows the number of retained lines.
- Report filenames get a numeric suffix instead of reusing an existing path.
- Reports from unexpected child exit codes are displayed but not treated as
  validated.
- UI wording/metrics now require distributed validation before green speedup or
  `0 px`; explicit single-GPU runs remain valid.
- Degenerate zero-pass/zero-layer workloads and dimensions above 8192 are
  rejected by the CLI.

## Verification performed by the implementer

- Release build with `/W4 /WX`: pass.
- Unit tests: 14/14 pass; CTest 1/1 pass.
- `--width 64 --height 1`: `distributed-skipped`, exit 3
  (`docs/benchmarks/2026-12-06-post-review-h1-small.json`).
- Valid run with unwritable JSON path: report-write failure, exit 2.
- `--single-only`: one logical device created, `single-gpu-only`, exit 0.
- Launcher quick run: 32/16 passes, both `validated`, report loaded in the UI.
- Launcher full-suite run: 320x256, 1 iteration, 3 compute / 5 render passes,
  2 layers, both `validated`, exit 0; report loaded in the UI
  (`docs/benchmarks/2026-12-06-launcher-full-suite-post-review-small.json`).
- Launcher legacy-report probe: amber `unverified`, legacy message, no green
  suite validation (`docs/evidence/launcher-legacy-report-2026-12-06.png`).
- Final post-review reports use schema 2 and build
  `2026-12-06T14:21:36Z 7767c9057857`.
- After evidence generation, the profile test was given unique temporary paths
  so concurrent test runs cannot race. This test-only change does not alter the
  benchmark code covered by the reports.

## Remaining gaps

- A fresh independent pass over these fixes has not been completed.
- Automated tests for the launcher parser, legacy reports, full-suite argument
  construction and job attach failure are still missing (T-024/T-028).
- Cross-vendor, split graphics/compute queue families, 3+ GPUs, eGPU and
  high-DPI layouts remain untested.
- The build ID is generated at configure time, not link time.
- `profile.environment` is stored but not applied when launching games.
