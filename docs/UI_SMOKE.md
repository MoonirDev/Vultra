# Automated launcher UI smoke test (T-024)

Status: automated real-window smoke test. It starts the actual Win32/Direct2D
launcher, clicks the real Benchmark navigation and report-history hit regions,
verifies the loaded report state and closes the window.

## Run

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\smoke-launcher-ui.ps1 `
  -EvidenceDir docs\benchmarks\2026-12-09-t024-ui-smoke
```

CTest also runs it as `vultra_launcher_smoke` (label `ui`):

```powershell
ctest --test-dir build --output-on-failure -R vultra_launcher_smoke
```

The script skips with exit code 0 when the session is non-interactive
(`UserInteractive` false or `SESSIONNAME=Services`), so hosted CI without a
desktop does not fail.

## Isolation

The script sets `VULTRA_DATA_DIR` to a temporary directory and copies two known
archived reports:

- `benchmark-20260101-000002.json` (newest, copied from the T-035 4K report).
- `benchmark-20260101-000000.json` (older, copied from the T-027 quick report).

`VULTRA_DATA_DIR` overrides `%LOCALAPPDATA%\Vultra` for test/portable runs and
must be set before the first `paths` call. The real user data directory is not
touched.

## Internal mode

`Vultra.exe --ui-smoke <report.json> [--ui-smoke-select N]` enables a bounded
automation sequence in the real app:

1. Wait for the window and first paint.
2. Find the real `Navigate -> Benchmark` hit region via `Ui::FindHit`, convert
   its logical center to client pixels and post `WM_LBUTTONDOWN`/`WM_LBUTTONUP`.
3. Wait for the Benchmark page and find the real `SelectReport` hit whose path
   is the N-th history entry. Click it the same way.
4. Verify:
   - the active page is Benchmark;
   - `last_benchmark.available` is true and its `json_path` is the selected one;
   - exactly one history row is selected and it is the expected row;
   - the status bar names the selected file and is not an error;
   - the window exists and is visible.
5. Write a JSON report and post `WM_CLOSE`. Exit code 0 on pass, 2 on failure.

The mode only runs when the flag is present; normal launches are unchanged.

## GPU selection diagnostics

The smoke JSON also records `gpu_count`, `gpu_note` and `gpu_selected` (the
indices of usable devices selected in the launcher). This makes it possible to
seed an isolated `config.json` with `rendering.selected_gpus` and verify that
the launcher applied it without clicking a specific card:

```text
gpu_count=3
gpu_note=3 Vulkan device(s), 3 usable for benchmarking, 2 selected.
gpu_selected=0,1
```

The smoke does not run a benchmark; the child-argument selection is covered by
the launcher helper unit tests plus a direct `vultra_bench --gpus 0,1` run
(T-134).

## Fixture checks

The external script asserts the JSON fields (`passed`, `window_created`,
`window_visible`, `history_count=2`, `selected_index=1`, `selected_count=1`,
`page=benchmark`, expected/selected/last paths, `last_report_available`,
non-empty `last_report_timestamp`, and the status message). It also checks the
process exit code.

Evidence: `docs/benchmarks/2026-12-09-t024-ui-smoke/` (`ui-smoke.json`,
`summary.txt`).

## Limits

- Requires an interactive desktop and Direct2D; it is not a headless test.
- Uses internal `PostMessage` clicks at hit-region centers, not physical mouse
  input or an accessibility driver.
- Does not run a benchmark, verify GPU scan contents, resize the window or test
  scrolling beyond the visible rows.
- T-025's screenshot remains the visual reference:
  `docs/evidence/launcher-report-history-2026-12-09.png`.
