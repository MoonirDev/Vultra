# Independent review — T-134 launcher GPU selection

Reviewer: Agent 10 (independent review)
Dates: 2026-12-10
Scope: launcher per-device GPU selection, persistence, benchmark/bridge child
arguments, dashboard/Settings UI, tests and evidence.

Status: **accepted**. The feature remains scoped to Vultra benchmark and bridge
child processes; games still launch unmodified.

## Round 1 — accept with required fixes

Reviewed the implementation at `3f30cec` and evidence `7ee2fb2`.

Medium findings:

1. `SaveSettings` treated any non-empty report GPU list as live. A legacy report
   (usable derived from the old `selected` flag, `usable_known=false`) could
   clear or rewrite `rendering.selected_gpus`; zero usable GPUs also blocked all
   other settings saves.
2. GPU selection actions only mutated the view model. The Dashboard had no save
   affordance, so **Detect again** discarded unsaved changes despite docs saying
   the selection was persisted.
3. CHANGELOG/TASKS/PROJECT_STATE still described a “strict subset only”
   `--gpus` argument after the implementation had switched to passing the
   selected list whenever known.

Actionable Lows: unused `filtered` contract, silent stale-list fallback to all
usable GPUs, pre-scan `0 of 0` header, fractional config values, int-cast guard,
`140 cases` count, dashboard multi-GPU panel ignoring the multi-GPU toggle.

Fixes landed in `f37fbe5` (plus evidence re-pin `0d1384c`):

- `PersistGpuSelection` only writes a live, non-empty usable selection;
  `SaveSettings` still saves other preferences in legacy/zero-GPU states.
- Toggle/Use all/Discrete only auto-save immediately; real-click check:
  `[] -> click GPU 0 -> [1,2] -> Use all -> []`.
- Applying a saved list that matches no live device selects nothing and warns.
- Fractional entries rejected; index conversions guarded; pre-scan header and
  multi-GPU panel corrected; `filtered` removed; docs updated.

## Round 2 — accept with required fixes

Reviewed the fixes at `f37fbe5` / HEAD `ead3ecd`.

High finding:

1. Bridge probes could still auto-select after a stale list left zero selected.
   `BuildBridgeGpuSelection` returned an empty list, and both starter methods
   omitted `--gpus`, so the CLI selected the first two usable devices — devices
   the user had excluded.

Medium findings:

2. The dashboard had no zero-selected branch and mislabeled the state as a
   single-GPU run.
3. Legacy report actions could append “Saved.” even though
   `PersistGpuSelection` refused to write.

Fixes landed in `ead3ecd` (evidence re-pin `9e8f0d9`):

- With live usability, bridge selection requires at least two selected live
  GPUs; zero/one is invalid before any configured fallback.
- `UsableGpuIndices`, `SelectedGpuIndices`, `SelectAllGpus`,
  `SelectDiscreteGpus`, `ToggleGpuSelection` and `ApplyGpuSelection` require
  `usable_known`, so legacy flags are never selectable.
- Dashboard has an explicit **No GPU selected** state; buttons are disabled
  without live usability; app handlers re-check it.
- `SaveGpuSelection` reports “Saved.” only after an actual config write.

Verified stale state: `selected_gpus=[99]` shows `0 of 3 GPU(s) selected`,
“No GPU selected”, and **Run bridge** returns “Select at least two usable GPUs
for a bridge probe.” with `vultra_bench.exe` child count 0.

## Round 3 — final verdict

Reviewed `ead3ecd` (HEAD `9e8f0d9`, evidence-only difference). `vultra_tests.exe`
reported **145/145 pass**. The round-2 High and both Mediums are closed. No
material regression found: auto-save only touches `rendering.selected_gpus`,
benchmark and bridge fail closed consistently, and the game-routing scope
statements remain correct.

Residual limits (not blockers):

- The final reviewer did not independently rerun CTest; archived verification
  reports 3/3.
- No AMD/Intel-only selection run and no device-disappears-between-scan-and-run
  test.
- The benchmark-button argument path is covered by unit-tested helpers plus a
  direct `--gpus` run, not by a click-driven UI benchmark run.

Evidence: `docs/benchmarks/2026-12-10-gpu-selection/`.
