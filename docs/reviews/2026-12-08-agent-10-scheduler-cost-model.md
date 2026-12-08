# Agent 10 review - T-016 transfer-aware scheduler cost model and hysteresis

## Scope

Independent review of commits `4662bc7` (cost model, CLI, tests, docs) and
`0b4b135` (archived evidence) on build `4662bc70ad06` (97 tests).

Reviewed:

- `src/include/vultra/scheduler/cost_model.hpp`
- `src/scheduler/cost_model.cpp`
- `src/cli/main.cpp` (`--scheduler-plan` parsing, validation, simulation, JSON)
- the eight `scheduler_*` tests in `tests/vultra_tests.cpp`
- `docs/SCHEDULER_COST_MODEL.md`
- T-016/T-016a rows and status text in `TASKS.md`, `BENCHMARKS.md`,
  `CHANGELOG.md`, `DECISIONS.md` (ADR-052), `PROJECT_STATE.md`,
  `docs/GOAL_STATUS.md`, `ROADMAP.md`, `ARCHITECTURE.md`, `HANDOFF.md`
- the five `docs/benchmarks/2026-12-08-scheduler-plan-*.json` reports

The source tree was not modified. Verification used the existing build and
temporary reports under `%TEMP%\opencode\t016`; the working tree was clean
before this review file was added.

## Evidence checked

### Model and formulas

- `TransferAwareWeights` uses
  `1 / (work_units_per_row / compute_units_per_ms + output_mib_per_row /
  link_mib_per_s * 1000)` and normalizes the finite positive weights to one
  (`cost_model.cpp:98-122`). Zero `link_mib_per_s` and zero output remove the
  bandwidth term (`cost_model.cpp:33-37`). The partitioner receives the
  normalized span and returns tiles whose `gpu_index` is the span slot
  (`partition.cpp:78,105`); `EvaluateSchedule` indexes `gpus[tile.gpu_index]`
  correctly (`cost_model.cpp:189-194`).
- Per-tile cost is compute plus `(transfer + link latency) * transfer_scale`
  plus `sync * sync_scale`; distributed time is the slowest tile plus
  `compose_ms`; single time is all rows on `gpus.front()` plus one sync
  (`cost_model.cpp:173-214`). Units are consistent (units / units-per-ms = ms;
  MiB / MiB-per-s * 1000 = ms).
- `improvement = 1 - distributed / single` (`cost_model.cpp:215-216`), and
  selection is `improvement >= policy.minimum_gain` with at least two tiles
  (`:224-228`). A one-tile plan reports distributed time equal to single time and
  improvement zero (`:217-222`).
- Validation rejects empty calibration, zero rows, non-positive/non-finite work
  per row, non-positive/non-finite compute throughput, and negative/non-finite
  link rate or latency (`cost_model.cpp:131-156`).
- Target policies match the documented table: balanced 1.0/1.0/3%, max-fps
  0.75/1.0/1%, lowest-latency 2.0/1.5/10%, low-power 1.0/1.0/25%,
  max-utilization 0.5/0.5/0% (`cost_model.cpp:17-31`,
  `docs/SCHEDULER_COST_MODEL.md:66-77`). The static 4K low-power case is
  rejected at 19.1% while balanced accepts the same 6.361/5.144 ms estimate and
  max-fps accepts 5.798/4.674 ms (19.4%); all three were reproduced.
- Hysteresis requires the candidate to be different from the active strategy, a
  clear cooldown, and `improvement >= margin` toward distributed or
  `improvement <= -margin` toward single, for `confirm_frames` consecutive
  evaluations (`cost_model.cpp:285-333`). The negative-margin branch is correct.
  The streak is cleared on invalid, hold-current, cooldown and below-margin
  paths (`:278-313`). A held decision reports the active strategy's predicted
  time (`:266-276`).

### CLI

- `--scheduler-plan` is exclusive with the listed modes, scheduler options
  without the mode are rejected, and the scheduler branch runs before normal
  benchmark modes (`main.cpp:2173-2222`).
