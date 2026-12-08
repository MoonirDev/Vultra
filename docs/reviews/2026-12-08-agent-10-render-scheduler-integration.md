# Agent 10 review - T-016a opt-in render-benchmark scheduler integration

## Scope

Independent review of T-016a at HEAD `44aba8c` (source `72253c6`, evidence
`44aba8c`), build `72253c634ea9`, 101 tests. The working tree was clean before
this review file was added. No source code was modified.

Reviewed `src/benchmark/render_bench.cpp`, `harness.hpp`, `report.hpp`/
`report.cpp`, `src/cli/main.cpp`, the T-016a docs/status rows and the three
`docs/benchmarks/2026-12-08-render-scheduler-*.json` reports. The feature is
opt-in, render-only and explicitly experimental; compute/runtime integration
and composition calibration remain T-016b.

## Evidence checked

### Calibration math and mapping

- Compute calibration runs at the requested `render_layers`/`render_passes`
  (`render_bench.cpp:520-521`), with `work = width * calibration_rows * layers
  * passes` and `throughput = work / median(gpu_busy)`
  (`render_bench.cpp:544-546`). The model uses
  `work_units_per_row = width * layers * passes`, so the units are consistent.
- Link rate is `calibration_mib / (median(copy_ms) / 1000)` where
  `calibration_mib = width * calibration_rows * 4 / MiB`
  (`render_bench.cpp:550-557`); latency is the median of
  `wall - gpu_busy - copy`, clamped at zero. The copy timestamp comes from the
  calibration tile's GPU-to-host-visible copy, and the 4-byte-per-pixel size
  matches the tile allocation.
- Calibration rows are capped at 384 (`render_bench.cpp:516`), so the link rate
  is an effective rate for that tile size and the compute throughput is scaled
  linearly to the full height. The archived single-GPU predictions are close
  (1080p 7.023 vs 6.956 ms; 4K 25.983 vs 26.062 ms), which supports the scaling
  at these sizes; the link rate is not a fixed bandwidth and varies with the
  measured run (see the fresh re-runs below).
- Per-GPU overrides are keyed by device index and take precedence over measured
  values (`render_bench.cpp:637-660`). A reordered `--gpus 1,0
  --scheduler-link 50,15031` run reported `gpu_indices=0,1` and
  `link_mib_per_s=15031,50`, confirming the index mapping is correct.
- Plan tiles are calibration-span slots; `calibrated[tile.gpu_index]` is the
  execution mapping (`render_bench.cpp:760-780`) and reported tiles use the
  worker's device label. The `result.weights` and plan come from the same
  evaluation (`render_bench.cpp:719-720`), and the coverage check uses the
  calibrated count (`:749-758`). The non-contiguous-label case is handled.

### Selection and execution

- The model is evaluated after the single-GPU reference and before
  distribution (`render_bench.cpp:630-705`). The scheduler object is populated
  on success; the distributed path uses the evaluation plan and transfer-aware
  weights.
- A validated run records `scheduler.target`, `selected_distributed`, `skipped`,
  `single_gpu_ms`, `distributed_ms`, `improvement`, `reason`, GPU indices and
  link rates (`report.cpp:215-231`). The 1080p and 4K evidence reports match.
- The model-recommends-single but non-enforce path still runs the distributed
  comparison, records `selected_distributed=false`, `skipped=false`, appends a
  message and validates exactly. Reproduced at 320x64.
- `scheduler` fields are absent when the model fails before
  `scheduler_used = true` (`render_bench.cpp:691-699`, `report.cpp:215`). See
  Low 1.

### Enforce path

`--scheduler-enforce` returns before distribution when the model selects single
(`render_bench.cpp:707-717`), with `status=distributed-skipped-scheduler`,
`success=true`, `distributed=false`, `distributed_validated=false`,
`speedup=1.0`, `scheduler_skipped=true`. The archived enforce report has
`scheduler.skipped=true`, `selected_distributed=false`, single checksum
`0x26a9e409faf60b5e`, 0 mismatched pixels and no distributed side. The CLI
suppresses the distributed-validation warning when this status is present
(`main.cpp:3306-3315`) and `SuiteResult::all_valid` explicitly accepts it
(`report.cpp:247-256`), so the process exits 0. Re-ran the documented enforce
command: exit 0, status `distributed-skipped-scheduler`, no warning, single
validated.

### CLI and default-off behavior

- `--scheduler-cost-model` requires `--benchmark render`, rejects `--benchmark
  compute`/`all`, rejects `--scheduler-plan`, rejects simulator row/frame
  options and `--scheduler-throughput`, and requires `--scheduler-enforce` to
  be paired with the cost model (`main.cpp:2267-2294`). Error paths for a
  missing benchmark, compute mode, plan+cost model, enforce without cost model,
  throughput with benchmark, link count mismatch, and zero/negative link all
  exit 2.
