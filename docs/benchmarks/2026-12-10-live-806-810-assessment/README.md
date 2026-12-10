# Live 806-810 capture assessment (T-141)

Status: experimental, one live 20 Minutes Till Dawn run, one adapter. This is a
capture and fail-closed assessment, not a successful frame replay.

## Purpose

Try to capture a real frame with a between-draw clear and replay it. The
earlier 0-2 capture's only clear was at `at_draw=0` (before the first draw), so
it could not exercise clear application. The earlier process-wide event log
showed a clear at `at_draw=808` on `rtv_id=1`; this run targeted the inclusive
range `806-810` to place that clear between draws.

## What was run

- `VULTRA_DRAW_FULL_RANGE=806-810`
- `VULTRA_FRAME_EVENTS=%TEMP%\vultra-20mtd-clear808\frame_events.txt`
- `VULTRA_DXBC_CAPTURE_DIR=%TEMP%\vultra-20mtd-clear808\shaders`
- Proxies staged as `d3d11.dll`/`dxgi.dll`, game started, 15 s, process tree
  terminated, proxies removed.
- Capture build: `Vultra 0.1.0 (Release, build 2026-12-10T21:55:00Z ccc009fb636c-dirty)`.
  Sequence report build: `Vultra 0.1.0 (Release, build 2026-12-10T22:22:39Z 23434c34c2e8-dirty)`.

The capture produced 5 draws, 17 shader files (13 KB) and 3,207 events. The
~260 MB draw binaries are not committed.

## Results

The frame validator accepts the capture as one target group with 4 chained
pairs, but the manifests show two different render-target resources:

```text
draw_806 rtv_id=2 res=32 vs=0xcb2961c7175ac749 ps=0xf63f3ff630febdb4
draw_807 rtv_id=1 res=29 vs=0x6ac4a20eccdabf3f ps=0x376df559ebf1cde2
draw_808 rtv_id=2 res=32 vs=0xcb2961c7175ac749 ps=0xf63f3ff630febdb4
draw_809 rtv_id=1 res=29 vs=0x6ac4a20eccdabf3f ps=0x376df559ebf1cde2
draw_810 rtv_id=2 res=32 vs=0xcb2961c7175ac749 ps=0xf63f3ff630febdb4
```

The validator groups by format/extent/samples, so it conflates the two 1920x1080
RGBA8 resources (K-063's caveat). The T-140 sequence preflight rejects the
capture:

```text
outcome=unsupported-capture
error=draw manifests disagree on rtv_resource_id
```

That is the correct result: the capture is not a single target chain, even
though the pixel chain happens to match at the switches. The resource-ID check
is unconditional when the manifests carry IDs (T-140 review fix); the committed
sequence report was regenerated with that build. No replay was attempted.

The run did **not** reproduce an in-window clear: the 48 in-range events are
copies only. The earlier `at_draw=808` clear came from the process-wide event
log of the separate 0-2 run, not from this capture; draw ordinals shift between
runs, so it did not land in this range. No live between-draw clear was applied.

## Shader coverage

Two of the five draws use the supported Unity sprite pair
(`0x6ac4a20eccdabf3f` / `0x376df559ebf1cde2`). The alternating draws use
`0xcb2961c7175ac749` / `0xf63f3ff630febdb4`, which is not a supported replay
path. Even with a single resource, this range would not replay all five draws.

The `shaders/manifest.txt` records the 17 shader hashes and sizes; the DXBC
binaries are not committed.

## Honest scope

- One title, one range, one adapter; no cross-vendor coverage.
- The validator's grouping caveat is real: it accepts a two-resource capture.
- T-140's resource-ID guard caught this before replay once the manifests carried
  IDs; the check is now unconditional when IDs are present. Because this capture
  also has copy events, it does not by itself isolate the unconditional branch;
  the mixed-ID fixture in the T-140 CLI evidence does.
- No live intermediate clear was applied; clear application remains validated
  only by the synthetic two-draw test.
- Copies/resolves are not replayed; writing copies fail closed.
- The ~260 MB draw binaries and the full 3,207-line event log are not
  committed.

## Files

- `frame.txt`, `manifests/draw_806.txt` ... `draw_810.txt` - capture layout.
- `frame_events-excerpt.txt` - the 48 events with `at_draw` 806-810.
- `frame-report.json`, `validate-output.txt` - validator acceptance.
- `sequence-report.json`, `sequence-output.txt` - T-140 fail-closed result.
- `shaders/manifest.txt` - captured shader hashes/sizes (no DXBC binaries).
- `run-environment.txt`, `run-summary.json`, `verification.txt` - provenance.