- Calibration is positional against `--gpus` order; default is all enumerated
  GPUs (`main.cpp:379-401`). Throughput/link/latency counts must match the
  selection; throughput must be positive; link/latency must be nonnegative
  (`main.cpp:389-420`).
- `--gpus` rejects duplicate indices in `ParseGpuList` (`main.cpp:268-297`);
  out-of-range indices are rejected in `RunSchedulerPlan` (`main.cpp:383-388`).
- `ParseDouble` rejects non-finite values; `ParseDoubleList` rejects empty
  entries and clears/replaces on repeated use (`main.cpp:228-256`). Total rows
  and frames require nonzero values; variation is limited to 0..5 and the switch
  margin to 0..1.
- The report contains schema/tool/build/timestamp, target, GPU indices/names,
  calibration arrays, base single/distributed/selected/improvement values,
  initial/final strategy, switch count, min/max predicted ms, plan validity,
  reason/error, per-tile costs and every decision (`main.cpp:498-568`). The
  requested `--json` path is honored and a default unique path is used
  otherwise (`:571-579`). Exit codes are 0 for a valid plan, 2 for setup/input
  errors and 3 for an invalid evaluation (`:597`).

### Evidence and docs

Archived reports all carry build
`Vultra 0.1.0 (Release, build 2026-12-08T20:31:08Z 4662bc70ad06)`. Re-running
each documented input produced byte-identical decisions/costs and the same
headline values:

| Case | Single ms | Distributed ms | Improvement | Selected | Switches |
|---|---:|---:|---:|---|---|
| 1080p measured | 1.740 | 1.773 | -1.9% | single | 0 |
| 4K max-fps | 5.798 | 4.674 | +19.4% | distributed | 1 (frame 2) |
| 4K low-power | 6.361 | 5.144 | +19.1% | single | 0 |
| 4K RTX 5060 + AMD | 6.382 | 5.446 | +14.7% | distributed | 1 (frame 2) |
| hysteresis | 4.327 | 4.063 | +6.1% | four switches | 4 (frames 4/37/64/97) |

The hysteresis trace switches to distributed at frame 4 (streak 2/3/4),
to single at 37 (streak 35/36/37), to distributed at 64 (after cooldown and
streak 62/63/64) and to single at 97. The 25-frame cooldown is reported as
`cooldown 4..1` at frames 58-61 before the frame-64 candidate.

Documentation is broadly honest about scope: `docs/SCHEDULER_COST_MODEL.md:3-5`
and `:141-152` state that this is deterministic planning, not an in-game
scheduler; `:25-26` says the caller supplies calibration; `:119-120` says the
sine variation is not a game trace; and TASKS/BENCHMARKS/PROJECT_STATE/
GOAL_STATUS all state that benchmark/runtime wiring is T-016a. No document
claims live adaptive in-game scheduling.

## Findings by severity

### Critical

None.

### High

None.

### Medium 1 - the single-GPU baseline is implicitly the first calibration entry, so decisions depend on GPU order

`EvaluateSchedule` sets `primary_gpu = gpus.front().gpu_index` and computes the
single-GPU time from `gpus.front()` (`cost_model.cpp:158,173-181`). There is no
primary field in `GpuCalibration` (`cost_model.hpp:30-35`), no `--scheduler-primary`
option, and `docs/SCHEDULER_COST_MODEL.md:61-62` says only "the primary GPU".
The CLI derives the order directly from `--gpus` (`main.cpp:379-401`), but the
scheduler help text does not say order selects the baseline (`main.cpp:198-201`).

This is not a cosmetic ambiguity. With the measured 4K inputs and `low-power`,
listing the RTX 5060 first gives 19.1% and selects single, while listing the AMD
iGPU first (`--gpus 2,0`, throughput 300,1065, link 5419,15031, latency
0.25,0.15) gives a 20.539 ms "single" baseline, 73.5% improvement and selects
distributed. Both runs are internally consistent, but the second compares
distribution against a deliberately slow primary rather than the fastest
available single GPU. A caller that enumerates devices in driver order can
therefore invert the low-power decision with no input mistake.

