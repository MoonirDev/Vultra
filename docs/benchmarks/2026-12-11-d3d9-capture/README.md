# D3D9 capture increment

Status: experimental. This is the first D3D9 capture in the Vultra capture
format. It is written by a probe that controls its own D3D9 device (a staged
`IDirect3DDevice9` proxy is not implemented yet), and it cannot be replayed
until a D3D9 shader translation path exists (D3D9 bytecode is not DXBC).

## Change

- New `--translation-d3d9-capture --draw-capture-dir <dir>` mode
  (`RunD3d9Capture`): creates a D3D9 HAL device, compiles a `vs_2_0`/`ps_2_0`
  pair, draws one `DrawIndexedPrimitive` triangle into a 64x64 render target and
  writes:
  - `manifest.txt` (`api=d3d9`, draw/blend/depth/raster/sampler state, DXGI-style
    fields matching the D3D11 capture format, `vs`/`ps` hashes),
  - `input_layout.txt`, `vb.bin`/`vb0.bin`/`vb_slots.txt`, `ib.bin`,
  - `texture*.bin` and `texture_slots.txt` (a 4x4 white texture),
  - `vs_cb0..2.bin`, `ps_cb0.bin`,
  - `rtv_before.bin`/`rtv_after.bin` (the render target read back before and
    after the draw),
  - `shaders/manifest.txt` plus the raw D3D9 shader bytecode
    (`shader_0_vs.dxbc`, `shader_1_ps.dxbc`).
- The report records both shader hashes and the before/after checksums.

## Executed evidence

```text
capture_written=true rtv_changed=true
before_checksum=0x6927fac75e74a325 after_checksum=0xbd64bcf796614f25
vs_hash=0x891098b6c9851271 ps_hash=0xd9cec8fe8ad42dfe
21 capture files written (VS 184 bytes, PS 116 bytes D3D9 bytecode)
```

Replaying the capture through the existing path
(`--translation-draw-replay --draw-replay-external-backend
--draw-replay-shader-dir <capture>\shaders`):

```text
outcome=translation-failed
error=external vertex shader translation failed (invalid-input)
detail=input is not a DXBC container
```

The loader accepts every captured file and the replay reaches shader
translation, where it stops because the captured bytecode is D3D9 token
stream, not DXBC. That is the documented gap the next D3D9 increment must
close.

Unit suite: 173 tests, 0 failures.

## Shader bytecode

The captured D3D9 shader bytecode is not committed (it is game data). Only the
hash manifest is kept; the bytecode was used locally for translation.

## Limits

- No `IDirect3DDevice9` proxy: the capture records the state the probe set
  itself, not state intercepted from a game.
- No D3D9 shader translation, so no exact per-draw comparison yet.
- One fixed 64x64 draw; no textures bound to the draw (a white placeholder is
  recorded).
- One adapter.

## Files

- `capture/` - the written capture (small binaries included).
- `capture-report.json` - capture result.
- `replay-attempt-report.json` - the expected translation failure.
- `tests-output.txt` - 173/0 suite.
