# Live 2593-2602 single-resource chain (T-146)

Status: experimental live capture. The validator accepts a 10-draw single-target
chain. The original sequence replay stopped at the per-draw depth-testing gate.

Update (T-147): the generic external draw path implemented the depth, constant
buffer and descriptor support; this range now replays 10/10 draws byte-exactly
with validation enabled. See
`docs/benchmarks/2026-12-10-live-2593-generic-replay/`.

## Capture

- 20 Minutes Till Dawn, `VULTRA_DRAW_FULL_RANGE=2593-2602`, 15 s run.
- 10 draws on resource 25 (`rtv_id=2`), 1600x900 RGBA8, single-sample.
- 9 chained pairs, 0 chain mismatches, one target group.
- Nine draws use `vs=0x09bbfd619056e9af ps=0x9ca60359f206f3ed`; draw 2602 uses
  `vs=0x330ecd09407e1d6d ps=0xc0e1e2447ccea77e`.
- The only in-range clear is at `at_draw=2593` on `rtv_id=2`, the first draw.
  The sequence correctly counts it as skipped (already in the captured before
  image); there is no between-draw clear in this range.
- The ~347.5 MB draw binaries and full event log are not committed.

## Results

Frame validator:

```text
valid=true, range=2593-2602, draw_count=10, target_groups=1,
chained_pairs=9, chain_mismatches=0.
```

Sequence:

```text
exit=3; outcome=replay-failed
error=draw 2593 did not produce a replay image: depth-testing captures are not supported
applied_clears=0 skipped_clears=1
```

The sequence reaches the per-draw replay and fails at the generic path's
depth-testing guard. The shader pair is also not one of the hand-written paths,
and the external backend reports `unsupported-backend` in this environment.

## Follow-up attempt

A second run captured `2592-2602` to place the `2593` clear at the second draw,
but the draw pattern shifted: that capture has three target groups (resources
31, 46, 48) and no clear at 2593. It is not used as sequence evidence. This
confirms that draw ordinals/patterns vary between runs and the 2593 chain is a
single captured instance.

## Limits

- One title/range/adapter; one successful capture instance.
- No replay: depth-testing support, the shader pair and the external backend are
  all missing.
- The clear is at the first draw and is skipped; no live between-draw clear was
  applied.
- ~347.5 MB binaries and the full event log are not committed.

## Files

- `frame.txt`, `manifests/draw_2593.txt` ... `draw_2602.txt` - capture layout.
- `frame_events-excerpt.txt` - 127 in-range events.
- `frame-report.json`, `validate-output.txt` - validator acceptance.
- `sequence-report.json`, `sequence-output.txt` - depth-testing failure.
- `shaders/manifest.txt` - captured shader hashes/sizes (no DXBC binaries).
- `run-summary.json`, `verification.txt` - provenance and hashes.