Recommendation before T-016a: make the primary explicit (a field or CLI option)
or document and enforce that the first selected GPU is the primary; preferably
also consider the best single-GPU candidate as the baseline, since the
single-GPU strategy is not tied to one device. Medium because the model is not
wired into the runtime yet, but it is a scheduler-semantics trap.

### Medium 2 - `plan.tiles[].gpu_index` is a calibration-span slot, not the calibration's GPU label

`result.plan` is the raw `PlanWeightedRows` output (`cost_model.cpp:166-171`).
That partitioner writes `Tile{i, ...}` where `i` is the position in the weights
span (`partition.cpp:78,105`). `EvaluateSchedule` then correctly uses
`gpus[tile.gpu_index]` for costs, but copies the calibration label only into
`GpuCost.gpu_index` (`cost_model.cpp:194-196`). For a non-contiguous selection
such as the archived `--gpus 0,2` AMD run, `costs` contains GPU labels 0 and 2
while `plan.tiles` contains slots 0 and 1.

The header documents neither meaning (`cost_model.hpp:59-73`), and the JSON
report serializes `costs` but not `plan.tiles` (`main.cpp:551-563`), so a report
consumer cannot see the discrepancy. This is harmless while the only consumer is
the CLI, but T-016a will consume `evaluation.plan` and can bind tile 1 to GPU 1
instead of GPU 2. Recommendation: remap `plan.tiles[].gpu_index` to
`gpus[slot].gpu_index` before returning, or add a `gpu_slot` field and document
that `plan` is slot-indexed. Medium integration risk.

### Low 1 - cooldown counts the switch evaluation, so `cooldown_frames` holds only N-1 further evaluations

`UpdateAdaptiveSchedule` decrements `cooldown_remaining` at the start of the next
call and holds while it remains positive (`cost_model.cpp:262-264,294-301`).
The switch sets the counter after the decision (`:325-327`), so a value of 25
blocks frames 38-61 and allows confirmation to start at 62; the observed
37 -> 64 gap is `25 + 3 - 1`. With `cooldown_frames = 1`, the next evaluation can
immediately begin confirming, i.e. zero full held evaluations. The evidence's
`cooldown 4..1` holds are real (`docs/benchmarks/2026-12-08-scheduler-plan-hysteresis.json`,
frames 58-61), but the help text "Frames to hold after a switch"
(`main.cpp:190`) and the "25-frame cooldown" wording
(`BENCHMARKS.md:2283-2286`) do not say whether the switch frame counts. Define
the boundary explicitly, or decrement after the hold check / store N+1 if N full
held evaluations are intended. Low.

### Low 2 - BENCHMARKS still says transfer-aware scheduling is not measured and weights are compute-only

`BENCHMARKS.md:2347` in the "Not measured yet" section says:
"Transfer-aware scheduling (T-016); weights currently model compute throughput
only." That contradicts `cost_model.cpp:98-122`, the T-016 section in the same
file (`BENCHMARKS.md:2263-2299`) and `PROJECT_STATE.md:391-392`, which correctly
say the model exists and only the benchmark/runtime wiring is pending. Reword to
"benchmark/runtime transfer-aware scheduling (T-016a); benchmark weights still
model compute throughput only." `KNOWN_ISSUES.md:35-36` has the same stale
phrasing ("transfer-aware scheduling is T-016"). Low documentation defect.

### Low 3 - evidence provenance is imprecise for 1080p, 4K and AMD

- The "matches 0.88x" claim (`docs/SCHEDULER_COST_MODEL.md:128-130`,
  `BENCHMARKS.md:2278-2281`, `CHANGELOG.md:823-826`) is directional only. The
  0.88x result is the 1080p quick-preset launcher run (`BENCHMARKS.md:178-183`);
  the full-default 1080p render run was 0.36x (`BENCHMARKS.md:104-112`). The
  model predicts -1.9%, not -13.6% or -64%. Say "both predict/measure distributed
  being slower" and identify the quick-preset run instead of "matches".
