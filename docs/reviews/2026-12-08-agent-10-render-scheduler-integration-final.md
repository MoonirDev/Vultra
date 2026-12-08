# Agent 10 final review - T-016a render-benchmark scheduler integration

## Scope

Final verification of T-016a at HEAD `ee35b86` (`1bf8b66` source/docs fix,
`ee35b86` regenerated evidence), build `1bf8b66814fc`, 103 tests. The working
tree was clean before this review file was added. No source code was modified.

## Verification

### High fix - out-of-range GPU crash

`ValidateGpuIndices` bounds-checks every selected index before the scheduler
primary block (`main.cpp:2306-2311`, `common.hpp:64-75`). Reproduced:

```
vultra_bench --benchmark render --width 320 --height 64 --iterations 1 --gpus 9 --scheduler-cost-model
```

It now exits **2** with `requested GPU index 9 is not usable` instead of the
previous `0xC0000409` abort. The non-scheduler path remains safe. The helper
test `benchmark_gpu_index_validation` covers valid, invalid and short-count
cases (`tests/vultra_tests.cpp:939-948`). **High closed.**

### Calibration gating and default behavior

Full-depth calibration is gated by `options.scheduler_cost_model`
(`render_bench.cpp:520-531`). A fresh default 1080p run produced weights
**0.718615/0.281385**, tiles 769/311, no scheduler object, and validated
pixel-exactly. This is within noise of the archived 0.7190/0.2810, 770/310 and
the reported 0.7169/0.2831, 767/313. The non-scheduler `WeightsFromThroughput`
path (`render_bench.cpp:742`) keeps the reduced calibration. Medium 1 remains
closed.

### Primary and first-worker guard

`--gpus 1,0 --scheduler-primary 0` exits 0, uses the PCI-sorted RTX 5060
reference (primary 0), and reports GPU indices `0,1` with aligned link/latency
arrays. `--scheduler-primary 1` exits 2 with the sorted-reference message.
`render_bench.cpp:637-644` now fails closed if `calibrated.front()` is not the
first worker, so the auto primary and the measured single reference cannot
diverge. **Medium 2 remains closed.**

### Three scheduler commands

- Archived evidence on build `1bf8b66814fc`: 1080p model +4.3%, measured 0.92x;
  4K model +22.2%, measured 0.85x; distributed times under-predicted by 18.9%
  and 40.2%; enforce selects single and exits 0. The reports carry schema 2,
  primary 0, link rates, measured latencies and reasons.
- Fresh runs: 1080p model +23.8%, measured 0.96x; 4K model +25.8%, measured
  0.99x; enforce `distributed-skipped-scheduler`, exit 0, single checksum
  `0x26a9e409faf60b5e`. The link-state/run variance is the documented behavior;
  the enforced path and report shape were stable.
- `vultra_tests.exe`: **103 tests, 0 failures**.

### Failure-path JSON

A forced model failure (`--scheduler-target lowest-latency
--scheduler-latency 1e308,1e308`) produced `status=failed` with a `scheduler`
object retaining `target`, `primary_gpu=0`, complete GPU/link/latency arrays and
`scheduler cost model failed: single-GPU cost is invalid`. The first-worker
guard failure occurs before `scheduler_used` is set (`render_bench.cpp:637-650`)
and therefore has only the top-level failure message; see Low 2.

### Documentation and evidence

The stale status and limitations text is fixed
(`docs/SCHEDULER_COST_MODEL.md:3-5,208-212`). `BENCHMARKS.md`, `CHANGELOG.md`,
`PROJECT_STATE.md`, `TASKS.md`, `docs/GOAL_STATUS.md` and K-057 now carry the
`1bf8b66814fc` evidence (1080p +4.3%/0.92x, 4K +22.2%/0.85x, under-predictions
18.9%/40.2%, forced single) and the experimental/off-by-default/composition
caveats. Earlier 4K variance (1.15x) is disclosed.

## Findings by severity

### Critical

None.

### High

None. The out-of-range crash is closed.

### Low 1 - the scheduler-object description omits primary/latency

`docs/SCHEDULER_COST_MODEL.md:148-149` still says the scheduler object contains
"GPU indices and link rates" but not the now-added `primary_gpu` and
`latency_ms`. The BENCHMARKS section lists them. Documentation nit; Low.

### Low 2 - first-worker guard failures do not emit a scheduler object

The guard at `render_bench.cpp:637-644` returns before `scheduler_used = true`
(`:650`). A failure there has status `failed` and the guard message, but no
`scheduler` object/primary/reason fields. Since this is a scheduler-specific
failure, recording the attempted primary and an error reason would make the
report as auditable as later model failures. Low.

### Low 3 - bounds validation is positional, and the sorted reference can include unusable GPUs

`ValidateGpuIndices` checks `index < gpu_list.size()` and the subsequent lookup
uses `gpu_list[index]` (`main.cpp:2306-2335`). This is correct while
`GpuInfo.index` is the dense enumeration position, which it is on this machine.
The CLI sort also includes selected GPUs that `RenderWorker` later filters as
unusable; the render guard fails closed, but the CLI's reference index may not be
the actual first created/calibrated worker in that configuration. A lookup by
`GpuInfo.index` over the usable set would remove both assumptions. Low.

### Low 4 - no CLI-level regression test for the crash path

The new unit test covers `ValidateGpuIndices`, but there is no CLI/benchmark test
that exercises `--gpus 9 --scheduler-cost-model` through the full argument path;
the manual check returns exit 2. This is a test-coverage nit only. Low.

## Decision

**Accept as experimental.** The High out-of-range crash is fixed; Medium 1,
Medium 2 and the previously addressed Lows are closed. Calibration is gated,
the sorted primary and first-worker reference are consistent, pre-work validation
is in place, failure/success scheduler JSON carries primary/reason/latency,
enforce exits 0 with exact single output, and 103 tests pass. Evidence and docs
are honest that the model is inaccurate, off by default, render-only, and that
compute/runtime integration and composition calibration remain T-016b.

Residual Lows are documentation/report-completeness nits (scheduler-object field
description, guard-failure JSON, positional/unusable index assumptions, and a CLI
regression test for the crash path). No Critical or High finding remains.
