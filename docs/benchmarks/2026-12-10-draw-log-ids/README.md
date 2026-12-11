# Draw-log stable IDs (T-144)

Status: experimental instrumentation. The WARP draw-log test executed; the live
metadata scan remains blocked by Smart App Control.

## Change

- `LogDraw` records the first non-null bound RTV's stable `rtv_id` and
  `rtv_resource_id` (`RenderTargetId` / `GetResource` + `ResourceId`) before
  releasing the RTVs. Slot 0 is not required; the first bound slot is used.
- The draw-log path cache is resettable for tests; the WARP test sets
  `VULTRA_DRAW_CAPTURE` before `InstallDrawHooks`, resets the cache, and calls
  `LogDraw` directly for four cases: two draws on RTV 1, one on RTV 2, and a
  slot-0-hole draw with RTV 2 in slot 1.
- The test asserts stable IDs across repeated draws, a distinct second target,
  and the first-non-null slot behavior.

## Executed evidence

Full suite: 165 tests, 0 failures on build
`2026-12-11T00:14:23Z 6e34c202122c-dirty`.

Draw-log excerpt from the WARP test:

```text
index=0 ... rtv=1 rtv_id=1 rtv_resource_id=1
index=1 ... rtv=1 rtv_id=1 rtv_resource_id=1
index=2 ... rtv=1 rtv_id=2 rtv_resource_id=2
index=3 ... rtv=1 rtv_id=2 rtv_resource_id=2
```

The first two draws reuse ID 1; the third and the slot-0-hole draw reuse ID 2.
The hole draw logs `rtv=1` and the second target's IDs, proving slot 0 is not
assumed.

## Limits

- One WARP device/context and synthetic draws; not a game scan.
- A live metadata-only scan produced no draw log under the current Device Guard
  block, so range discovery on a real game is still pending.
- Pointer-keyed IDs can alias after release; the draw log grows with every
  logged draw; only one target identity is recorded per draw.
- No execution claim beyond the unit test.

## Files

- `tests-output.txt` - full 165-test run with the draw-log lines.
- `draw-log-excerpt.txt` - the four logged draws.
- `run-summary.json`, `verification.txt` - provenance and hashes.
