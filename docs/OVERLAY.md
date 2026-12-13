# Performance overlay (T-017)

Status: experimental. The overlay is a separate topmost Win32 window owned by
the launcher. It does not inject into a game, hook a swapchain, read another
process or attempt to bypass anti-cheat.

## Enable

Settings -> **Performance overlay**. The toggle applies immediately and is
persisted by **Save preferences** (`overlay_enabled` in the launcher config).
`VULTRA_DATA_DIR` isolates the setting for tests.

The window can be dragged; it is excluded from the taskbar
(`WS_EX_TOOLWINDOW`), never takes focus (`WS_EX_NOACTIVATE`) and is always on
top (`WS_EX_TOPMOST`).

## Displayed data

From the last parsed benchmark report (latest `benchmark-*.json` by default, or
the report selected in the T-025 history):

- Average FPS and average frame time over the measured iteration samples.
- 1% and 0.1% lows over those samples, plus the sample count.
- Frame-time graph of the measured iteration wall times.
- Result kind (compute/render), active mode (single/distributed), validation
  state, legacy state and mismatched pixels.
- Median GPU, transfer and composition times and the reported speedup.
- Participating GPUs with measured benchmark busy fraction
  (`per_gpu_ms / wall_ms`), total device VRAM from the report and the reported
  workload weight.
- Workload distribution is represented by those weights.

Live standard Windows counters, sampled every launcher timer tick:

- CPU utilization from `GetSystemTimes` deltas.
- System RAM used/total from `GlobalMemoryStatusEx`.

## Honestly unavailable

The overlay explicitly prints that these are unavailable rather than inventing
values:

- Live game native/presented FPS and frame time. No game swapchain or frame
  capture path is integrated.
- GPU temperature and power. No vendor telemetry SDK is bundled or queried.
- Live VRAM usage. Only the device-local total from the report is shown.
- Cross-GPU synchronization overhead. The report has transfer and composition
  times, not a separate sync measurement.
- Estimated pipeline latency. The overlay shows measured benchmark medians
  instead of presenting an unvalidated estimate.

## Limits

- A topmost window may not appear over exclusive-fullscreen games; borderless
  and windowed behavior is not yet validated.
- The benchmark snapshot is from the last completed run, not live game
  rendering. The title/labels say "benchmark snapshot".
- GPU busy fraction is an arithmetic mean of per-iteration busy/wall ratios, not
  a driver utilization counter.
- The 1%/0.1% lows use `max(1, ceil(n*percent))` worst samples. With a five-
  iteration benchmark both are the worst sample; the overlay shows `n` so the
  sample count is visible.
- The overlay uses GDI and is not DPI-scaled beyond the fixed 460x392 layout.
- No custom themes, metric selection or opacity controls yet; drag position is
  not persisted.

## Verification

- `overlay_frame_stats_and_metrics` covers average FPS/frame time, 1%/0.1%
  lows, CPU delta math, per-GPU busy percentages, weights, VRAM formatting,
  single/distributed selection and empty reports.
- `config_roundtrip` covers `overlay_enabled`.
- Manual UI evidence:
  - `docs/evidence/launcher-overlay-settings-2026-12-09.png` - Settings toggle
    enabled.
  - `docs/evidence/launcher-perf-overlay-2026-12-09.png` - separate overlay
    showing 16.7 FPS / 59.80 ms, 1%/0.1% lows, five-sample graph, three GPU
    rows with busy/VRAM/weight, render/distributed/validated status and live
    CPU/RAM.
- 128 unit tests; CTest 2/2 (unit + launcher UI smoke).

## In-game Present-time overlay (DXGI proxy)

A second, separate overlay lives in the staged DXGI proxy
(`src/translate/overlay.hpp`) and draws inside the presenting process immediately
before `Present`/`Present1`. It is opt-in and off by default.

Environment:

| Variable | Meaning |
|---|---|
| `VULTRA_OVERLAY=1` | Enables the in-game overlay |
| `VULTRA_OVERLAY_POSITION` | `top-left` (default), `top-right`, `bottom-left`, `bottom-right` |
| `VULTRA_OVERLAY_SCALE` | HUD scale, `1` (default) or `2` |
| `VULTRA_OVERLAY_DUMP=<path>` | Writes the post-overlay backbuffer as raw RGBA rows (8-bit targets only) |
| `VULTRA_OVERLAY_LOG=<path>` | Appends status lines (draw extent/format, dump status) |

What it draws: an alpha-blended dark panel behind four text lines - FPS with the
smoothed frame time in milliseconds, the DXGI adapter name, the DXGI adapter
count, the target resolution and format - plus a text sparkline of the recent
frame times. The glyph atlas holds all printable ASCII.

It compiles its HLSL at runtime from the system `d3dcompiler_47.dll` (nothing is
bundled), saves and restores every D3D11 state it touches (render targets,
blend, depth-stencil, input layout, topology, vertex buffer, shaders,
rasterizer state, viewport, constant buffers, PS SRV/sampler), and releases its
cached RTV on `ResizeBuffers`.

Limits: it is a text HUD (no widgets or interaction), the dump path only
supports 8-bit BGRA/RGBA backbuffers, it renders on whichever adapter presents
the swapchain (there is no multi-GPU aspect), and it has been exercised on one
title plus the present probes.