- The 4K cases are synthetic scaling: 1080p throughput with `work_per_row = 2`
  and `rows = 2160`, not a measured 4K workload. The text says "4K-scale"
  (`docs/SCHEDULER_COST_MODEL.md:131-132`), which is fair, but the limitation
  section should state explicitly that the measured 4K benchmark remains slower
  end-to-end (0.52x) and that this case is a policy demonstration.
- The AMD report uses compute throughput 300 units/ms
  (`docs/benchmarks/2026-12-08-scheduler-plan-4k-rtx5060-amd.json`), but no
  archived compute calibration supports that number. The only AMD render sample
  in `docs/benchmarks/2026-12-06-three-gpu-quick.json` is a 66-row tile at
  3.39 ms (fixed-overhead dominated), and the 14886/5419 MiB/s values are
  host-bridge readback rates. If 300 is an estimate, label it as such; if it was
  measured, cite the run. Low evidence-quality issue; the model itself correctly
  treats all values as caller inputs.

### Low 4 - non-finite/negative validation is incomplete at the API boundary

`EvaluateSchedule` validates compute, link rate/latency and work units, but not
`output_mib_per_row`, `sync_ms` or `compose_ms` (`cost_model.cpp:139-156`).
Negative output is silently treated as no transfer (`:35`), `SyncMs` maps NaN to
zero via `std::max` (`:39-41`), and `compose_ms` NaN is likewise zero (`:214`).
An infinite `compose_ms` can produce a valid evaluation with an infinite
distributed time and `improvement = -inf`. The CLI's `ParseDouble` rejects these
values (`main.cpp:228-237`), so this is an API-caller risk, not a CLI defect.
Add finite/nonnegative checks for output, sync and compose, and extend
`scheduler_cost_model_rejects_invalid` (`tests/vultra_tests.cpp:370-393`) to
cover NaN/Inf. Low.

### Low 5 - target transfer/sync scales are documented but not unit-tested, and are not applied to partition weights

The policy table is explicit (`cost_model.cpp:17-31`;
`docs/SCHEDULER_COST_MODEL.md:66-77`), but
`scheduler_targets_change_threshold` sets `output_mib_per_row` to zero and only
tests minimum-gain thresholds (`tests/vultra_tests.cpp:278-306`). No test asserts
the 0.75/2.0/1.5/0.5 transfer/sync scales; the 4K max-fps vs low-power evidence
exercises the 0.75 transfer scale indirectly.

Also, `TransferAwareWeights` has no target parameter (`cost_model.cpp:98-122`),
so target-specific transfer/sync penalties affect the time estimate and
selection but not the row partition. That is consistent with the formulas in
`docs/SCHEDULER_COST_MODEL.md:39-59`, but the header's "target changes how
strongly transfer and synchronization costs are penalized"
(`cost_model.hpp:12-14`) can be read as applying to weights. ADR-052 also lists
only "3% balanced, 10% lowest-latency, 25% low-power" (`DECISIONS.md:325-326`),
omitting max-fps (1%) and max-utilization (0%). Low documentation/test gap.

### Low 6 - zero link leaves the fixed latency in the cost

`TransferMs` returns zero when `link_mib_per_s <= 0` (`cost_model.cpp:33-37`),
but the caller still adds `link_latency_ms` before applying the scale
(`:177-181,201-205`). A reproduced `--scheduler-link 0,0
--scheduler-latency 0.15,0.25` run gives single 1.214 ms versus 1.064 ms with no
latency. The docs say a zero link "removes the transfer term"
(`docs/SCHEDULER_COST_MODEL.md:47-48`); this is accurate only for the bandwidth
term. Clarify that a separately supplied latency is still charged, or disable it
when the link is unknown. Low.

### Low 7 - a pure planning command still requires Vulkan initialization, and hysteresis can be disabled by flags

`--scheduler-plan` is handled only after `loader.Initialize`, instance creation
and GPU enumeration (`main.cpp:2141-2171,2200-2222`), so it cannot run on a
headless machine or a CI image without Vulkan, even though it executes no GPU
work. Errors such as a missing throughput are also reported only after Vulkan
setup. Separately, `--scheduler-cooldown 0` is accepted (`main.cpp:986-993`) and
`--scheduler-confirm-frames 1` is accepted (`:977-985`), which effectively
disables the anti-flap protection; the defaults (3/30) are safe and the 120-frame
trace does not flap, but the help text does not warn that 0/1 removes hysteresis.
Low.

