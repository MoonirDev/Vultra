# Two-draw Vulkan frame-sequence replay

Status: experimental, one title, two draws, one adapter. This increment adds a
frame-sequence compositor: a validated frame-range capture is replayed draw by
draw through the existing per-draw Vulkan paths, and each rendered image is
written as the next draw's `rtv_before`. The final image is compared with the
last draw's captured `rtv_after`.

This is **not** a general full-frame replay. T-138 later added clear/copy/
resolve event capture and stable target IDs, and T-139 applies between-draw
clears; copies/resolves are recorded but not replayed. This increment uses the
existing per-draw captures and their supported shader paths. It is the first
two-draw Vulkan composite, not a frame graph.

## Change

- New `vultra_bench --translation-frame-sequence --draw-capture-dir <dir>
  [--json <path>]` and `RunCapturedFrameSequence`.
- The frame validator runs first (`range=`, exact contiguous ordinals,
  `rtv_ok=1`, before/after chain).
- For each draw, the capture is copied to a temp directory. Draw 1 uses its
  captured before image; each later draw receives the previous replay's
  rendered pixels as `rtv_before.bin`. `RunCapturedDrawReplay` dispatches to the
  existing Unity sprite and depth-background paths.
- The replay result exposes `rendered_pixels` for the color, sprite, depth and
  other paths so the next draw can consume them.
- Opt-in test `frame_sequence_replays_opt_in_chain` runs when
  `VULTRA_FRAME_SEQUENCE_TEST_DIR` points at a two-draw frame directory.

## Captures used

The two-draw chain comes from existing single-draw captures in `%TEMP%`:

- draw 1: `vultra-20mtd-draw1-final`, VS `0x6ac4a20eccdabf3f`, PS
  `0x376df559ebf1cde2` (Unity sprite path).
- draw 2: `vultra-20mtd-draw2-depth3`, VS `0x9d5a11256c26965a`, PS
  `0xd8e97a3256713781` (depth-background path).

`draw_1/rtv_after.bin` and `draw_2/rtv_before.bin` are byte-identical
(SHA-256 `17705F08385870D0BF6B251476E2948A08BE0223559858B43ECECE2BC93ED020`).
The older draw-1 manifest omits `rtv_samples`; the synthetic frame manifest
adds `rtv_samples=1` (the captured RTV is single-sample) so the frame validator
groups the two draws together. This is a fixture metadata correction, not a
pixel change.

The ~72 MB of binary captures are not committed; they are existing local
captures from the 20 Minutes Till Dawn single-draw work. The committed
`frame.txt`, manifests, test output and hashes are the evidence.

## Execution

The CLI executed successfully with Vulkan validation:

```powershell
vultra_bench.exe --translation-frame-sequence `
  --draw-capture-dir %TEMP%\vultra-20mtd-seq `
  --validation --json %TEMP%\vultra-20mtd-seq\sequence-report.json
```

Exit code 0. Report fields:

```text
build=2026-12-10T21:03:45Z 64b6dbf64eb4-dirty
outcome=frame-sequence-replayed success=true
range=1-2 draw_count=2 target_groups=1 chained_pairs=1 matched_draws=2
final_match=true final_max_delta=0 final_mismatched_pixels=0
final_rendered_checksum=0xf2c6d30f04050f96
final_reference_checksum=0xf2c6d30f04050f96
validation_requested=true validation_clean=true validation_error_count=0
```

The opt-in test runs the same function and adds the perturbed control:

```powershell
$env:VULTRA_FRAME_SEQUENCE_TEST_DIR = "$env:TEMP\vultra-20mtd-seq"
build\bin\vultra_tests.exe
```

```text
frame-sequence outcome=frame-sequence-replayed error= draws=2
  draw 1 outcome=game-draw-replayed error= success=1 match=1 delta=0 mism=0
  draw 2 outcome=game-depth-background-replayed error= success=1 match=1 delta=0 mism=0
frame-sequence-perturbed outcome=replay-failed
  error=draw 2 did not produce a replay image: depth background replay did not match the captured RTV
  final_match=0 mism=2073600
[ PASS ] frame_sequence_replays_opt_in_chain
[ PASS ] frame_sequence_rejects_invalid_or_multi_target
156 test(s), 2 failure(s)
```

The two test failures are the known Smart App Control blocks on
`staged_proxy_stages_and_cleans_up` and `d3d11_proxy_exports`; both sequence
tests pass. The perturbed control inverts the first replay's RGB before feeding
draw 2 and the final comparison fails on all 2,073,600 pixels, proving draw 2
consumes the first replay's output rather than a captured-before no-op. Without
`VULTRA_FRAME_SEQUENCE_TEST_DIR` the opt-in test returns early; the harness has
no separate skip status, so it reports a pass.

## Limits

- Two draws, one title, one adapter (RTX 5060, default selection). The first
  draw is a Unity sprite and the second is the depth-background path; other
  shader pairs are not covered.
- This run's captures predate T-138 event capture, so the sequence used the
  captured `rtv_before` chain only. T-138/T-139 now capture clears/copies/
  resolves with stable IDs and apply between-draw clears; copies/resolves are
  still not replayed.
- The existing captures are from an earlier single-draw session, not a fresh
  frame-range game run. The sequence CLI executed with `--validation` on the
  current build; the freshly linked proxy DLL remains Smart App Control-blocked
  for new game capture.
- The intermediate image is passed through host memory (a file copy), not a
  GPU-to-GPU image; this is not a zero-copy frame compositor.
- The ~72 MB binary captures are not committed; the text evidence and hashes are.
- Captured-state replay, not general translation.

## Files

- `frame.txt` - two-draw frame manifest (`range=1-2`).
- `manifests/draw_1.txt`, `draw_2.txt` - the two draw manifests.
- `sequence-report.json` - CLI report with validation and final checksums.
- `sequence-output.txt` - CLI stdout/stderr.
- `tests-output.txt` - test run with the sequence pass and the two SAC blocks.
- `run-environment.txt` - capture provenance and test command.
- `verification.txt` - extracted lines and hashes.
- `run-summary.json` - machine-readable summary.