- `--scheduler-link` values must be positive; measured links are used when the
  flag is omitted. Negative `--scheduler-latency` is not rejected by the CLI
  (`main.cpp:2317-2318`); see Low 1.
- The explicit-primary CLI check compares against the unsorted
  `selected.front()` (`main.cpp:2320-2323`), while the render benchmark sorts
  selected GPUs by PCI (`common.hpp:47-60`), uses `workers.front()` as the
  single reference (`render_bench.cpp:510`) and checks the explicit primary
  against `calibration.front()` (`render_bench.cpp:664-672`). This is a real
  mismatch; see Medium 2.
- Without `--scheduler-cost-model` no scheduler object is added and the report
  schema/status behavior is unchanged. However, the calibration depth change is
  **not** gated by the flag; see Medium 1. A default 1080p run produced weights
  0.7158/0.2842 and tiles 766/314 versus the archived 0.7190/0.2810 and
  770/310; a quick run produced 0.7177/0.2823 versus 0.7194/0.2806. The
  difference is small but the calibration inputs are systematically different.
- `--scheduler-cost-model`/`--scheduler-enforce` with `--single-only` is
  accepted and silently ignored (exit 0, `single-gpu-only`, no scheduler
  object). See Low 3.

### Evidence and documentation

- All three reports carry build `72253c634ea9` and schema 2. The archived
  1080p result is model +21.9%, measured 1.24x; the 4K result is model +24.5%,
  measured 1.00x, with distributed time over-predicted by 25.1%; the forced
  50 MiB/s result selects single and enforces exit 0 with `all_valid=true`
  and `distributed_validated=false`.
- A fresh run of the three commands produced: 1080p model +9.8%, measured
  0.99x (links 28125/6277 vs archived 14859/6299); 4K model +13.1%, measured
  0.92x (links 20094/6312 vs archived 27699/6258); enforce status
  `distributed-skipped-scheduler`, exit 0. The docs explicitly says earlier
  runs varied with link state, so the archived 1080p agreement is one favorable
  sample, not a stable accuracy claim.
- The docs and status text are honest about the experimental scope, off-by-
  default behavior, possible disagreement, 4K over-prediction, fixed 0.33 ms
  composition and T-016b. Residual stale text is noted in Low 4.

## Findings by severity

### Critical

None.

### High

None.

### Medium 1 - the full-depth calibration change is not gated by the opt-in flag

`RunRenderBenchmark` enters calibration whenever multi-GPU is enabled
(`render_bench.cpp:513`) and now always uses the full `render_layers` and
`render_passes` (`:520-521`, `:527`). The resulting `throughputs` feed the
ordinary non-scheduler `WeightsFromThroughput` path (`:730`), so every
distributed render benchmark, including runs without `--scheduler-cost-model`,
gets different partition weights. The default 1080p observation above
(766/314 vs the archived 770/310) confirms the partition is not unchanged,
although the shift is small and may be partly run noise.

This contradicts the stated opt-in boundary ("off by default"; existing render
benchmarks unchanged). It also makes the archived pre-T-016a render evidence
less directly comparable. Gate the full-depth calibration on
`options.scheduler_cost_model`, or explicitly document the global calibration
change and re-baseline the affected render benchmarks. Correctness is not
affected (the default run still validated pixel-exactly), so this is Medium
rather than High.

### Medium 2 - explicit primary validation uses the unsorted CLI order, not the benchmark reference

The CLI requires `--scheduler-primary` to equal `selected.front()`
(`main.cpp:2320-2323`). The benchmark then sorts the selected GPUs by PCI
(`common.hpp:47-60`) and uses `workers.front()` as the single-GPU reference
(`render_bench.cpp:510`); the model's explicit-primary check is against
`calibration.front()` (`render_bench.cpp:664-672`). With `--gpus 1,0`:

- `--scheduler-primary 0` exits 2 with "must be the first selected GPU", even
  though GPU 0 is the sorted reference and the actual single GPU.
- `--scheduler-primary 1` passes the CLI but fails after GPU work with
  "benchmark scheduler primary must be the first calibrated GPU".
- Omitting the flag works: reference is the RTX 5060, scheduler GPU indices
  `0,1`.

The same mismatch can occur if the first worker fails calibration: the auto
primary becomes the first calibrated GPU, which may not be the
`workers.front()` reference used for the single measurement. Validate the
explicit primary against the sorted usable reference (and require that GPU to
be calibrated), or sort the CLI selection before validation. Medium user-facing
mapping defect.

### Low 1 - failed model paths omit the scheduler object, and negative latency is rejected late

`render_bench.cpp:691-698` returns `failed` before `scheduler_used = true`
(`:699`), and `report.cpp:215` only emits `scheduler` when that flag is set.
`--scheduler-latency -1,0.25` is accepted by the CLI (`main.cpp:2317-2318`)
because only link values are checked for positivity; the benchmark runs the
single reference and calibration, then reports `status=failed`,
`message=scheduler cost model failed: invalid link calibration`, with no
`scheduler` object. A failed scheduler run therefore cannot be distinguished
from "scheduler not requested" except by the message, contrary to the
"fields on every path" requirement. Validate nonnegative latency in the CLI
and/or emit a scheduler error object. Low.

