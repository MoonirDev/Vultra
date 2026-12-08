# Agent 10 final addendum - T-016a residual Lows

## Scope

Closure check for the four Lows in
`docs/reviews/2026-12-08-agent-10-render-scheduler-integration-final.md`, at
HEAD `0627b91` (`e4ea210` source/docs fixes, `0627b91` evidence). Build
`e4ea210b53bb`; 104 tests. The working tree was clean before this addendum was
added. No source code was modified.

## Verification

1. **Scheduler-object description.** `docs/SCHEDULER_COST_MODEL.md:148-151`
   now lists the primary GPU and measured latencies alongside the predicted
   times, reason, GPU indices and link rates. `BENCHMARKS.md` already did.
   Closed.
2. **First-worker guard metadata.** `render_bench.cpp:637-646` sets
   `scheduler_used`, `scheduler_target` and `scheduler_reason` before returning
   on `calibrated.front() != &workers.front()`. The scheduler object is now
   emitted for that failure. Closed (with a Low about the primary value below).
3. **Usable-GPU selection and bounds validation.** The CLI defaults to
   `usable_for_benchmark()` GPUs only, bounds-checks the selected indices and
   rejects a selected but unusable GPU before the PCI sort
   (`main.cpp:2300-2318`). A direct
   `--benchmark render --width 640 --height 360 --gpus 9
   --scheduler-cost-model` run exits **2** with
   `requested GPU index 9 is not usable`. The reordered control
   `--gpus 1,0 --scheduler-primary 0` exits 0 with primary 0, GPU indices
   `0,1`, and populated latency/link arrays. Closed.
4. **CLI regression test.** `cli_rejects_out_of_range_scheduler_gpu`
   (`tests/vultra_tests.cpp:949-962`) launches the built executable through
   `RunProcess`, requires exit 2 and checks the stderr message.
   `vultra_tests.exe`: **104 tests, 0 failures**.
5. **Evidence.** All three reports carry build `e4ea210b53bb`; the docs match
   the archive: 1080p model +19.3% / measured 0.41x (degraded link), 4K +28.0% /
   1.07x, distributed under-predictions 68.5% / 23.7%, forced 50 MiB/s selects
   single and exits 0. K-057 and the T-016a status text reflect the run.

## Residual Lows

1. **Empty usable selection can still reach `front()`.** If `--gpus` is omitted
   and no enumerated GPU is `usable_for_benchmark()`, `selected` is empty after
   the filter at `main.cpp:2302-2306`, and
   `selected_infos.front()` at `:2350` is undefined. The harness would normally
   return "no usable GPU selected", but the scheduler block runs first. Add an
   early `selected.empty()` check with a clean exit 2. Low (requires an
   all-unusable machine).
2. **Guard-failure `primary_gpu` is the default 0.** The guard sets usage,
   target and reason, but not `scheduler_primary_gpu`; the report therefore
   claims GPU 0 even if the first worker was another device. Set the intended
   primary from `workers.front().worker->info().index` before returning. Low.
3. **The new CLI test depends on Vulkan/GPU enumeration.** The out-of-range
   validation happens after Vulkan initialization and enumeration
   (`main.cpp:2141-2171`), so this test would fail on a headless/no-device
   machine with a different error. The helper test
   `benchmark_gpu_index_validation` remains hermetic; consider a CPU-only CLI
   parser test or an environment guard. Low.
4. **The positional `gpu_list[index]` assumption remains.** Bounds validation
   is by position, not `GpuInfo.index` lookup; this is correct on the dense
   enumeration used here but should be documented or replaced with a label
   lookup. Low.

## Decision

**Accept as experimental.** The High out-of-range crash is fixed, and the four
targeted Lows (scheduler-object description, guard metadata, usable/bounds
validation, CLI regression test) are closed. Evidence and docs are consistent
on build `e4ea210b53bb`, 104 tests pass, and the enforce/default/primary paths
behave as documented. The residuals above are Low edge cases, not blockers:
empty usable selection, guard-failure primary reporting, the Vulkan-dependent
CLI test, and the positional index assumption. Compute/runtime integration and
composition calibration remain T-016b.
