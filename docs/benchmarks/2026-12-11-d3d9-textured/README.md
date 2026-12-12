# D3D9 textured replay: canonical descriptors and a tightened tolerance

Status: experimental. The textured draw now reaches the canonical descriptor
layout, and the edge tolerance no longer hides texture differences. The
textured image is still not exact (64 pixels), which is the open gap.

## Change

- When the D3D9 subset translator produces the shaders, the replay renders
  with the external-style descriptor layout (`external_backend ||
  d3d9_external_layout` in the render call), so the canonical bindings emitted
  by the translator (sampler `sN` at set 1 binding `4+N`, texture `tN` at
  `8+N`, VS inputs mapped from `input_layout.txt`) are actually bound. The
  hand-written fallback keeps the legacy combined-sampler layout.
- The edge tolerance is now coverage-only: a mismatched pixel is accepted only
  when the reference still equals the captured before value (the draw did not
  cover it) and the replayed pixel changed it and sits on a rendered-color
  edge. Wrong colors and shifted texture detail are rejected.

## Executed evidence

Textured proxy capture (4x4 texture, `TEXCOORD0`, `texld`), subset translator:

```text
outcome=failed success=False translator=d3d9-subset
mismatched=64 max_delta=162 tolerated=0 validation_errors=0
rendered=0x349ac1f574462e65 reference=0x0f1ac88efae9e8f5
```

The 64 mismatches are a texture-detail band (e.g. `(28,24)` rendered
`(13,108,12)` vs reference `(13,162,12)`) plus the 16 left-edge pixels of the
triangle. With the previous looser rule they were silently "tolerated"; they
are now reported as a failure, which is correct.

Untextured capture through the hand-written fallback (unchanged):

```text
outcome=game-draw-replayed-tolerated success=True
mismatched=16 tolerated=16
```

Unit suite: 176 tests, 0 failures.

## Probe result (2x2 point-sampled texture)

The test app now binds a 2x2 texture with distinct texels (red, green / blue,
yellow) and forces point sampling. Replaying it gives 32 mismatched pixels
(max delta 51). Comparing the exported image with `rtv_after.bin` at interior
points shows the sampled texels agree everywhere away from texel boundaries
(e.g. `(24,40)` red, `(32,40)` green, `(32,20)` yellow in both), so there is no
texel-row swap or upload-orientation error. The residual is:

- 16 pixels on the triangle's left edge (the documented fill-rule tie), and
- 16 pixels on texel boundaries, where a sub-texel interpolation difference
  flips which texel is selected.

D3D9 interpolates vertex attributes with its own fixed-point precision; Vulkan
uses the implementation's precision. That last difference is a rasterizer
property, not a translation error, and matching it exactly is not practical.
The coverage-only edge tolerance correctly rejects these non-coverage
differences, so the textured replay is reported as failed rather than accepted.

## Limits

- One test-app capture; the textured draw is not exact.
- The tolerance is opt-in and now only excuses coverage differences.
- No D3D9 shader compiler; the subset translator covers the probe/test-app
  instruction set.

## Files

- `textured-replay-report.json` - textured replay (64 mismatches, rejected).
- `untextured-legacy-report.json` - hand-written fallback still tolerated.
- `tests-output.txt` - 176/0 suite.
