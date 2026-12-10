# Frame event capture and stable render-target IDs

Status: experimental, one title/range, one adapter. This increment records
non-draw D3D11 operations and assigns stable render-target/resource IDs, so a
frame capture can explain target changes and clears.

## Change

- Hooked `ID3D11DeviceContext::ClearRenderTargetView`, `CopyResource`,
  `CopySubresourceRegion` and `ResolveSubresource` (vtable slots 50, 47, 46 and
  57).
- Events append to `VULTRA_FRAME_EVENTS`, or to
  `<VULTRA_DRAW_FULL_DIR>\frame_events.txt` when only the frame capture
  directory is set. Each line carries `at_draw=<next global draw ordinal>`,
  the event type, stable resource/RTV IDs, and the clear color or copy/resolve
  subresource fields.
- Stable IDs are assigned on first sight of an RTV or resource and reused for
  the process lifetime. The full-draw manifest now includes
  `rtv_id=<n> rtv_resource_id=<n>`.
- WARP test `frame_events_record_clear_copy_resolve_ids` creates two RTVs,
  clears them (including a repeated RTV), copies a resource and a
  subresource, resolves a 2x MSAA texture, and checks the event lines and ID
  stability.

## WARP test evidence

`build\bin\vultra_tests.exe` with `VULTRA_FRAME_SEQUENCE_TEST_DIR` set:

```text
frame-events:
at_draw=0 event=clear rtv_id=1 color=0.250000,0.500000,0.750000,1.000000
at_draw=0 event=clear rtv_id=2 color=0.250000,0.500000,0.750000,1.000000
at_draw=0 event=clear rtv_id=1 color=0.250000,0.500000,0.750000,1.000000
at_draw=0 event=copy_resource dst_id=2 src_id=1
at_draw=0 event=copy_subresource dst_id=2 dst_sub=0 src_id=1 src_sub=0 box=1
at_draw=0 event=resolve dst_id=4 dst_sub=0 src_id=3 src_sub=0 format=28
158 test(s), 0 failure(s)
```

The repeated clear on the first RTV keeps `rtv_id=1`; the second RTV gets
`rtv_id=2`. The same run's clear-application tests also executed:

```text
frame-sequence-clear outcome=replay-failed
  error=draw 2 did not produce a replay image: depth background replay did not match the captured RTV
  applied=1 final_match=0 mism=2073600
frame-sequence-clear-other outcome=frame-sequence-replayed applied=0 final_match=1
[ PASS ] frame_sequence_clear_requires_rtv_id
```

## Live capture

20 Minutes Till Dawn, `VULTRA_DRAW_FULL_RANGE=0-2`, build
`Vultra 0.1.0 (Release, build 2026-12-10T21:10:23Z 959cc98ebab7-dirty)`
(source committed after the build as `af49735`; see `run-environment.txt`). The
freshly linked proxy loaded; the capture produced:

- `frame.txt`: `range=0-2`, draws 0-2.
- `frame_events.txt`: 3,216 events over the run; 33 events with
  `at_draw` in 0-2. The in-range events are one clear
  (`at_draw=0 event=clear rtv_id=1 color=0,0,0,0`) and copy/copy-subresource
  operations at `at_draw=0,1,2`.
- `draw_0/1/2/manifest.txt`: all three draws report `rtv_id=1
  rtv_resource_id=14 rtv_format=28` (1920x1080 RGBA8), so the three draws share
  one stable target identity.

The committed `frame-report.json`/`validate-output.txt` were regenerated from
this same capture with the later `rtv_id`-aware binary
(`2026-12-10T21:44:13Z b861e37b5c61-dirty`); each draw in the report carries
`rtv_id=1`. The capture itself was made with the earlier build listed above.

The 162.9 MB binary capture is not committed; the committed `frame.txt`,
event excerpt, manifests and test output are the evidence.

## Limits

- One title, one 0-2 range, one adapter. The event log is process-wide and
  grows beyond the captured range (3,216 events); the excerpt keeps only
  `at_draw` 0-2.
- The sequence replay applies between-draw `clear` events from
  `frame_events.txt` to the intermediate image, requires `rtv_id` on every
  draw manifest and matches the event's `rtv_id`. The clear test executed with
  a magenta clear at `at_draw=2`: `applied=1`, final mismatch 2,073,600 pixels.
  The recorded 0-2 frame's only in-range clear is at `at_draw=0`, before the
  first captured draw, so the 0-2 sequence is unchanged.
- Resolve/copy event payloads record IDs and subresource indices, not the
  copied bytes or boxes. T-140 later added event guards: copies/resolves that
  write the replayed resource fail closed, read-only copies/resolves are left to
  the per-draw capture, and non-RGBA8 clears fail closed.
- One title/adapter; no cross-vendor coverage.
- Captured-state instrumentation, not general translation.

## Files

- `frame.txt` - range manifest.
- `frame_events-excerpt.txt` - events with `at_draw` 0-2.
- `frame-report.json` - frame validator report (range 0-2, 3 draws with
  `rtv_id=1`, 2 chained pairs, 0 mismatches).
- `validate-output.txt` - validator stdout/stderr.
- `manifests/draw_0.txt`, `draw_1.txt`, `draw_2.txt` - draw manifests with
  stable IDs.
- `tests-output.txt` - 158/0 WARP test output with the event lines and the
  matching/non-matching clear tests.
- `run-environment.txt` - capture command and build.
- `verification.txt` - extracted lines and hashes.
- `run-summary.json` - machine-readable summary.
