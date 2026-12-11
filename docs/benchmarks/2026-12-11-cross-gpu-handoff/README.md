# Cross-GPU host-memory handoff into a shared texture

Status: experimental, executed on the RX 6500 XT + RTX 5060. Build
`2026-12-11T00:33:07Z eb006199b778` plus the working-tree changes.

## Change

- `RunD3d11TextureShareProbe` takes an optional RGBA8 upload buffer. When set,
  the Vulkan side copies it into the imported D3D11 shared texture through a
  host-visible staging buffer instead of clearing, and the D3D11 readback is
  compared byte-for-byte with the uploaded pixels (with a first-mismatch
  description).
- New CLI modes: `--bridge-d3d11-texture-upload` (deterministic gradient) and
  `--bridge-d3d11-handoff --draw-capture-dir <dir> --bridge-render-gpu <n>`
  (render the captured draw on one GPU, upload its top-left 1024x1024 region
  into the shared texture on the D3D11 adapter). `--bridge-render-gpu` selects
  the render device; `--gpus` selects the importing Vulkan device.

## Executed evidence

Gradient upload into the shared texture on the AMD RX 6500 XT:

```text
outcome=validated success=True content_match=True mismatched_pixels=0
keyed_mutex=True keyed_mutex_used=True gpu_name=AMD Radeon RX 6500 XT
```

Cross-GPU handoff of live draw 447:

```text
rendered draw on NVIDIA GeForce RTX 5060 (gpu 1), importing on gpu 0
outcome=validated success=True content_match=True mismatched_pixels=0
keyed_mutex_used=True gpu_name=AMD Radeon RX 6500 XT
```

The draw is rendered exactly on the RTX 5060, its pixels travel through host
memory, and they are written into the D3D11 shared texture on the RX 6500 XT
with a keyed mutex; the D3D11 readback on the AMD adapter matches the rendered
region exactly.

Unit suite: 172 tests, 0 failures.

## Limits

- This validates the handoff mechanism in the bridge harness, not the in-game
  `--translation-live-shared` ABI path: the live D3D11 depth/before resources
  are not yet imported on one GPU and rendered on another.
- The texture is a fixed 1024x1024 RGBA8, one NT-handle shared texture with a
  keyed mutex.
- The render and import are sequential (render completes, then the upload); no
  overlap or double buffering.
- One title capture and one adapter pair.

## Files

- `handoff-447-render5060-importamd.json` - cross-GPU handoff report.
- `upload-gradient-amd.json` - host-memory upload into the shared texture.
