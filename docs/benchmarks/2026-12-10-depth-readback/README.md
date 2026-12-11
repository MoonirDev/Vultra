# Depth readback and write-enabled depth control (T-149)

Status: experimental, executed on the live 2593-2602 capture. GPU: NVIDIA
GeForce RTX 5060. Backend: `%TEMP%\dxbc-spirv-src\build\tools\dxbc_compiler.exe`
via `VULTRA_DXBC_SPIRV_BACKEND`. Build `2026-12-11T00:33:07Z eb006199b778` plus
the working-tree changes.

## Change

- `LoadCapturedDraw` reads `depth_after.bin` when present.
- `RenderCapturedDrawVulkan` copies the depth aspect after the draw into a
  host-visible buffer and compares it sample-by-sample with the captured
  depth after packing it to a 4-byte plane.
- The draw JSON reports `depth_compare_ran`, `depth_match`,
  `depth_mismatched_samples`, `depth_max_delta`, `depth_reference_checksum`
  and `depth_rendered_checksum`. A depth mismatch fails the replay even when
  the color image matches.
- The post-draw depth barrier covers both aspects of the combined D32S8 image
  (required without `separateDepthStencilLayouts`); the copy still reads only
  the depth aspect.

## Executed evidence

Live draws with the captured depth (validation enabled):

| draw | color match | validation errors | depth compare | depth match | mismatched samples |
|---|---|---|---|---|---|
| 2593 | yes | 0 | yes | yes | 0 |
| 2598 | yes | 0 | yes | yes | 0 |
| 2602 | yes | 0 | yes | yes | 0 |

All three: `depth_reference_checksum = depth_rendered_checksum =
0xc438adc49dd5f325` (the captured depth planes are uniformly zero and the draws
have `depth_write=0`).

Write-enabled control (draw 2602 copy with `depth_write=1`):

```text
outcome=failed color_match=True color_mismatched=0 validation_errors=0
depth_compare_ran=True depth_match=False depth_mismatched_samples=5388
depth_max_delta=0.900270 depth_reference=0xc438adc49dd5f325
depth_rendered=0xb1ed37939c49facd
error=replayed depth does not match the captured depth
```

This proves depth writes reach the attachment and the readback detects them:
5,388 covered fragments wrote their depth (max delta 0.9003) while the color
image stayed exact, and the replay correctly failed.

Nonzero depth-plane controls (captured depth plane replaced with 1.0):

```text
draw 2602: color mismatched=1748 depth_mismatched=1440000 depth_max_delta=1
draw 2598: color mismatched=41140 depth_mismatched=1440000 depth_max_delta=1
```

Every sample mismatches (rendered 1.0 vs captured 0.0), proving the uploaded
depth plane values are imported and compared, in addition to the earlier
`LESS` comparison controls.

Regression:

- Full unit suite: 169 tests, 0 failures (Smart App Control was disabled by
  the machine owner for this run).
- Live chain: `frame-sequence-replayed`, 10/10 draws matched, 0 validation
  errors.

## Limits

- One title/adapter. Depth is single-sample D32S8 only.
- The write-enabled control is a synthetic manifest edit of a real capture;
  no live draw in the capture writes depth.
- The depth comparison uses the exact captured per-draw depth; the sequence
  does not yet carry depth from one draw to the next.
- Stencil is not compared.

## Files

- `draw-2593-report.json`, `draw-2598-report.json`, `draw-2602-report.json` -
  exact replay with matching depth.
- `draw-2602-depth-write-report.json` - write-enabled control (depth mismatch).
- `draw-2598-depth-one-report.json`, `draw-2602-depth-one-report.json` -
  nonzero depth-plane controls.
- `chain-report.json` - live chain regression.
- `tests-output.txt` - 169/0 suite.