### Low 2 - the scheduler report omits measured latency and primary

`report.cpp:216-230` records link rates but not `link_latency_ms` or the
primary device/slot. The model prediction depends on the measured latency
proxy, so the archived links alone cannot reproduce the predicted single/
distributed times. Add latency (and primary) to the scheduler object, or state
that the report is a summary rather than a reproducible calculation. Low.

### Low 3 - the flags are silently ignored with `--single-only`

`--scheduler-cost-model --single-only` exits 0 with `status=single-gpu-only`
and no scheduler object; `--scheduler-enforce` is likewise ignored. The
calibration/model block is inside the multi-GPU branch
(`render_bench.cpp:513`), and the CLI validation (`main.cpp:2295-2331`) does
not reject the combination. Reject the combination or document that the flags
have no effect when distribution is disabled. Low.

### Low 4 - residual stale docs/comments and missing integration tests

- `TASKS.md:149` (T-016b) still says T-016a predictions disagreed with the
  1080p/4K runs "in both directions"; the final evidence has 1080p agreeing
  and 4K over-optimistic in one direction.
- `harness.hpp:27-28` says link calibration "must be measured separately
  (Bridge/replay)", but T-016a measures it in-run and the maps are overrides.
- `BENCHMARKS.md:2326-2330` says throughput/link rates are supplied inputs and
  no GPU work is executed, then T-016a measures both; the paragraph is a
  T-016 model scoping statement that reads as if it also describes T-016a.
- The 101-test suite has no T-016a integration test for the calibration math,
  primary mapping, default-off behavior or enforce report; the primary ordering
  bug would have been caught by a CLI test. Low.

## Verification performed

1. Confirmed `git status` was clean at `44aba8c`; inspected `72253c6` and the
   evidence commit.
2. Ran `build\bin\vultra_tests.exe`: **101 tests, 0 failures**.
3. Confirmed all three reports carry build `72253c634ea9`; inspected the
   scheduler objects, summary `all_valid`/`distributed_validated`, statuses,
   links and checksums.
4. Re-ran the three documented render commands with temporary JSON paths:
   1080p model +9.8%, measured 0.99x; 4K model +13.1%, measured 0.92x;
   enforce `distributed-skipped-scheduler`, exit 0, no warning. The differences
   from the archived 1080p 1.24x / 4K 1.00x are link-state/run variance, which
   the docs and K-057 explicitly acknowledge.
5. Verified the enforced path sets `success=true`, `distributed=false`,
   `distributed_validated=false`, `scheduler.skipped=true`, reports the exact
   single checksum and exits 0; `all_valid` is true.
6. Verified the model-recommends-single but non-enforce path still runs and
   validates distributed output, with `selected_distributed=false`,
   `skipped=false` and an explanatory message.
7. Re-ran the error paths: cost model without `--benchmark render`, compute
   mode, plan+cost model, enforce without cost model, throughput with
   benchmark, link count mismatch, zero link and negative link all exit 2;
   negative latency exits 3 after GPU work with no scheduler object.
8. Exercised explicit-primary ordering with `--gpus 1,0`: primary 0 exits 2;
   primary 1 fails after GPU work; auto succeeds with the RTX 5060 reference
   and scheduler GPU indices `0,1`.
9. Verified override mapping with `--gpus 1,0 --scheduler-link 50,15031`:
   scheduler GPU indices `0,1`, links `15031,50`.
10. Ran default `--benchmark render` without the flag: no scheduler object;
    weights 0.7158/0.2842 and tiles 766/314 (archived 0.7190/0.2810 and
    770/310). Ran `--quick`: 0.7177/0.2823 versus archived 0.7194/0.2806.
11. Checked the T-016a/T-016b docs, K-057, PROJECT_STATE, GOAL_STATUS,
    ROADMAP, CHANGELOG and BENCHMARKS; the experimental/off-by-default/
    prediction-disagreement/composition caveats are present.

## Decision

**Accept as experimental.** The calibration units and index mapping, model
selection, plan-to-worker mapping, enforce status/exit path, optional overrides
and report provenance are coherent, and the evidence is honest about the model's
inaccuracy and fixed composition cost. The feature remains opt-in, render-only
and not a runtime optimizer.

Two Medium items should be fixed before T-016b or any wider use: the full-depth
calibration is currently applied to default render benchmarks despite the
opt-in claim, and explicit-primary validation uses the unsorted CLI order rather
than the PCI-sorted benchmark reference (reordered `--gpus` controls fail). The
Low residuals are failed-path report completeness, missing latency/primary in
the scheduler JSON, silent `--single-only` behavior, and stale docs/comments plus
the absence of integration tests. No Critical or High finding.
