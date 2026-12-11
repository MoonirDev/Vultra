# Live between-draw clear investigation

Status: experimental, executed against 20 Minutes Till Dawn with the staged
D3D11/DXGI proxies. Two NVIDIA GPUs (RTX 3050, RTX 5060). Smart App Control was
disabled by the machine owner, so the binaries ran.

## Question

Can a fresh live capture contain a clear that falls *between* two replayed draws
of the same render target, so that the sequence applies it to the chained
before image?

## Method

1. Ran the game with the draw log (`VULTRA_DRAW_CAPTURE`) and the frame event
   log (`VULTRA_FRAME_EVENTS`) to correlate draw ordinals, stable
   `rtv_id`/`rtv_resource_id` and clear events.
2. Repeated the run to check reproducibility.
3. Ran full-range captures (`VULTRA_DRAW_FULL_RANGE`, `VULTRA_FRAME_EVENTS`,
   `VULTRA_DXBC_CAPTURE_DIR`) around the candidate region, then searched each
   run's own event log for a clear strictly inside a contiguous same-resource
   run.
4. Trimmed the longest same-target run from the last capture and replayed it
   with the external backend, validation enabled and `--gpus 0,1`.

## Result

- Across three runs (two log-only, three captured ranges 410-450, 425-445,
  443-455), every clear precedes a new run of its target. Within a contiguous
  same-resource run there is no clear, so a single-target sequence has no
  between-draw clear to apply. The clear is always at the first draw of the
  run, where the sequence correctly skips it because the captured
  `rtv_before` already includes it.
- The only observed exception (a 4-draw run with a mid-run clear in one
  log-only run) did not reproduce in later runs; run boundaries shift between
  launches.
- Interleaved targets between same-resource draws are separated by
  `copy_resource` events that write the other target, which the sequence
  correctly refuses to replay because the copied source contents are not
  captured.

A fresh live capture was still replayed end-to-end:

- Capture `443-455` with shader inventory (17 shaders), events and draw log.
- Trimmed to the single-target run `449-455` (7 draws, validator
  `target_groups=1`, `chained_pairs=6`, `chain_mismatches=0`, `valid=true`).
- Sequence with `--gpus 0,1 --validation`:

  ```text
  outcome=frame-sequence-replayed success=True matched=7
  skipped_clears=1 applied_clears=0 final=True validation_error_count=0
  449 gpu=0 NVIDIA GeForce RTX 3050 match=True val=0
  450 gpu=1 NVIDIA GeForce RTX 5060 match=True val=0
  451 gpu=0 NVIDIA GeForce RTX 3050 match=True val=0
  452 gpu=1 NVIDIA GeForce RTX 5060 match=True val=0
  453 gpu=0 NVIDIA GeForce RTX 3050 match=True val=0
  454 gpu=1 NVIDIA GeForce RTX 5060 match=True val=0
  455 gpu=0 NVIDIA GeForce RTX 3050 match=True val=0
  ```

- Single draw 449 on the RTX 5060: exact color, `depth_compare_ran=true`,
  `depth_match=true`, 0 mismatched depth samples, 0 validation errors.

This is the first fresh live capture (different shaders, 1920x1080, different
resources) replayed through the generalized vertex-input path on two GPUs with
exact per-draw comparisons.

## Limits

- The between-draw clear application itself is still validated only by the
  synthetic T-148 fixture (`scripts/verify-synthetic-clear.py`), because this
  title does not produce a mid-run clear in a single-target range.
- One title, two NVIDIA GPUs, one range. The trimmed run uses draws 449-455,
  where 449's captured before already includes the clear.
- The game capture required staging proxies in the game directory; the script
  removes them and reports `staged-proxies=0` afterward.

## Files

- `run-analysis.txt` - longest same-resource runs and clears for the 443-455
  capture run.
- `chain-breaks-410-450.txt` - per-draw chain breaks with their clears/copies
  from the 410-450 capture.
- `trim-validate-output.txt` - validator output for the trimmed range.
- `trim-sequence-report.json` - 7/7 multi-GPU sequence report.
- `draw-449-report.json` - single-draw depth/exactness report.
