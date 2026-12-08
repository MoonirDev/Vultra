# Agent 10 final review - T-016 scheduler cost model and hysteresis

## Scope

Final verification of T-016 at HEAD `cd346e4` (`Regenerate scheduler evidence with
corrected AMD calibration`), following `de09367` (AMD calibration and follow-up
Low fixes) and `cd346e4` (regenerated evidence). Build
`de0936799c10`; 101 tests. The working tree was clean before this review file was
added. The source tree was not modified.

Reviewed the final cost model, CLI, tests, docs and the five archived
`docs/benchmarks/2026-12-08-scheduler-plan-*.json` reports. This is a
deterministic planning model only; it executes no GPU work, calibration is
caller-supplied and it is not wired into the benchmark/runtime (T-016a).

## Evidence checked

### Medium 3 - AMD calibration corrected

`LinkMs` is unchanged for normal workloads and the AMD case now uses 27.4
rows/ms. The inference is mathematically correct: the three-GPU render weights
are `WeightsFromThroughput` outputs with a 5% floor and renormalization
(`partition.cpp:106-129`), so the raw shares are
`[0.698278, 0.283755, 0.017968]`; with the RTX 5060 anchor 1065 the AMD iGPU is
`1065 * 0.017968 / 0.698278 = 27.4 rows/ms` (the 419 anchor gives ~26.5). The
archived AMD report uses `1065,27.4` and produces:

- single 6.361300 ms, distributed 7.669708 ms, improvement -20.6%
- single GPU selected, 0 switches
- assignments: 2067 rows on the RTX 5060 (slot 0), 93 rows on the AMD iGPU
  (slot 1); the AMD tile is the slowest at 7.339708 ms and composition adds
  0.33 ms
- `recommended_strategy=single-gpu`, `adaptive_start_strategy=single-gpu`,
  final single-gpu

`docs/SCHEDULER_COST_MODEL.md:153-161`, `BENCHMARKS.md:2276,2284-2291`,
`TASKS.md:128`, `CHANGELOG.md:831` and `PROJECT_STATE.md:145` now use 27.4 and
-20.6%; the old 76.3/-4.0/6.615 claims are gone. The rationale says the AMD
share is too small "to offset composition"; the numbers show the AMD tile itself
is the bottleneck (see Low 1).

### Explicit primary and reordering

`--scheduler-primary 0` with `--gpus 2,0 --scheduler-throughput 27.4,1065`
resolves the RTX 5060 at slot 1 and reports primary 0/slot 1, single 6.361 ms,
distributed 7.670 ms, -20.6%, single. `--scheduler-primary 2` resolves the AMD
iGPU at slot 0 and reports primary 2/slot 0, single 163.803 ms, distributed
7.670 ms, +95.3%, distributed. Assignments are identical in both controls
(93 rows on label 2/slot 0, 2067 on label 0/slot 1), confirming that the primary
changes only the single-GPU baseline. The prior Medium 1 remains closed.

### Assignments and labels

`ScheduleEvaluation::assignments` carries device label, calibration slot and row
range; `costs[].calibration_slot` is present; `plan.tiles[].gpu_index` is
documented as a slot (`cost_model.hpp:55-82`,
`docs/SCHEDULER_COST_MODEL.md:74-77`). The archived reports include both arrays
and the label-0/2 test covers the non-contiguous mapping
(`tests/vultra_tests.cpp:420-447`). The prior Medium 2 remains closed.

### Follow-up Lows

- **Zero-output latency:** `LinkMs` now returns `link_latency_ms` when the link
  is known but output is zero (`cost_model.cpp:39-44`). CLI check: known link,
  output 0, latency 0.15/0.25 gives single 1.214 ms and per-tile transfer costs
  0.15/0.25; zero link with latency gives single 1.064 ms and no transfer.
  `scheduler_zero_output_charges_latency` asserts the known-link single 100.5 ms
  and transfer 0.5/0.7 (`tests/vultra_tests.cpp:494-516`). Closed.
- **Target scales:** `scheduler_target_scales` now includes max-fps 0.75 as well
  as lowest-latency 2.0/1.5 and max-utilization 0.5/0.5
  (`tests/vultra_tests.cpp:449-492`). A CLI cross-check gives balanced transfer
  5.0/5.0 and max-fps 3.75/3.75. Closed.
