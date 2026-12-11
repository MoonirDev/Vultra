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
validation errors; 16 of 4,096 pixels differ. To localize them, the replay now
also has `--draw-replay-image <bmp>` (added this turn) and the exported image
was compared pixel-by-pixel with `rtv_after.bin`:

```text
(31,17) (30,19) (29,21) ... (16,47)
rendered=(25,229,51,255) reference=(0,0,0,255) before=(0,0,0,255)
```

All 16 pixels lie exactly on the triangle's left edge (x decreases by one as y
increases by two, from (31,17) to (16,47)); the triangle's vertices are at
integral pixel coordinates (16,48), (32,16), (48,48). The Vulkan rasterizer
covers those pixels while the D3D9 one does not - a top-left fill-rule
tie-break on pixel centers that fall exactly on the edge. The screen-space
geometry and winding are identical in both replays (the viewport mapping is
the validated D3D convention), so this is a rasterizer implementation
difference on exact ties, not a shader, state or coordinate mismatch.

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

`--draw-replay-image <bmp>` is a new general option that exports the replayed
draw image (32-bit BMP) for exactly this kind of analysis.
