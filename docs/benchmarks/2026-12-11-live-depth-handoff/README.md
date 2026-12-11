# Live ABI depth handoff across GPUs

Status: experimental, executed on the RX 6500 XT / RTX 5060 / RTX 3050 machine.
Build `2026-12-11T00:33:07Z eb006199b778` plus the working-tree changes.

## Change

- The live-shared harness has an ABI-7 case (`--translation-live-shared-depth`)
  that creates color, flag and before shared textures plus a legacy KMT shared
  depth-stencil texture seeded from `depth_before.bin`, calls
  `VultraLiveRenderSharedFlaggedLiveDepth`, reads the color back and checks the
  flag against the CPU checksum of `rtv_after.bin`.
- `VULTRA_LIVE_RENDER_ALT_GPU=<vulkan index>` makes the live depth replay render
  the capture on that GPU first and then upload the pixels and flag through
  host memory into the shared textures on the presenting adapter (keyed mutex
  acquire 0 / release 1). Without it the previous single-GPU path runs.

## Executed evidence

Capture: draw 502 (1600x900, depth background, D32S8, 12-mip BC3 texture).

```text
import on RTX 5060, no handoff:      validated reference_match=true
                                    flag_match=true mismatched_bytes=0
import on RTX 5060, render on RTX 3050 (ALT_GPU=3):
                                    validated reference_match=true
                                    flag_match=true mismatched_bytes=0 max_delta=0
import on RTX 5060, render on RX 6500 XT (ALT_GPU=0):
                                    failed
                                    "cross-GPU render failed: depth background
                                     replay did not match the captured RTV"
import on RX 6500 XT, no handoff:    failed mismatched_bytes=11480 max_delta=1
                                    flag_match=false
```

The AMD cases fail on the known vendor-specific 1-ULP difference for this draw
(the same 11,480 bytes measured earlier with both hand-written and external
shaders), not because of the handoff: the RTX 3050 render hands off through
host memory into the RTX 5060 shared textures and the D3D11 readback matches
the capture byte-for-byte with the flag set.

Unit suite: 172 tests, 0 failures.

## Limits

- The live before/depth textures are created by the harness, not imported from
  a running game; the handoff still renders from the captured data rather than
  the live D3D11 before/depth contents.
- One adapter pair per run, host-memory transfer, sequential render then upload.
- One title capture.

## Files

- `harness-baseline-5060.json` - single-GPU live depth validation.
- `harness-handoff-render3050.json` - cross-GPU handoff validation.
- `harness-handoff-render-amd.json` - AMD render fails the exact comparison.
- `harness-import-amd.json` - AMD import baseline showing the 1-ULP difference.
