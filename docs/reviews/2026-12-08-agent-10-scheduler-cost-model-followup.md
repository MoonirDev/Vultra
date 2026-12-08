# Agent 10 follow-up review - T-016 scheduler fixes

## Scope

Follow-up to `docs/reviews/2026-12-08-agent-10-scheduler-cost-model.md`, reviewing:

- `40fdb57` - primary/assignment fixes, latency/weight separation, validation,
  cooldown semantics, AMD calibration and docs updates
- `c57ac00` - the previous review record
- `c595744` - regenerated scheduler evidence

HEAD is `c59574494eb6d38169fe7d0f9600599b29b034b0`; the working tree was clean
before this review file was added. The source tree was not modified. The build
is `Vultra 0.1.0 (Release, build 2026-12-08T20:50:50Z c57ac00f29b6)`.

## Evidence checked

### Medium 1 (prior) - explicit primary

`CostModelConfig::primary_gpu` is a device label with
`kAutoPrimaryGpu = 0xFFFFFFFFu` falling back to the first calibration entry
(`cost_model.hpp:46-53`). `EvaluateSchedule` resolves the label to
`primary_slot`, rejects a missing primary, and uses `gpus[primary_slot]` for the
single-GPU plan (`cost_model.cpp:183-215`). The CLI adds
`--scheduler-primary`, validates that the label is in the selected `--gpus`
list, and passes it into the model (`main.cpp:181,375,394-403,450`).

Reordering control with `--gpus 2,0 --scheduler-throughput 76.3,1065
--scheduler-link 5419,15031 --scheduler-latency 0.25,0.15 --scheduler-primary 0`
keeps the RTX 5060 primary at calibration slot 1: single 6.361 ms, distributed
6.615 ms, -4.0%, single selected. `--scheduler-primary 2` makes the AMD iGPU
primary at slot 0: single 62.757 ms, distributed 6.615 ms, +89.5%, distributed.
The reports carry `primary_gpu=0/2`, `primary_slot=1/0`, and assignments
`slot0/gpu2=207 rows, slot1/gpu0=1953 rows` in both cases. This closes the
implicit-primary ambiguity.

### Medium 2 (prior) - device labels versus calibration slots

`ScheduledTile` carries the device label, calibration slot and row range
(`cost_model.hpp:65-72`); `GpuFrameCost` carries both
`gpu_index` (label) and `calibration_slot` (`cost_model.hpp:55-63`).
`EvaluateSchedule` fills both from the partition (`cost_model.cpp:225-254`).
The header and `docs/SCHEDULER_COST_MODEL.md:74-77` now state that
`PartitionPlan::Tile::gpu_index` is a calibration slot while
`assignments[].gpu_index` and `costs[].gpu_index` are device labels.

`scheduler_assignments_use_device_labels` uses calibration labels 0 and 2 and
checks assignments `0/2`, slots `0/1`, contiguous row ranges and matching cost
slots (`tests/vultra_tests.cpp:420-447`). The report serializes
`assignments` and `costs[].calibration_slot` (`main.cpp:576-599`). The archived
AMD report shows `costs` labels 0/2 with slots 0/1 and assignments
1953/207 rows. This closes Medium 2.

### Latency and weight separation

- Per-row weights use `PerRowLinkMs`, which excludes `link_latency_ms`
  (`cost_model.cpp:33-37,118-122`). A reproduced latency 0 vs 0.15/0.25 run with
  known links keeps the same 774/306-row assignments while the single estimate
  moves by exactly 0.15 ms (1.590339 -> 1.740339) and each tile's transfer
  estimate moves by its own latency (0.15/0.25). Latency is therefore charged
  once per tile per frame, not per row.
- Zero link returns no transfer and no latency: `--scheduler-link 0,0` with
  latency 0.15/0.25 and with latency 0 both produce single 1.064084 ms and
  distributed 1.124630 ms. The prior "zero link still charges latency" finding
  is closed.
- Output is validated finite/non-negative; sync and compose finite/non-negative
  (`cost_model.cpp:149-165`). The invalid-input test now covers NaN latency,
  NaN output, negative sync and NaN compose (`tests/vultra_tests.cpp:502-526`).
- Edge case: `LinkMs` also returns zero when `output_mib_per_row <= 0`
  (`cost_model.cpp:39-43`). With a known link, latency 0.15/0.25 and output 0,
  the estimate is 1.064084/1.124630 ms, i.e. no latency, while the documented
  formula charges `link_latency_ms` regardless
  (`docs/SCHEDULER_COST_MODEL.md:55-58`). This is a new Low (see below).

