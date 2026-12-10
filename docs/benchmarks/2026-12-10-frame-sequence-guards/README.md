# Frame-sequence event guards (T-140)

Status: experimental, test-only increment on the existing 20MTD two-draw
sequence fixture. This is not a new live capture and not general translation.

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
- Malformed event lines fail closed: strict unsigned numeric parsing (rejecting
  negatives/overflow), a required `at_draw`, `event=` token and clear
  `rtv_id`, and exactly four color components. Malformed lines are rejected
  before window filtering.
- Unknown event types in the window fail closed.
- Draw-manifest order/count must match `frame.txt`.

The result JSON carries `skipped_clears` and `unhandled_events`; the frame
validator parses and emits `rtv_resource_id`.

## Executed coverage

### Full suite (163 tests, 0 failures)

The review-fix build executed end-to-end:

```text
frame-sequence-clear            applied=1 skipped=0 final_match=0 mism=2073600
frame-sequence-clear-other      applied=0 skipped=1 final_match=1
frame-sequence-clear-prefirst   applied=0 skipped=1 final_match=1
frame-sequence-copy-read        unhandled=0 final_match=1
frame-sequence-copy-write       outcome=unsupported-event unhandled=1
frame-sequence-resolve-write    outcome=unsupported-event unhandled=1
frame-sequence-clear-format     outcome=unsupported-format (format 87)
frame-sequence-copy-no-res      outcome=unsupported-capture (rtv_resource_id)
frame-sequence-mixed-res        outcome=unsupported-capture (disagree)
frame-sequence-clear-msaa       outcome=unsupported-format (samples 2)
malformed cases                 unsupported-event / unsupported-capture
163 test(s), 0 failure(s)
```

The matching-clear mismatch is all 2,073,600 pixels, proving the clear reached
the replayed frame. The non-matching and pre-first cases still match exactly.
The writing-copy/resolve cases fail before any replay, so the tool cannot
report a false success for a frame operation it did not perform.

The previous 160/0 run is retained as `tests-output-prefix-160.txt`. An earlier
review-fix build was blocked by Smart App Control (Device Guard exit 4551);
`tests-output-blocked.txt` records that attempt. The block lifted for the
22:22:39 build, which executed the 163 tests.

### CLI cross-check

The same guard cases were also executed through `vultra_bench.exe` on fixture
copies (`cli-guard-output.txt`), including the review's missing-`rtv_id` clear,
negative `at_draw`, and trailing color content:

```text
[malformed-color]       unsupported-event: malformed frame event line
[clear-missing-rtv-id]  unsupported-event: malformed frame event line
[negative-at-draw]      unsupported-event: malformed frame event line
[color-trailing]        unsupported-event: malformed frame event line
[unknown-event]         unsupported-event: unknown frame event at_draw=2
[missing-event]         unsupported-event: malformed frame event line
[missing-src]           unsupported-capture: copy_resource lacks dst_id/src_id
[nonmatching-clear]     success, applied=0, skipped=1, final_match=true
[multisampled-clear]    unsupported-format: samples 2
[mixed-resource-ids]    unsupported-capture: disagree on rtv_resource_id
```

T-142 later moved mixed-resource detection into `ValidateCapturedFrame`, which
groups by stable `rtv_resource_id`; the mixed-resource line above records the
T-140 build behavior, and the live 806-810 evidence records the T-142 behavior
(validator reports two groups, sequence rejects at the one-group preflight).

## Limits

- Test-only evidence; no live game run for this increment. The fixture is the
  same 20MTD two-draw composite used by T-137/T-139.
- The guard treats any copy/resolve that writes the target resource as
  unhandled, regardless of subresource; it does not replay copies/resolves.
- The clear fill still assumes RGBA8 UNORM; sRGB/BGRA and MSAA targets fail
  closed rather than being converted.
- Skipped clears are counted but not individually logged with a reason.
- Manifest-order mismatch is guarded in code but has no dedicated test; the
  validator normally rejects such captures before the sequence.
- Pointer-keyed IDs can alias after release; the process-wide event log and
  `LoadFrameEvents` read are uncapped (see K-065/K-066).

## Files

- `tests-output.txt` - full 163-test run on the review-fix build.
- `tests-output-prefix-160.txt` - previous 160-test run.
- `tests-output-blocked.txt` - historical SAC block attempt.
- `cli-guard-output.txt` - CLI executions of the guard cases.
- `run-summary.json` - scope, executed cases, hashes.
- `verification.txt` - build strings, hashes and reproduction commands.
