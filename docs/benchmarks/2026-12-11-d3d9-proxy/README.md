# D3D9 staged proxy: first increment

Status: experimental and **incomplete**. The proxy loads, forwards and
intercepts device creation and shader creation, but the state/draw hooks do not
fire for the test app's later calls yet (open issue below).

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

## Open issue

The device vtable is patched (a call made from inside the installer reaches
the hooks) and the app's `CreateVertexShader`/`CreatePixelShader` calls reach
their hooks, but the app's later `SetVertexShader`/`SetStreamSource`/
`SetIndices`/`DrawIndexedPrimitive` calls do not, for an unexplained reason.
Until that is resolved the proxy does not capture draw state.

## Limits

- No draw-state capture yet (see above), so no replayable capture from the
  proxy and no exact per-draw comparison of a proxy-captured D3D9 draw.
- The vtable patch relies on SDK-declared method order (verified against
  d3d9.h by parsing the header).
- The capture format writing from the proxy is not implemented; it writes its
  own log/manifest.
- One adapter, one test app.

## Files

- `capture.txt`, `shader-manifest.txt` - what the proxy recorded.
- `tests-output.txt` - 173/0 suite.
