# Agent 10 follow-up review - T-016a render scheduler fixes

## Scope

Follow-up to `docs/reviews/2026-12-08-agent-10-render-scheduler-integration.md`,
reviewing `67c7c3c` (source/docs fixes) and `6c6e3ae` (regenerated evidence).
HEAD `6c6e3ae`; build `67c7c3cf2163`; 102 tests. The working tree was clean
before this review file was added. No source code was modified.

## Verification

### Medium 1 - calibration gating

The full-depth calibration is now gated by `options.scheduler_cost_model`
(`render_bench.cpp:516-527`): default runs use `min(render_layers, 8)` /
`min(render_passes, 8)`, while scheduler runs use the actual depth. A fresh
default 1080p benchmark produced weights `0.717936/0.282064`, tiles 768/312,
with no scheduler object in the report. This is close to the archived
`0.7190/0.2810`, 770/310 and to the reported `0.7169/0.2831`, 767/313. The
non-scheduler `WeightsFromThroughput` path (`render_bench.cpp:742`) therefore
keeps the historical calibration. **Medium 1 closed.**

### Medium 2 - sorted primary validation

The CLI now copies the selected GPUs, runs `SortGpusForBenchmark`, and validates
`--scheduler-primary` against the sorted reference (`main.cpp:2329-2340`).
With `--gpus 1,0`:

- `--scheduler-primary 0` exits 0 and the report has primary 0, GPU indices
  `0,1`, link/latency arrays aligned.
- `--scheduler-primary 1` exits 2 with
  "benchmark scheduler primary must be the first selected GPU after the
  benchmark PCI sort (GPU 0)".

The normal reordered control is fixed. **Medium 2 closed for sorted usable
GPUs.** A residual edge remains when the first sorted selected GPU is unusable
or fails calibration (see Low 2).

### Addressed Lows

- Negative `--scheduler-latency` is rejected before GPU work
  (`main.cpp:2323-2326`), as are `--scheduler-cost-model --single-only`
  (`main.cpp:2284-2287`), link count mismatches and zero/negative links. All
  reproduced as exit 2.
- Failed scheduler paths now set `scheduler_used`, `scheduler_target` and
  `scheduler_reason` before returning (`render_bench.cpp:638-710`). A forced
  failure (`--scheduler-target lowest-latency --scheduler-latency 1e308,1e308`)
  produced status `failed`, `scheduler` present, primary 0, links/latencies and
  reason `scheduler cost model failed: single-GPU cost is invalid`.
- Success reports include `primary_gpu`, `link_mib_per_s` and `latency_ms`
  (`report.cpp:215-237`); verified on the 1080p, 4K, enforce and reordered-primary
  reports.
- `harness.hpp:27-28` now says links are measured per run and the maps
  override; `TASKS.md:149` no longer says predictions disagreed in both
  directions. The new test `report_scheduler_json_and_enforced_skip` covers the
  scheduler JSON fields and `SuiteResult::all_valid()` accepting
  `distributed-skipped-scheduler` (`tests/vultra_tests.cpp:877-938`).

### Three scheduler commands

- Archived evidence: 1080p model +17.1%, measured 0.94x; 4K model +26.8%,
  measured 1.15x; distributed times under-predicted by 28.7% / 25.6%; enforce
  selects single and exits 0. The reports carry build `67c7c3cf2163`, schema 2,
  and the new primary/latency fields.
- Fresh runs: 1080p model +20.5%, measured 1.25x; 4K model +23.6%, measured
  0.40x (a degraded 23.78 ms transfer sample); enforce
  `distributed-skipped-scheduler`, exit 0, single checksum. The differences are
  link-state/run variance, which K-057 and the docs explicitly acknowledge; the
  strategy selections and enforce behavior were stable.
- `vultra_tests.exe`: **102 tests, 0 failures**.

## Findings by severity

### Critical

None.

### High 1 (new) - out-of-range `--gpus` crashes the scheduler benchmark path

The CLI builds `selected_infos` with `gpu_list[index]` without a bounds check
(`main.cpp:2329-2333`). The render harness normally validates requested indices
and returns a clean "GPU index ... was not enumerated" error, but the scheduler
validation runs before the harness. Reproduced:

```
vultra_bench --benchmark render --width 320 --height 64 --iterations 1 --gpus 9 --scheduler-cost-model
```

The process aborts with exit `-1073740791` (`0xC0000409`, stack buffer
overrun) instead of exit 2. The same command without `--scheduler-cost-model`
returns exit 2 with "requested GPU index 9 was not enumerated".

This is a regression introduced by the new sorted-primary validation. Validate
`selected` against `gpu_list.size()` (or look up by `gpu_info.index`) before
indexing; preferably reuse the harness validation. High: a malformed user input
crashes the process.

### Low 1 - the limitations section still says benchmark integration is not done

`docs/SCHEDULER_COST_MODEL.md:211-212` still says "Benchmark and runtime
integration are not done. T-016a tracks wiring the model into the distributed
benchmark planner..." while the T-016a section at `:141-166` documents the
render integration that now exists. Update the limitation to "runtime and
compute benchmark integration remain T-016b." Low.

### Low 2 - reference/calibration edge cases remain for unusable or uncalibrated first GPUs

The CLI sorts all selected `gpu_list` entries, including GPUs that
`usable_for_benchmark()` later filters out; the render benchmark filters
unusable GPUs and can exclude a worker that fails calibration. The explicit
primary check is against `calibration.front()`, while the single reference is
`workers.front()`. If the first sorted selected GPU is unusable or fails
calibration, the CLI/render reference can differ and the model's single-GPU
baseline may not be the measured reference. This is an edge case, but the
primary/reference binding should use the same filtered/calibrated set. Low.

### Low 3 - failure-path report defaults and test coverage

On a failure inside the calibration loop (e.g. no measured link for the first
GPU), `scheduler_primary_gpu` is still its default 0 and the link/latency arrays
may be partial, because the primary is set after the loop
(`render_bench.cpp:674`). The new unit test covers the success JSON shape
and `all_valid`, but not a failed scheduler report or the CLI out-of-range path
(the High above). Low.

## Decision

**Not accepted as closed yet. Medium 1, Medium 2 (normal sorted case) and the
addressed Lows are closed, but the new High out-of-range `--gpus` crash is a
regression that must be fixed before T-016a is considered complete.** After
adding the bounds/usable-index validation (and preferably a CLI regression test
for it), the feature can be accepted as experimental: the calibration gating,
sorted primary control, pre-work validation, failure JSON, report fields,
enforce path and 102-test suite are otherwise coherent, and the evidence/docs
honestly state the model's inaccuracy and link-state variability.
