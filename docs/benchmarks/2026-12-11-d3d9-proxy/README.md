# D3D9 staged proxy: first increment

Status: experimental. The proxy loads, forwards and intercepts device
creation, shader creation, state setters and the indexed draw. The interception
loss described in earlier revisions was caused by the D3D9 runtime swapping the
device object's vtable pointer back to the shared table; the proxy now patches
the shared table in place.

## Change

- `src/translate/d3d9_proxy.cpp` exports `Direct3DCreate9`/`Direct3DCreate9Ex`,
  forwards them to the real `System32\d3d9.dll`, and patches each returned
  object's vtable (a private copy per object) instead of reimplementing the
  interfaces.
- `IDirect3D9::CreateDevice` is intercepted; the returned `IDirect3DDevice9`
  vtable copy intercepts `CreateVertexShader`, `CreatePixelShader`,
  `SetVertexShader`, `SetPixelShader`, `SetStreamSource`, `SetIndices`,
  `SetVertexDeclaration`, `SetFVF`, `DrawPrimitive` and
  `DrawIndexedPrimitive`, each forwarding to the original entry.
- With `VULTRA_D3D9_CAPTURE_DIR` set it records `capture.txt`, the raw shader
  bytecode (`GetFunction`) with hashes, and (in the draw hook) the render
  target before/after.
- `src/apps/d3d9_test_app.cpp` (`vultra_d3d9_app`) creates a D3D9 device, draws
  one indexed triangle and presents; it is used with the proxy staged as
  `d3d9.dll`.

## Executed evidence

Running the test app with the staged proxy:

```text
draw=0x00000000 present=0x00000000

capture.txt:
create-device
device-installed

shaders/manifest.txt:
stage=vs file=shader_0_vs.bin size=184 hash=0x891098b6c9851271
stage=ps file=shader_1_ps.bin size=116 hash=0xd9cec8fe8ad42dfe
```

The shader hashes equal the D3D9 probe pair, so the capture would feed the
existing D3D9 translation path. Unit suite: 173 tests, 0 failures.

## Resolution (T-186)

The per-object vtable copy stopped intercepting because the runtime swaps the
device object's vtable pointer back to its shared table after certain calls.
Patching that shared table in place (`VirtualProtect`, idempotent per vtable,
original entries saved) keeps interception active. The staged app now records
`SetStreamSource`, `SetIndices`, `SetVertexShader` and the indexed draw:

```text
draw=0 type=4 base=0 min_index=0 vertices=3 start=0 primitives=1 stride=12
offset=0 fvf=0x00000000 ... rtv=64x64 format=21
before=0x6927fac75e74a325 after=0x844ab9c1f8e114e5
vs=0x891098b6c9851271 ps=0xd9cec8fe8ad42dfe hr=0x00000000
```

## Limits

- The proxy writes its own log/manifest, not the Vultra capture format, so no
  proxy-captured D3D9 draw has been replayed yet.
- The vtable patch relies on SDK-declared method order (verified against
  d3d9.h by parsing the header).
- The capture format writing from the proxy is not implemented; it writes its
  own log/manifest.
- One adapter, one test app.

## Files

- `capture.txt`, `shader-manifest.txt` - what the proxy recorded.
- `tests-output.txt` - 173/0 suite.
