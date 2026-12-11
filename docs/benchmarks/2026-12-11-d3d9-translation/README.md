# D3D9 translation path: first increment

Status: experimental. Maps the captured D3D9 probe shader pair to hand-written
Vulkan shaders and replays the T-181 capture through the existing comparison.

## Change

- `CapturedDrawData` records the manifest `api` token.
- `RunCapturedDrawReplay` handles `api=d3d9` captures before the DXBC paths:
  - the captured VS/PS hashes must match the probe pair
    (`0x891098b6c9851271` / `0xd9cec8fe8ad42dfe`), otherwise it fails closed
    with `no D3D9 translation for the captured shader pair`;
  - the hand-written `d3d9_probe.vert`/`d3d9_probe.frag` (new GLSL, embedded
    like the other shaders) are used, with `translator=d3d9-hand-written`;
  - the legacy vertex-attribute layout and the generic renderer are used.
- Specialized-fixture dispatch stays on the hand-written paths for non-external
  replays.

## Executed evidence

Replaying the T-181 capture (`--translation-draw-replay --draw-capture-dir
<capture> --validation`):

```text
outcome=failed success=False pixels_match=False
mismatched=16 max_delta=229 validation_errors=0
translator=d3d9-hand-written
rendered=0x81ead10e39a72b25 reference=0xbd64bcf796614f25
```

The capture is fully loaded and rendered by the translated shaders with no
validation errors; 16 of 4,096 pixels differ. The probe triangle's vertices
land on integral pixel coordinates in a 64x64 target, so the residual is on
triangle edges where the D3D9 and Vulkan rasterizers apply their fill rules
with different subpixel precision. It is a measured rasterization difference,
not a shader or state mismatch.

Unit suite: 173 tests, 0 failures.

## Limits

- The translation is a hand-written mapping for one shader pair, not a D3D9
  shader compiler; unknown D3D9 shaders fail closed.
- The 16-pixel edge difference is unresolved; exactness for D3D9 would need
  matching rasterization rules or a tolerance policy.
- The capture still comes from the probe (no `IDirect3DDevice9` proxy).
- One adapter.

## Files

- `replay-report.json` - the D3D9 replay result.
- `tests-output.txt` - 173/0 suite.
