# Launcher GPU selection (T-134)

Status: implemented, real-hardware checked, unit-tested. This controls Vultra
benchmark and bridge child processes only; it does not route game rendering.

Build used for the archived run: `2026-12-10T12:38:43Z ead3ecd90eb7` (clean
tree; the unrelated in-progress `src/translate/device_wrapper.hpp` change was
stashed for the build).

## What changed

- Dashboard GPU cards and the Settings page expose a per-device on/off
  selection.
- **Use all** selects every usable device. **Discrete only** selects usable
  discrete GPUs and excludes integrated/virtual devices.
- The selection saves immediately to `rendering.selected_gpus` in
  `config.json`; an empty list keeps the backward-compatible "all usable GPUs"
  behavior. Settings → **Save preferences** also saves the rest.
- The selected list is passed explicitly to child processes as `--gpus`
  whenever a selection is known; one selected GPU additionally forces
  `--single-only`.
- Host/shared-memory bridge runs require two selected live devices; an empty or
  one-device live selection fails instead of letting the CLI auto-select
  excluded GPUs.
- The last selected usable GPU cannot be deselected through the UI.
- A saved list that matches no current usable device selects nothing; the user
  must select again. It never silently routes work to excluded devices.

## Real hardware

Devices:

| Index | Device | Type | Selected |
|---|---|---|---|
| 0 | NVIDIA GeForce RTX 5060 | discrete | yes |
| 1 | NVIDIA GeForce RTX 3050 | discrete | yes |
| 2 | AMD Radeon(TM) Graphics | integrated | no |

Direct child-process check:

```text
vultra_bench.exe --benchmark all --quick --gpus 0,1 --json benchmark-gpus-0-1.json
```

Result: `all_valid=true`, `distributed_validated=true`, zero mismatched pixels,
compute checksum `0x81c061fa84190959`, render checksum `0xc0bf72ab99d4366b`
(matching the single-GPU reference), and GPU 2 reported `selected=false`,
`participated=false`.

Single-GPU check with only GPU 1 selected:

```text
vultra_bench.exe --benchmark all --quick --gpus 1 --single-only
```

Both workloads report `single-gpu-only`, `multi_gpu_requested=false`; only GPU 1
is selected and participating.

Stale-list check with seeded `selected_gpus=[99]`:

```text
0 of 3 GPU(s) selected
Saved selection matched no usable device; select a GPU again.
Dashboard: No GPU selected
Click Run bridge -> Select at least two usable GPUs for a bridge probe.
vultra_bench.exe child processes: 0
```

`launcher-no-gpu-selected.png` captures that state and the bridge refusal.

Launcher check with a seeded `config.json` containing
`rendering.selected_gpus=[0,1]`:

```text
passed=True error=
gpu_count=3 gpu_selected=0,1
gpu_note=3 Vulkan device(s), 3 usable for benchmarking, 2 selected.
```

Auto-save check against the real window (client 1280x860, 96 DPI, posted
`WM_LBUTTONDOWN` at the GPU 0 card and then **Use all**):

```text
before=          (automatic: all usable)
after_toggle=1,2 (GPU 0 excluded)
after_use_all=   (automatic: all usable)
```

`launcher-gpu-selection.png` is a direct `PrintWindow` capture of the real
launcher showing GPU 2 excluded, the "2 of 3 GPU(s) selected" header,
and the **Use all** / **Discrete only** actions.

## Verification

```text
vultra_tests.exe: 145 tests, 0 failures
CTest: 3/3 (run at final verification)
```

New unit coverage:

- config `selected_gpus` round-trip and sanitization (negative, >1023,
  duplicate and non-numeric entries);
- empty selection = all usable;
- explicit selection and stale-list no-work behavior;
- persistence guards for legacy reports and empty usable sets;
- last-selected-GPU refusal;
- **Discrete only** with and without a discrete device;
- three usable devices with one excluded produce a filtered `--gpus` list;
- configured-list fallback without a live scan;
- legacy report fallback does not block a run or discard the persisted list;
- legacy-derived `usable` flags never count as selectable;
- bridge selection requires two live selected devices and fails on zero/one
  even when a configured list exists; more than two truncates to the first two;
- single-GPU selection forces `single-only`.

## Files

- `gpu-list.json` — live device enumeration.
- `benchmark-gpus-0-1.json` — quick benchmark with GPU 2 excluded.
- `benchmark-single-gpu-1.json` — single-GPU run with only GPU 1 selected.
- `ui-smoke.json` — launcher smoke report with `gpu_selected=[0,1]`.
- `ui-smoke-config.json` — seeded config used by the launcher check.
- `autosave-verification.txt` — real-click auto-save output.
- `launcher-gpu-selection.png` — real launcher capture with GPU 2 excluded.
- `launcher-no-gpu-selected.png` — stale-list state and blocked bridge click.
- `verification.txt` — condensed command output.

## Limits

- Selection applies to benchmark/bridge children, not games. Game rendering is
  still not routed through Vultra, and no per-profile game GPU assignment is
  claimed.
- The UI smoke verifies that the persisted selection is loaded and displayed;
  the real-click auto-save check verifies that card/Use all changes persist.
  The benchmark-button argument path is covered by the unit-tested helper plus
  the direct `--gpus 0,1` child run, not by a click-driven UI benchmark run.
- Independent review rounds 1 and 2 found persistence/legacy, dashboard-state
  and bridge fail-closed issues; the fixes are applied and the final review
  accepted the feature. No AMD/Intel-only selection run, no GPU handle-leak
  measurement, and no test of a device disappearing between scan and run.
