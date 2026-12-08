# Agent 10 final addendum - T-016 residual Lows

## Scope

Closure check for the four Low items left by
`docs/reviews/2026-12-08-agent-10-scheduler-cost-model-final.md`, at HEAD
`6c57df7` (`cdc4898` source/docs fixes, `6c57df7` schema-2 evidence and primary
controls). Build `cdc489883b64`; 101 tests. The working tree was clean before
this addendum was added. No source code was modified.

## Verification

1. **AMD rationale.** `docs/SCHEDULER_COST_MODEL.md:157-163`,
   `BENCHMARKS.md:2284-2291`, `TASKS.md:128`, `CHANGELOG.md:831` and
   `PROJECT_STATE.md:145` now identify the 93-row AMD tile as the critical path.
   The archived AMD report matches: compute 6.788321 ms, transfer 0.501387 ms,
   sync 0.05 ms, tile total 7.339708 ms; single 6.361300 ms; distributed
   7.669708 ms (-20.6%). Without composition the estimate is 7.339708 ms, i.e.
   15.4% slower than single. The old "share too small to offset composition"
   wording is gone.

2. **Report schema 2.** `main.cpp:517` writes `schema: 2`; all seven archived
   scheduler reports are schema 2 on build `cdc489883b64`, contain
   `recommended_strategy`, `adaptive_start_strategy`, `primary_slot`,
   `costs[].calibration_slot` and `assignments`, and contain no
   `initial_strategy`.

3. **Reproduction paths.** The five command lines in `BENCHMARKS.md:2306-2314`
   write to `"$env:TEMP\scheduler-plan-*.json"` and the text at `:2300-2301`
   states that the archived files are references, not overwrite targets.
   Re-running the five commands with those inputs reproduced identical
   `decisions`, `costs` and `assignments` for 1080p, 4K max-fps, 4K low-power,
   AMD and hysteresis.

4. **Primary reorder evidence.** The new
   `2026-12-08-scheduler-plan-primary-reorder-5060.json` and
   `...-primary-reorder-amd.json` are schema-2 reports on the same build.
   Reproduced exactly with `--gpus 2,0 --scheduler-throughput 27.4,1065
   --scheduler-link 5419,15031 --scheduler-latency 0.25,0.15
   --scheduler-work-variation 0.2`:
   - `--scheduler-primary 0`: primary 0/slot 1, single 6.361300 ms,
     distributed 7.669708 ms, single, assignments 93 rows on label 2/slot 0 and
     2067 on label 0/slot 1.
   - `--scheduler-primary 2`: primary 2/slot 0, single 163.802890 ms,
     distributed 7.669708 ms (+95.3%), distributed after confirmation at
     frame 2, same assignments.

5. **Tests.** `build\bin\vultra_tests.exe`: **101 tests, 0 failures**.

The only remaining accepted residual is the already-acknowledged absence of a
dedicated CLI-invocation unit test for `--scheduler-primary`; library coverage
exists (`scheduler_explicit_primary`) and both manual reorder controls pass. The
CLI min/validation paths remain manually verified.

## Decision

**Accept as experimental (T-016 model-level); all four targeted Lows are
closed.** The AMD evidence and rationale are now consistent, the scheduler
report is schema 2 across all seven archived reports, the reproduction commands
no longer overwrite evidence, and the explicit-primary reorder controls are
archived and reproduce exactly. The model remains deterministic,
caller-calibrated, not an in-game scheduler and not wired into the
benchmark/runtime (T-016a).
