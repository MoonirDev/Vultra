# Frame-sequence event guards (T-140)

Status: experimental, test-only increment on the existing 20MTD two-draw
sequence fixture. This is not a new live capture and not general translation.

## Change

`RunCapturedFrameSequence` now classifies every event in the captured replay
window instead of silently ignoring non-clear events:

- A `clear` at the first captured ordinal is skipped (already in the first
  draw's captured before image) and counted in `skipped_clears`.
- A `clear` whose `rtv_id` does not match the draw's stable RTV ID is skipped
  and counted in `skipped_clears`.
- A matching `clear` is applied only when the target is single-sample
  `DXGI_FORMAT_R8G8B8A8_UNORM` (28). Other formats fail closed with
  `unsupported-format`; the RGBA8 fill is not applied to sRGB/BGRA targets.
- A `copy_resource`, `copy_subresource` or `resolve` that writes the replayed
  resource fails closed with `unsupported-event` and sets
  `unhandled_events=1` (the first blocking write). Read-only copies/resolves of
  the replayed resource are left to the per-draw capture.
- Copy/resolve events in the window require `rtv_resource_id` on every draw
  manifest; missing IDs fail closed.
- Unknown event types in the window fail closed.
- Draw-manifest order/count must match `frame.txt`.

The result JSON now carries `skipped_clears` and `unhandled_events`.

## Executed coverage

The opt-in sequence test uses the synthetic two-draw 20MTD fixture
(`draw_1` Unity sprite, `draw_2` depth background). It patches the fixture
manifests with `rtv_id=1` and `rtv_resource_id=14` and restores them on exit.
Cases executed in one run:

```text
frame-sequence-clear            applied=1 skipped=0 final_match=0 mism=2073600
frame-sequence-clear-other      applied=0 skipped=1 final_match=1
frame-sequence-clear-prefirst   applied=0 skipped=1 final_match=1
frame-sequence-copy-read        unhandled=0 final_match=1
frame-sequence-copy-write       outcome=unsupported-event unhandled=1
frame-sequence-resolve-write    outcome=unsupported-event unhandled=1
frame-sequence-clear-format     outcome=unsupported-format (format 87)
frame-sequence-copy-no-res      outcome=unsupported-capture (rtv_resource_id)
160 test(s), 0 failure(s)
```

The matching-clear mismatch is all 2,073,600 pixels, proving the clear reached
the replayed frame. The non-matching and pre-first cases still match exactly.
The writing-copy/resolve cases fail before any replay, so the tool cannot
report a false success for a frame operation it did not perform.

## Limits

- Test-only evidence; no live game run for this increment. The fixture is the
  same 20MTD two-draw composite used by T-137/T-139.
- The guard treats any copy/resolve that writes the target resource as
  unhandled, regardless of subresource; it does not replay copies/resolves.
- The clear fill still assumes RGBA8 UNORM; sRGB/BGRA targets fail closed
  rather than being converted.
- Skipped clears are counted but not individually logged with a reason.
- Pointer-keyed IDs can alias after release; the process-wide event log and
  `LoadFrameEvents` read are uncapped (see K-065/K-066).

## Files

- `tests-output.txt` - full 160-test run with the guard lines.
- `run-summary.json` - scope, executed cases, hashes.
- `verification.txt` - build string, hashes and reproduction command.
