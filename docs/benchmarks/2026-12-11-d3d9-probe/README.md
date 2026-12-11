# D3D9 first increment: runtime and adapter caps probe

Status: experimental. This is the first D3D9 step; there is no D3D9 capture
proxy or translation yet.

## Change

- `FeatureProbeResult` gains a `D3d9FeatureInfo` section (runtime available,
  caps reported, vendor/device IDs, device name, VS/PS shader versions and
  models, max texture size, error).
- `ProbeD3d9` dynamically loads the system `d3d9.dll`, calls
  `Direct3DCreate9`, and queries the default adapter's identifier and HAL
  device caps. It is informational: the probe's `success` still depends on the
  D3D11/D3D12/OpenGL results as before.
- The feature report JSON includes the `d3d9` object.

## Executed evidence

`vultra_bench --translation-features`:

```text
outcome=feature-levels-probed success=true
d3d9:
  attempted=True runtime_available=True caps_reported=True
  device_name=AMD Radeon RX 6500 XT  vendor_id=4098 (0x1002)
  device_id=29759 (0x743F)
  vertex_shader_model=3.0 pixel_shader_model=3.0
  max_texture_width=16384 max_texture_height=16384
  device_created=True shaders_created=True draw_ok=True readback_ok=True
  rendered_checksum=0x844ab9c1f8e114e5 center_pixel=0xFF19E633
  error=
```

The device renders one triangle with a vs_2_0/ps_2_0 shader pair into a 64x64
backbuffer and reads it back; the center pixel is the shader's green
(0.1,0.9,0.2 -> 25,230,51).

Unit suite: 173 tests, 0 failures.

## Limits

- No D3D9 device is created and nothing is captured or translated yet; this
  only proves the runtime, adapter and caps are reachable.
- The next increments would create a real D3D9 device, wrap it in a staged
  proxy that captures shaders/state/a draw, and then map a captured D3D9 draw
  into the existing replay comparison. D3D9 shader bytecode is not DXBC, so a
  separate translation path is required.
- One adapter (the default DXGI adapter).

## Files

- `feature-report.json` - full feature report including the D3D9 section.
- `tests-output.txt` - 173/0 suite.