- **ADR target gains:** ADR-052 now lists all five gains (3%, 1%, 10%, 25%, 0%)
  (`DECISIONS.md:326-327`). Closed.
- **CLI minimums:** `--scheduler-confirm-frames` requires at least 2 and
  `--scheduler-cooldown` requires at least 1 (`main.cpp:1023-1040`). Reproduced:
  `--scheduler-cooldown 0` and `--scheduler-confirm-frames 1` both exit 2;
  `--scheduler-cooldown 1 --scheduler-confirm-frames 2` exits 0. The library
  remains caller-controlled for tests. Closed.
- **`initial_strategy`:** removed from the report
  (`main.cpp:540-546`); all five archived JSONs have no `initial_strategy`, and
  `recommended_strategy`/`adaptive_start_strategy`/`final_strategy` remain.
  Closed.
- **Determinism and invalid input:** `scheduler_plan_is_deterministic` compares
  assignments (`tests/vultra_tests.cpp:563-598`); the invalid-input test adds
  negative output and negative compose (`:546-558`). Closed.
- **Evidence commands:** `BENCHMARKS.md:2299-2315` contains the five exact
  commands. Reproduced with temporary `--json` paths so the archive was not
  overwritten.

### Hysteresis and evidence

The regenerated hysteresis report is unchanged in behavior: switches at frames
4/37/65/97, each after three confirmations, with 25-evaluation cooldowns and 22
held evaluations after the final switch before frame 119. All five reports carry
build `de0936799c10`; re-running the five documented inputs produced identical
`decisions`, `costs` and `assignments` objects (only `timestamp` differs):

| Case | Single ms | Distributed ms | Improvement | Selected |
|---|---:|---:|---:|---|
| 1080p measured | 1.740339 | 1.773436 | -1.9% | single |
| 4K max-fps | 5.797559 | 4.673697 | +19.4% | distributed |
| 4K low-power | 6.361300 | 5.143911 | +19.1% | single |
| 4K RTX 5060 + AMD | 6.361300 | 7.669708 | -20.6% | single |
| hysteresis | 4.326615 | 4.062995 | +6.1% | four switches |

`vultra_tests.exe` reports **101 tests, 0 failures**.

## Findings

### Critical

None.

### High

None.

### Medium

None. Medium 3 from the follow-up review is **closed**: the floored-weight
inference is corrected, the AMD evidence is 6.361 vs 7.670 ms (-20.6%), and the
docs no longer carry the 76.3/-4.0 numbers.

### Low 1 - the AMD rationale still centres composition, but the AMD tile is the bottleneck

The archived costs show the 93-row AMD tile at 7.339708 ms total versus
6.096022 ms for the 2067-row RTX 5060 tile; distributed time is
`7.339708 + 0.33 = 7.669708` ms. Without composition the distributed estimate is
still 7.339708 ms versus 6.361300 ms single (-15.4%), and the AMD compute alone
is 6.788321 ms, already above the single-GPU estimate. The statement that the
AMD share is too small "to offset composition"
(`docs/SCHEDULER_COST_MODEL.md:160-161`, `BENCHMARKS.md:2286-2288`,
`TASKS.md:128`, `PROJECT_STATE.md:145`) is therefore incomplete: the low AMD
throughput makes even its small tile slower than the single 5060 frame, with
composition adding the remaining 0.33 ms. The decision and numbers are correct;
this is a documentation precision nit. Low.

### Low 2 - reproduction commands overwrite the archived evidence, and the reorder control is not archived

The command block in `BENCHMARKS.md:2299-2315` writes directly to the archived
`docs/benchmarks/2026-12-08-scheduler-plan-*.json` paths. Running it for
verification replaces the archived timestamps/build metadata (and dirties the
working tree); this review used the same inputs with temporary `--json` paths.
The explicit-primary reorder control (6.361 ms / 163.803 ms) is also described
only in the docs and was not archived as a JSON report. Neither affects the
model; both make independent re-verification slightly less convenient. Low.

### Low 3 - CLI-level coverage remains thin