### Cooldown semantics

The state machine now captures `cooldown_before`, decrements it, and checks the
cooldown before the candidate-equality branch (`cost_model.cpp:307-341`). A
switch stores exactly `cooldown_frames`; the next N evaluations report
`cooldown N..1` and hold, and the following evaluation can start confirming.
`ADAPTIVE` docs match (`docs/SCHEDULER_COST_MODEL.md:94-106`).

The regenerated 25-frame trace switches at frames **4, 37, 65, 97** (the prior
trace was 4/37/64/97). The 37 -> 65 gap is exactly 25 held evaluations plus the
3-frame confirmation. The report contains cooldown reasons 25 down to 1 after
each of the first three switches and 25 down to 4 after the final switch
(22 held evaluations before the 120-frame trace ends). The unit test asserts
two holds for a 2-frame cooldown and `cooldown_remaining == 0` after the second
(`tests/vultra_tests.cpp:344-357`). The prior off-by-one is closed.

### Evidence reproduction

All five archived reports carry build `c57ac00f29b6`. Re-running the documented
inputs produced byte-identical `decisions`, `costs` and `assignments` (only
`timestamp` differs):

| Case | Single ms | Distributed ms | Improvement | Selected | Switches |
|---|---:|---:|---:|---|---|
| 1080p measured | 1.740339 | 1.773436 | -1.9% | single | 0 |
| 4K max-fps | 5.797559 | 4.673697 | +19.4% | distributed | 1 (frame 2) |
| 4K low-power | 6.361300 | 5.143911 | +19.1% | single | 0 |
| 4K RTX 5060 + AMD (76.3) | 6.361300 | 6.615488 | -4.0% | single | 0 |
| hysteresis | 4.326615 | 4.062995 | +6.1% | four switches | 4/37/65/97 |

The 4K max-fps report now has `recommended_strategy=distributed`,
`adaptive_start_strategy=single-gpu`, final distributed, switch frame 2. The
hysteresis report has recommended distributed, adaptive start single, final
single, and switches `4:distributed, 37:single-gpu, 65:distributed,
97:single-gpu`. The 1080p and low-power reports are unchanged from the prior
evidence (1.740/1.773 and 6.361/5.144), so the latency/weight refactor did not
regress the main cases.

### AMD calibration

The new AMD evidence uses `throughput 1065,76.3`, links `15031,5419`, latency
`0.15,0.25`, primary 0. It produces single 6.361300, distributed 6.615488,
-4.0%, single, assignments 1953 rows on the 5060 and 207 on the AMD iGPU.

The claimed 76.3 rows/ms is documented as "inferred from the three-GPU quick-run
weight ratio (0.048448 / 0.676604 of the RTX 5060)"
(`docs/SCHEDULER_COST_MODEL.md:153-157`, `BENCHMARKS.md:2284-2290`). That
inference is mathematically invalid: the archived three-GPU weights are the
output of `WeightsFromThroughput`, which floors each raw share at 5% and then
renormalizes (`partition.cpp:106-129`). The AMD final weight 0.048448 is below
0.05, so it was floored. Solving for the raw shares with the 5060 anchor 1065:

```
S = 0.05 / 0.048448 = 1.032032
r0 = 0.676604 * S = 0.698278
r1 = 0.274947 * S = 0.283755
r2 = 1 + 0.05 - S = 0.017968
AMD = 1065 * 0.017968 / 0.698278 = 27.4 rows/ms
```

The 3050 anchor from the same weights is about 432.8 rows/ms, close to the 419
value used elsewhere; anchoring on 419 instead gives a 5060 value of about 1031
and AMD about 26.5 rows/ms. The correct inference is therefore about 27, not
76.3. Re-running the AMD case with 27.4 gives single 6.361 ms, distributed
7.670 ms, -20.6%, still selecting single, with 2067/93 rows. The qualitative
decision is unchanged, but the -4.0% number, the table row and the "composition
outweighs the small gain" explanation are not supported. This is a new Medium.

## Prior findings status

