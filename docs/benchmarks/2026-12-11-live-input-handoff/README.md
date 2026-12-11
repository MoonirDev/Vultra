# Live before/depth input for the cross-GPU handoff

Status: experimental, executed on the RX 6500 XT / RTX 5060 / RTX 3050 machine.
Build `2026-12-11T00:33:07Z eb006199b778` plus the working-tree changes.

## Change

The `VULTRA_LIVE_RENDER_ALT_GPU` branch of the live depth replay now renders
from the game's live before/depth contents instead of the disk capture:

1. On the presenting adapter's device, import the shared before texture
   (`VK_FORMAT_R8G8B8A8_UNORM`, NT handle, keyed mutex key 1 -> 0) and the shared
   depth-stencil texture (`VK_FORMAT_D32_SFLOAT_S8_UINT`, legacy KMT handle).
2. Copy both to host-visible buffers (before RGBA8, depth+stencil 8 bytes per
   texel) with a single keyed submission.
3. Stage them into a temporary copy of the capture directory
   (`rtv_before.bin`, `depth_before.bin`).
4. Render on the alternate GPU from that directory, then upload the rendered
   color and the flag through host memory into the shared textures on the
   presenting adapter.

## Executed evidence

ABI-7 harness case (`--translation-live-shared-depth`) on draw 502:

```text
baseline (no handoff, import and render on RTX 5060):
  outcome=validated success=True reference_match=True flag_match=True

VULTRA_LIVE_RENDER_ALT_GPU=3 (render on RTX 3050, present on RTX 5060):
  outcome=validated success=True reference_match=True flag_match=True
  mismatched_bytes=0 max_delta=0
```

The handoff consumed the live before/depth shared textures, rendered on a
second GPU and the D3D11 readback matched the capture byte-for-byte with the
flag set.

Unit suite: 173 tests, 0 failures.

## Limits

- The harness seeds the shared before/depth textures from the capture, so the
  exact match validates the mechanism; it does not prove behavior when the live
  content differs from the capture.
- Host-memory transfer, sequential copy/render/upload, one adapter pair.
- One title capture.

## Files

- `handoff-live-input-render3050.json` - cross-GPU run with live before/depth.
- `baseline-5060.json` - single-GPU baseline.
- `tests-output.txt` - 173/0 suite.