`--scheduler-primary` and the new CLI minimums are covered by library/manual
tests but not by a CLI-invocation unit test; `PROJECT_STATE.md:181` already
acknowledges that CLI/launcher parsing coverage is thin. The manual paths passed
(primary not selected, duplicate `--gpus`, missing/wrong-count throughput,
negative link, NaN throughput/link, infinite latency, cooldown/confirm
minimums). Low test-coverage residual.

### Low 4 - the report keeps schema 1 after removing a field

`initial_strategy` was removed and `recommended_strategy`,
`adaptive_start_strategy`, `primary_slot` and `assignments` were added while the
report still declares `schema: 1`. T-016 is experimental and unreleased, so this
is acceptable, but an external consumer keyed to schema 1 could notice the
removal. A schema bump or a short field-changelog note would be cleaner. Low.

## Verification performed

1. Confirmed `git status` was clean at `cd346e4` and HEAD is
   `cd346e47ef851d48cc468b4ba5a675b9422e50e2`. Inspected `de09367` and
   `cd346e4`; `cd346e4` changes evidence only.
2. Ran `build\bin\vultra_tests.exe`: **101 tests, 0 failures**.
3. Confirmed all five archived reports carry build
   `Vultra 0.1.0 (Release, build 2026-12-08T21:02:48Z de0936799c10)` and none
   contains `initial_strategy`.
4. Re-ran the five commands from `BENCHMARKS.md` with temporary `--json` paths.
   Every `decisions`, `costs` and `assignments` object matched the archive; the
   headline values are the table above.
5. Verified hysteresis switches 4 (distributed), 37 (single), 65 (distributed),
   97 (single), three-confirmation streaks, 25..1 cooldown holds after each of
   the first three switches and 22 held evaluations after frame 97.
6. Re-ran the AMD case: 6.361300 vs 7.669708 ms, -20.6%, single. Confirmed the
   assignments (2067/93 rows), the slowest AMD tile (7.339708 ms) and the 0.33 ms
   composition.
7. Re-ran the explicit-primary reorder with the correct calibration order:
   `--gpus 2,0 --scheduler-throughput 27.4,1065 --scheduler-primary 0` gives
   6.361 ms, primary 0/slot 1, single; `--scheduler-primary 2` gives 163.803 ms,
   primary 2/slot 0, +95.3%, distributed.
8. Spot-checked zero-output latency: known link + output 0 + latency 0.15/0.25
   gives single 1.214 ms and transfer costs 0.15/0.25; zero link gives single
   1.064 ms and no transfer. Target scales: balanced transfer 5.0/5.0 vs max-fps
   3.75/3.75.
9. Exercised CLI minimums: cooldown 0 and confirm 1 exit 2; cooldown 1/confirm 2
   exit 0. Exercised primary not selected, duplicate `--gpus`, missing/wrong-count
   throughput, negative link, NaN throughput/link and infinite latency; all exit
   2 with the expected messages.
10. Checked the updated T-016 text in `BENCHMARKS.md`, `KNOWN_ISSUES.md`,
    `DECISIONS.md`, `TASKS.md`, `CHANGELOG.md`, `PROJECT_STATE.md`,
    `docs/GOAL_STATUS.md`, `ROADMAP.md`, `ARCHITECTURE.md` and `HANDOFF.md`; the
    model-only/not-integrated scope remains explicit. No source code was changed.

## Decision

**Accept as experimental (T-016 model-level). Medium 3 and the addressed
follow-up Lows are closed.** The AMD calibration is now correctly inferred at
27.4 rows/ms and the evidence is 6.361 vs 7.670 ms (-20.6%, single), the
explicit-primary reorder control works with either device as primary, zero-output
latency and max-fps target scaling are covered, the CLI minimums and
`initial_strategy` removal are verified, and the 101-test suite plus all five
archived reports reproduce exactly.

Remaining residuals are Low: the AMD rationale over-emphasizes composition when
the AMD tile is the bottleneck, the reproduction commands overwrite the archive
and the reorder control is not archived, CLI parsing has no dedicated
invocation test, and the report keeps schema 1 after removing a field. The model
is still deterministic, caller-calibrated, not an in-game scheduler and not wired
into the benchmark/runtime (T-016a).
