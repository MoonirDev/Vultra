# Frame-sequence event guards (T-140)

Status: experimental, test-only increment on the existing 20MTD two-draw
sequence fixture. This is not a new live capture and not general translation.
The review-fix build compiles 163 tests, but the freshly linked test binary is
Smart App Control-blocked; the guard behavior was executed through the allowed
`vultra_bench.exe` CLI on fixture copies.

## Change

`RunCapturedFrameSequence` classifies every event in the captured replay window
instead of silently ignoring non-clear events:

- A `clear` at the first captured ordinal is skipped (already in the first
  draw's captured before image) and counted in `skipped_clears`.
- A `clear` whose `rtv_id` does not match the draw's stable RTV ID is skipped
  and counted in `skipped_clears`.
- A matching `clear` is applied only when the target is single-sample
  `DXGI_FORMAT_R8G8B8A8_UNORM` (28). Other formats or samples fail closed with
  `unsupported-format`; the RGBA8 fill is not applied to sRGB/BGRA or MSAA
  targets.
- A `copy_resource`, `copy_subresource` or `resolve` that writes the replayed
  resource fails closed with `unsupported-event` and sets
  `unhandled_events=1` (the first blocking write). Read-only copies/resolves of
  the replayed resource are left to the per-draw capture.
- Copy/resolve events in the window require `rtv_resource_id` on every draw
  manifest; missing IDs fail closed.
- Stable resource IDs must be consistent across all draws when present,
  independent of event types; a mixed-resource chain fails closed.
- Malformed event lines fail closed: strict numeric parsing, a required
  `at_draw` and `event=` token, and a valid four-component clear color.
- Unknown event types in the window fail closed.
- Draw-manifest order/count must match `frame.txt`.

The result JSON carries `skipped_clears` and `unhandled_events`; the frame
validator parses and emits `rtv_resource_id`.

## Executed coverage

### Last full test run (pre-fix build, 160 tests)

The original guard commit was executed end-to-end before the review fixes:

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

### Review-fix build (163 tests, SAC-blocked)

The review added malformed-event parsing, an unconditional resource-ID check,
and regression tests. The 163-test binary compiles but is blocked by Smart App
Control (Device Guard exit 4551); `tests-output-blocked.txt` records the block.
The same guard scenarios were executed through the allowed `vultra_bench.exe`
CLI on fixture copies (`cli-guard-output.txt`):

```text
[malformed-color]     exit=3 outcome=unsupported-event  error=malformed frame event line
[unknown-event]       exit=3 outcome=unsupported-event  error=unknown frame event at_draw=2
[missing-event]       exit=3 outcome=unsupported-event  error=malformed frame event line
[missing-src]         exit=2 outcome=unsupported-capture error=frame event copy_resource ... lacks dst_id/src_id
[nonmatching-clear]   exit=0 outcome=frame-sequence-replayed applied=0 skipped=1 final_match=True
[multisampled-clear]  exit=3 outcome=unsupported-format  error=... samples 2 ...
[mixed-resource-ids]  exit=2 outcome=unsupported-capture error=draw manifests disagree on rtv_resource_id
```

The unit tests for these cases are source-only until the test binary is allowed.
The CLI path calls the same `RunCapturedFrameSequence` implementation, so the
behavior is executed, but the test harness itself is not.

## Limits

- Test-only evidence; no live game run for this increment. The fixture is the
  same 20MTD two-draw composite used by T-137/T-139.
- The 163-test harness is Smart App Control-blocked; only the CLI guard cases
  were executed on the review-fix build.
- The guard treats any copy/resolve that writes the target resource as
  unhandled, regardless of subresource; it does not replay copies/resolves.
- The clear fill still assumes RGBA8 UNORM; sRGB/BGRA and MSAA targets fail
  closed rather than being converted.
- Skipped clears are counted but not individually logged with a reason.
- Pointer-keyed IDs can alias after release; the process-wide event log and
  `LoadFrameEvents` read are uncapped (see K-065/K-066).

## Files

- `tests-output.txt` - last full 160-test run on the pre-fix build.
- `tests-output-blocked.txt` - SAC block for the 163-test build.
- `cli-guard-output.txt` - CLI executions of the review-fix guard cases.
- `run-summary.json` - scope, executed cases, hashes.
- `verification.txt` - build strings, hashes and reproduction commands.
