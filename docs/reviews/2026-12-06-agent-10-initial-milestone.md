# Independent review — initial functional milestone

- Date: 2026-12-06
- Reviewer role: Agent 10 (Security / Compatibility / Review)
- Scope: first functional milestone (`T-001`–`T-008`), benchmark harness,
  scheduler, launcher, report format and claimed evidence.
- Verdict at review time: **conditional approval to commit as experimental**.
  The milestone was not approved as "complete and validated" until the High and
  Medium findings below were fixed or explicitly documented.

This record is a summary written by the coordinating agent from the independent
review's findings. It is not a self-approval: the reviewer did not approve the
implementer's fixes, and a follow-up independent pass is still required before
the milestone is described as reviewed.

## Findings and disposition

| ID | Severity | Finding | Disposition |
|----|----------|---------|-------------|
| R-001 | High | A requested multi-GPU run that fell back to one GPU or skipped the distributed path still wrote `success=true`, `status="single-gpu-only"` and `all_valid=true`. The launcher could show green "validated" and exit code 0. | **Fixed.** Added `multi_gpu_requested` and `distributed_validated` to reports. Skipped requested-distributed runs now use `status="distributed-skipped"`, `success=false` and exit code 3. `SuiteResult::all_valid()` and `distributed_validated()` enforce this. Launcher result cards show amber "not distributed" and `n/a` instead of green metrics. Regression tests added. |
| R-002 | Medium | Render validation allowed a 0.01% pixel mismatch tolerance (`kRenderMismatchToleranceFraction`), contradicting the documented zero-tolerance claim and ADR-005. | **Fixed.** Tolerance removed; any non-zero mismatch now fails with `status="mismatch"`. The `validated-with-tolerance` status was removed. |
| R-003 | Medium | The launcher's full suite passed `--passes <compute_passes>`, so render ran 128 passes instead of 32. UI text did not describe separate workloads. | **Fixed.** Added `--compute-passes` and `--render-passes`; `--passes` remains a compatibility alias. `BenchmarkPreferences` stores both values and the launcher passes both. The Benchmark page shows the exact configured workload. |
| R-004 | Medium | Reports did not record workload identity (resolution, iterations, passes, layers, seed, multi-GPU request), so archived results could not be reproduced from the report alone. | **Fixed.** Reports now contain `workload` and top-level `multi_gpu_requested`/`build` fields. Earlier archived reports predate these fields and are labelled as such in `BENCHMARKS.md`. |
| R-005 | Medium | Malformed `--gpus` input was silently ignored, which selected all GPUs; an empty list could silently broaden a run. | **Fixed.** Parsing now rejects empty entries, non-numeric entries and duplicates with exit code 2. Verified manually with `--gpus "0,,1"`. |
| R-006 | Medium | The usability check accepted a compute-only queue family while the harness always submits compute on the graphics queue. A device with split graphics/compute families could be declared usable and then fail or be invalid. | **Fixed for the current design.** `usable_for_benchmark()` now requires the graphics family itself to advertise compute. Separate graphics/compute queue families remain unsupported and are documented in `KNOWN_ISSUES.md`. |
| R-007 | Medium | Closing the launcher could leave the benchmark child running; profile deletion used an unsanitized profile ID. | **Fixed.** The child is attached to a kill-on-close job object. Save and delete share a canonical filename sanitizer, and delete refuses paths outside the profiles directory. Profile-delete regression test added. A narrow pre-attachment race remains documented. |
| R-008 | Low | Potential UB when converting large JSON doubles to integers; Settings did not show the actual config path; minimum window size ignored DPI; a failed second `CreatePipe` leaked the first; `LoadProfiles` ignored iterator errors; `Device`'s destructor could call null function pointers after partial initialization; profile badges implied behavior; test coverage was thin. | **Addressed.** Numeric range guards, config-path text, DPI-scaled minimum size, pipe cleanup, `LoadProfiles` error handling, null-checked device teardown, "metadata only" profile badges, scroll-viewport hit-testing, and additional tests. Coverage is improved but still not comprehensive. |

## Verification performed after fixes

- Release build with `/W4 /WX`: pass.
- Unit tests: 14/14 pass.
- `vultra_bench --benchmark all --quick`: both workloads exact, report contains
  `workload`, `multi_gpu_requested=true`, `distributed_validated=true`.
- `vultra_bench --benchmark render --quick --single-only`: exit 0,
  `status=single-gpu-only`, `distributed_validated=false`.
- `vultra_bench --benchmark compute --quick --gpus 0`: requested distributed run
  correctly reports `distributed-skipped`, `success=false`, exit 3.
- Malformed `--gpus "0,,1"`: rejected with exit 2.
- Full 4K post-review run: archived as
  `docs/benchmarks/2026-12-06-post-review-4k.json`; see `BENCHMARKS.md`.
- Launcher UI post-review quick run: the Dashboard button spawned the child,
  the report recorded 32 compute / 16 render passes, and the UI loaded the new
  report without restart. Evidence:
  `docs/evidence/launcher-post-review-2026-12-06.png` and
  `docs/benchmarks/2026-12-06-launcher-post-review-quick.json`.

## Remaining review concerns

- A fresh independent pass over the fixes has **not** been completed. The
  implementer must not treat this disposition table as approval. The follow-up
  pass is recorded in `docs/reviews/2026-12-06-agent-10-follow-up.md`; a third
  pass is still pending.
- The launcher's full-suite path was corrected and the UI pass plumbing is
  confirmed by a manual quick run, but the "Run full suite" button itself is not
  covered by an automated UI test.
- Cross-vendor and split graphics/compute queue configurations remain untested.
- Test coverage is still thin around CLI parsing, report compatibility and the
  launcher's asynchronous child lifecycle.