### Low 8 - report strategy fields and documented commands are ambiguous

`initial_strategy` is the static `EvaluateSchedule` recommendation, while the
adaptive state always starts at single GPU (`main.cpp:441,522-525`;
`cost_model.hpp:98-102`). The 4K max-fps report therefore says
`initial_strategy=distributed`, `switch_count=1`, even though the first simulated
decision is single-GPU and the switch occurs at frame 2. Rename/document it as
"static recommendation" and record the adaptive starting strategy separately.
Also, `BENCHMARKS.md:2263-2299` has no exact scheduler commands; only the 4K
max-fps command is in `docs/SCHEDULER_COST_MODEL.md:101-114`. The 1080p,
low-power, AMD and hysteresis inputs are recoverable from the JSON and all
reproduced exactly, but a command block (or script) would make the evidence
independently reproducible. Low.

## Verification performed

1. Inspected commits `4662bc7` and `0b4b135`, the full source/test/docs diff and
   all five archived reports; confirmed the working tree was clean.
2. Ran `build\bin\vultra_tests.exe`: **97 tests, 0 failures**.
3. Confirmed the build string is
   `Vultra 0.1.0 (Release, build 2026-12-08T20:31:08Z 4662bc70ad06)`.
4. Re-ran the 1080p, 4K max-fps, 4K low-power, RTX 5060+AMD and hysteresis
   inputs reconstructed from the archived JSON. Every decision object and cost
   object matched the archive; the headline values matched the docs
   (1.740/1.773, 5.798/4.674, 6.361/5.144, 6.382/5.446 and 4.327/4.063 ms).
5. Verified the hysteresis switch frames 4/37/64/97, the three-confirmation
   streaks, the four switch decisions and the `cooldown 4..1` holds at frames
   58-61 in `2026-12-08-scheduler-plan-hysteresis.json`.
6. Verified low-power rejects the 19.1% gain while balanced accepts the same
   workload and max-fps accepts the 19.4% variant.
7. Ran the error paths: missing throughput, wrong throughput count, orphan
   scheduler options, out-of-range GPU index, duplicate GPU index, negative
   link, zero throughput, invalid target and `--scheduler-plan --benchmark all`
   all exit 2 with the expected message. A single-GPU plan exits 0 with
   "the partition produced fewer than two tiles" and zero improvement. A
   zero-link run disables the bandwidth term and selects single.
8. Reproduced the order-dependence case (`--gpus 2,0`, low-power): 20.539 ms
   single vs 5.437 ms distributed (73.5%), selecting distributed, versus the
   5060-first 19.1% rejection (Medium 1).
9. Checked `plan.tiles[].gpu_index` against `PlanWeightedRows` and
   `GpuCost.gpu_index` for the `--gpus 0,2` AMD case (Medium 2).
10. Checked all cited docs rows: TASKS T-016/T-016a, BENCHMARKS T-016 section and
    the stale line 2347, CHANGELOG, ADR-052, PROJECT_STATE, GOAL_STATUS,
    ROADMAP, ARCHITECTURE and HANDOFF. Confirmed the model-only/not-integrated
    scope is stated consistently except for the stale BENCHMARKS/KNOWN_ISSUES
    lines.

## Decision

**Accept as experimental (T-016 model-level), with Medium 1 and Medium 2 to be
resolved before T-016a integration and the Low documentation/coverage items
cleaned up.** The formulas, units, zero-link bandwidth semantics, weight
normalization, target thresholds, hysteresis state machine and CLI validation
are correct for the documented deterministic planning model. The evidence is
reproducible from the archived inputs, all five reports carry the expected build,
and 97/97 tests pass. This is not an in-game scheduler: no GPU work is executed,
calibration is caller-supplied, the sine variation is not a game trace, and the
benchmark/runtime wiring remains T-016a. No source code was changed by this
review.
