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
  Validator/sequence/test build: `Vultra 0.1.0 (Release, build 2026-12-10T22:46:37Z 57d96d59900d-dirty)`.
  The full suite executed 164 tests, 0 failures (`tests-output.txt`).

The capture produced 5 draws, 17 shader files (13 KB) and 3,207 events. The
~260 MB draw binaries are not committed.

## Results

The pre-T-142 validator accepted the capture as one target group with 4 chained
pairs, but the manifests show two different render-target resources:

```text
draw_806 rtv_id=2 res=32 vs=0xcb2961c7175ac749 ps=0xf63f3ff630febdb4
draw_807 rtv_id=1 res=29 vs=0x6ac4a20eccdabf3f ps=0x376df559ebf1cde2
draw_808 rtv_id=2 res=32 vs=0xcb2961c7175ac749 ps=0xf63f3ff630febdb4
draw_809 rtv_id=1 res=29 vs=0x6ac4a20eccdabf3f ps=0x376df559ebf1cde2
draw_810 rtv_id=2 res=32 vs=0xcb2961c7175ac749 ps=0xf63f3ff630febdb4
```

The resource-aware validator reports two target groups and 3 chained pairs
instead of conflating the two 1920x1080 RGBA8 resources (K-063's caveat). The
T-140 sequence preflight rejects the capture:

```text
outcome=unsupported-capture
error=frame sequence requires one target group with every consecutive draw chained
```

That is the correct result: the capture is not a single target chain, even
though the pixel chain happens to match at the switches. The validator now
groups by stable `rtv_resource_id` when present; the sequence's copy/resolve
path still requires resource IDs. No replay was attempted.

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
- The validator's old shape-only grouping conflated the two resources; the
  resource-aware validator now reports two target groups, and the sequence
  requires one. The sequence's copy/resolve path still requires resource IDs.
- The live capture also has copy events, so it does not by itself isolate the
  unconditional resource-ID branch; the mixed-ID CLI fixture does.
- No live intermediate clear was applied; clear application remains validated
  only by the synthetic two-draw test.
- Copies/resolves are not replayed; writing copies fail closed.
- The ~260 MB draw binaries and the full 3,207-line event log are not
  committed.

## Next live target

The 806-810 draw log contains a 9-draw run starting at `index=2594` using
`vs=0x09bbfd619056e9af ps=0x9ca60359f206f3ed`, and the event log has a clear at
`at_draw=2594` on `rtv_id=3` (the run's first draw). Capturing `2593-2602`
would place that clear at the second captured draw, where the sequence applies
it to the intermediate feed. The 806-810 shader inventory contains the matching
`shader_12_vs.dxbc`/`shader_13_ps.dxbc`. However, the external backend
currently supports the textured Unity draw only; this `0x09bb.../0x9ca6...`
pair is rejected before translation, so the target needs per-draw external
generalization in addition to the SAC block lifting. A proxy attempt for this
range produced no capture.

## Files

- `frame.txt`, `manifests/draw_806.txt` ... `draw_810.txt` - capture layout.
- `frame_events-excerpt.txt` - the 48 events with `at_draw` 806-810.
- `frame-report.json`, `validate-output.txt` - validator acceptance.
- `sequence-report.json`, `sequence-output.txt` - T-140 fail-closed result.
- `shaders/manifest.txt` - captured shader hashes/sizes (no DXBC binaries).
- `run-environment.txt`, `run-summary.json`, `verification.txt` - provenance.