| Prior finding | Status |
|---|---|
| Medium 1 - implicit first-entry primary | **Closed.** Explicit config and CLI flag; reorder control verified. |
| Medium 2 - plan slots versus device labels | **Closed.** Assignments, cost slots, docs and label-0/2 test. |
| Low 1 - cooldown off-by-one | **Closed.** Exactly N held evaluations; trace 4/37/65/97; test. |
| Low 2 - stale compute-only BENCHMARKS/KNOWN_ISSUES lines | **Closed.** Both updated. |
| Low 3 - evidence provenance (1080p/4K/AMD) | **Partially closed.** 1080p wording is directional and 4K is labelled synthetic; the AMD inference is wrong (new Medium 3). |
| Low 4 - non-finite/negative API validation | **Closed for inputs.** Output/sync/compose validated and tested; derived non-finite costs remain a theoretical Low. |
| Low 5 - target scales untested / ADR omission | **Partially closed.** `scheduler_target_scales` covers 2.0/1.5 and 0.5; max-fps 0.75 is untested and ADR-052 still omits max-fps 1%/max-utilization 0%. |
| Low 6 - zero link still charges latency | **Closed.** Zero link now drops both bandwidth and latency. New output=0 edge (Low 1 below). |
| Low 7 - Vulkan coupling / disable-able hysteresis | **Vulkan coupling is documented** (`docs/SCHEDULER_COST_MODEL.md:172-173`); `--scheduler-cooldown 0` remains accepted without a warning. |
| Low 8 - report strategy fields / commands | **Partially closed.** `recommended_strategy` and `adaptive_start_strategy` added; `initial_strategy` remains redundant and exact evidence commands are still not in BENCHMARKS. |

## Findings by severity

### Critical

None.

### High

None.

### Medium 3 (new) - the AMD 76.3 rows/ms inference is wrong; correct is about 27 rows/ms

The inference uses the final, floored weight ratio as if it were the raw
throughput ratio. `WeightsFromThroughput` applies
`max(throughput/sum, 0.05)` and renormalizes (`partition.cpp:106-129`). The
three-GPU render weights `[0.676604, 0.274947, 0.048448]`
(`docs/benchmarks/2026-12-06-three-gpu-quick.json`) therefore imply raw shares
`[0.698278, 0.283755, 0.017968]`, and AMD is about 27.4 rows/ms with the 5060
anchor (about 26.5 with the 419 anchor), not 76.3. The 0.676604 -> 0.048448
ratio is 0.0716 because the AMD value was floored, not because the devices
differ by 7.16%.

The archived AMD report and docs therefore overstate the distributed estimate:
with 76.3 the model reports 6.615 ms and -4.0%; with the correct ~27.4 it
reports 7.670 ms and -20.6%. Both select single, so the strategy conclusion is
robust, but the table, the -4.0% claim, and the "composition outweighs the gain"
explanation in `docs/SCHEDULER_COST_MODEL.md:153-157`,
`BENCHMARKS.md:2276,2284-2286`, `TASKS.md:128`, `CHANGELOG.md:831` and
`PROJECT_STATE.md:145` need correction. Either use the corrected ~27.4 value and
-20.6%, or label 76.3 explicitly as an assumed scenario rather than an
inference.

### Low 1 (new) - zero-output workloads silently drop the fixed link latency

`LinkMs` returns zero when `output_mib_per_row <= 0` as well as when the link is
unknown (`cost_model.cpp:39-43`). With a known link, latency 0.15/0.25 and
output 0, the reproduced estimates are single 1.064084 ms and distributed
1.124630 ms, identical to the zero-link case, while the documented formula
charges `link_latency_ms` regardless
(`docs/SCHEDULER_COST_MODEL.md:55-58`). The normal cases (output > 0) charge
latency exactly once per tile; only the zero-output edge differs. Restrict the
early return to the bandwidth term, or document that zero output also means no
link latency. Low.

### Low 2 - target-scale coverage and ADR text are still incomplete

`scheduler_target_scales` verifies lowest-latency 2.0/1.5 and max-utilization
0.5/0.5 (`tests/vultra_tests.cpp:449-477`) but not max-fps 0.75. ADR-052 still
lists only "3% balanced, 10% lowest-latency, 25% low-power"
(`DECISIONS.md:326`), omitting max-fps 1% and max-utilization 0%. The target
scales also remain absent from the partition weights by design
(`cost_model.cpp:118-122`); the docs formulas show this, but the header comment
that targets change "how strongly transfer and synchronization costs are
penalized" (`cost_model.hpp:12-14`) can still be read as weight-level. Low.

### Low 3 - hysteresis can still be disabled, and command/report clean-up is incomplete

