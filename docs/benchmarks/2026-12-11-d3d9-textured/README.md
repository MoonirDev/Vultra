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

## Open gap

The textured sample differs by roughly one texel row in places, so the
interpolated texture coordinate or the sampler state does not exactly match
D3D9 yet. Candidate causes: D3D9 texture-coordinate interpolation conventions
versus the Vulkan vec4 varying, the default sampler state, or the 4x4 texture
upload orientation. This needs a focused comparison (for example a single-texel
probe texture) before it can be fixed.

## Limits

- One test-app capture; the textured draw is not exact.
- The tolerance is opt-in and now only excuses coverage differences.
- No D3D9 shader compiler; the subset translator covers the probe/test-app
  instruction set.

## Files

- `textured-replay-report.json` - textured replay (64 mismatches, rejected).
- `untextured-legacy-report.json` - hand-written fallback still tolerated.
- `tests-output.txt` - 176/0 suite.
