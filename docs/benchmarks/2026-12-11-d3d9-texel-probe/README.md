# D3D9 texel-boundary probe

Status: experimental. Locates the textured residual with a single-texel probe
instead of guessing.

## Probe

The D3D9 test app binds a 1x2 texture (row 0 red, row 1 blue) with point
sampling, so the `v = 0.5` texel boundary is one horizontal line across the
triangle. The draw is captured through the staged proxy (Vultra format) and
replayed through the subset translator, exporting the image with
`--draw-replay-image`.

## Result

```text
column 24 reference: texel boundary y=33
column 24 rendered : texel boundary y=32
column 32 reference: texel boundary y=33
column 32 rendered : texel boundary y=32
```

The boundary is consistently one pixel higher in the Vulkan replay than in
the D3D9 reference (`mismatched=32 max_delta=51 validation_errors=0`, all on
the boundary line plus the fill-rule edge). The sampled texel colors agree on
both sides of the line.

## Interpretation

The interpolated texture coordinate differs by about one pixel-step
(`dv ~ 1/32` over this triangle) between the D3D9 fixed-function interpolator
and the Vulkan rasterizer. It is a rasterization/interpolation property, not a
wrong texture, sampler, upload orientation or shader. Matching D3D9's
interpolator exactly would mean emulating its fixed-point attribute setup,
which the project does not do.

## Limits

- One probe texture, one draw, one adapter family.
- The residual is measured, not eliminated; the textured replay therefore
  still requires the documented opt-in tolerances.
- No D3D9 game is available on this machine, so the probe uses the test app.

## Files

- `replay-report.json` - replay result.
- `boundary.txt` - measured boundary rows.