`--scheduler-cooldown 0` is still accepted (`main.cpp:1032-1040`) and
`--scheduler-confirm-frames 1` is allowed, so the anti-flap guarantee can be
removed by flags without a warning; the defaults are safe. `initial_strategy`
now duplicates `recommended_strategy` (`main.cpp:540-546`) and is not mentioned
in the updated report description
(`docs/SCHEDULER_COST_MODEL.md:131-134`). The 1080p, low-power, AMD and
hysteresis commands are still not in `BENCHMARKS.md`; only the 4K max-fps
command is in the design doc, and the T-016 text says composition is 0.33 ms
although the hysteresis case uses 0.8 ms. The archived JSONs are sufficient to
reconstruct the commands (this review did so), but a command block or script
would make the evidence independently reproducible. Low.

### Low 4 - minor test and derived-cost gaps

`scheduler_plan_is_deterministic` compares plan tiles and costs but not
`assignments` (`tests/vultra_tests.cpp:528-553`); there is no CLI-level unit
test for `--scheduler-primary` (the error and success paths were verified
manually). The invalid-input test covers NaN output/latency/compose and negative
sync but not negative output/compose or derived non-finite costs. These are
coverage nits; the input validation itself is closed. Low.

## Verification performed

1. Inspected `git show 40fdb57` in full (source, CLI, tests, docs), `c57ac00`
   and `c595744`; confirmed `git status` was clean at `c595744`.
2. Ran `build\bin\vultra_tests.exe`: **100 tests, 0 failures**.
3. Confirmed the build string
   `Vultra 0.1.0 (Release, build 2026-12-08T20:50:50Z c57ac00f29b6)` and all
   five archived scheduler reports carrying it.
4. Re-ran the 1080p, 4K max-fps, 4K low-power, AMD and hysteresis inputs. Every
   `decisions`, `costs` and `assignments` object matched the archive; the
   headline values matched the docs (1.740/1.773, 5.798/4.674, 6.361/5.144,
   6.361/6.615 and 4.327/4.063 ms).
5. Verified hysteresis switch frames 4/37/65/97, the three-confirmation streaks,
   the 25..1 cooldown messages after each of the first three switches, and the
   22 held evaluations after frame 97.
6. Exercised `--scheduler-primary`: `--gpus 2,0 --scheduler-primary 0` reports
   primary 0/slot 1, single 6.361 ms; `--scheduler-primary 2` reports primary
   2/slot 0, single 62.757 ms and distributes. Assignments show labels 2/0 with
   slots 0/1. A primary not in `--gpus`, a malformed primary, duplicate `--gpus`,
   missing/wrong-count throughput, negative link, NaN throughput/link, infinite
   latency and `--scheduler-primary` without `--scheduler-plan` all exit 2.
7. Verified zero link with and without latency gives identical estimates
   (single 1.064084, distributed 1.124630), so no transfer or latency is
   charged. Verified latency 0 vs 0.15/0.25 keeps the same 774/306-row
   assignments and charges 0.15 ms once in the single estimate and 0.15/0.25 ms
   once per tile in the distributed estimate.
8. Verified the zero-output edge: known link + latency + output 0 gives the same
   estimates as zero link, with no latency (Low 1).
9. Recomputed the three-GPU weight-floor inference and ran the AMD case with
   27.4 rows/ms: single 6.361 ms, distributed 7.670 ms, -20.6%, still single
   (Medium 3).
10. Checked the updated T-016 text in `BENCHMARKS.md`, `KNOWN_ISSUES.md`,
    `DECISIONS.md`, `TASKS.md`, `CHANGELOG.md`, `PROJECT_STATE.md`,
    `docs/GOAL_STATUS.md`, `ROADMAP.md`, `ARCHITECTURE.md` and `HANDOFF.md`;
    the model-only/not-integrated scope remains explicit. No source code was
    changed by this review.

## Decision

**Accept as experimental (T-016 model-level). Prior Medium 1 and Medium 2 are
closed, as are prior Lows 1, 2, 4 (input validation) and 6 (zero-link latency).**
The explicit primary, labelled assignments, input validation, cooldown semantics
and zero-link behavior are correct and covered by tests; the 100-test suite and
all five archived reports reproduce exactly, and the hysteresis trace now shows
the intended 4/37/65/97 switches with exact 25-evaluation cooldowns.

Two things remain open: **Medium 3 (new)** - the AMD 76.3 rows/ms inference is
incorrect (the floored weight ratio implies about 27.4 rows/ms; the decision
stays single but the -4.0% estimate becomes about -20.6%) - and the Low residuals
above (zero-output latency, max-fps/ADR target-scale coverage, disable-able
cooldown, redundant `initial_strategy`, missing command block and minor test
coverage). The model is still deterministic, caller-calibrated, not an in-game
scheduler and not wired into the benchmark/runtime (T-016a).
