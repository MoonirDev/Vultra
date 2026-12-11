# D3D9 proxy capture replayed through the D3D9 translation path

Status: experimental. The staged proxy now writes a full Vultra-format capture,
and that capture replays through the D3D9 translation path with 0 validation
errors; 16 edge pixels still differ (documented rasterizer tie-break).

## Change

- The D3D9 proxy's first indexed draw now also writes the Vultra capture format:
  `manifest.txt` (`api=d3d9` plus draw/blend/depth/raster/sampler fields and the
  real D3D9 target format in `d3d9_rtv_format`), `input_layout.txt` from the
  bound vertex declaration, `vb.bin`/`vb0.bin`/`vb_slots.txt` and `ib.bin`
  read back from the bound buffers, a 4x4 white texture with slots, zero
  constant buffers, and BGRA-to-RGBA converted `rtv_before.bin`/`rtv_after.bin`.
- The capture is written only for the first draw and only when the buffers can
  be locked and the declaration maps to supported DXGI formats; otherwise it
  logs `capture-format=skipped (reason)`.

## Executed evidence

Staged proxy with `vultra_d3d9_app`:

```text
draw=0 type=4 base=0 min_index=0 vertices=3 start=0 primitives=1 stride=12
rtv=64x64 format=21 before=0x6927fac75e74a325 after=0x844ab9c1f8e114e5
vs=0x891098b6c9851271 ps=0xd9cec8fe8ad42dfe
capture-format=written
```

Replay of the proxy capture (`--translation-draw-replay --validation`):

```text
outcome=failed translator=d3d9-hand-written
mismatched=16 max_delta=229 validation_errors=0
rendered=0x81ead10e39a72b25 reference=0xbd64bcf796614f25
```

The rendered and reference checksums equal the ones from the probe-driven
capture of the same draw, so the proxy's state/buffer/shader capture is
faithful. The 16 mismatched pixels are the known fill-rule tie on the
triangle's left edge (`max_delta=229`), not a capture difference.

Unit suite: 173 tests, 0 failures.

## Limits

- One draw from one test app; no game has been captured through this proxy yet.
- The draw is not exact because of the rasterizer tie-break (K-095), so the
  comparison is documented rather than green.
- Constant buffers now hold the real vertex/pixel registers (`vs_cb0..3`
  from VS c0-c15, `ps_cb0` from PS c0-c3) and the bound PS texture 0 is read
  back when it is a lockable A8R8G8B8/X8R8G8B8 texture (a white 4x4 placeholder
  and `texture_ok=1` otherwise). Executed: the test app's 4x4 texture is stored
  as RGBA (e.g. `(128,0,0,255)`, `(128,0,60,255)`) and `vs_cb0.bin` is exactly
  `(0.25, 0.5, 0.75, 1.0)`.
- The capture stores RGBA-converted pixels and declares `rtv_format=28` while
  the D3D9 target is A8R8G8B8 (`d3d9_rtv_format=21`).
- One adapter.

## Files

- `capture/` - the proxy-written capture (manifest, layout, buffers, textures,
  RTVs, shaders).
- `replay-report.json` - the D3D9 translation replay result.
- `tests-output.txt` - 173/0 suite.
