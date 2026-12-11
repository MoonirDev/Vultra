# Cross-GPU handoff: validated bridge path and live-path plan

Status: experimental. The bridge-level handoff is validated (T-174), and the
ABI-7 live depth handoff is now implemented and validated in the live-shared
harness (T-175, `--translation-live-shared-depth` and
`VULTRA_LIVE_RENDER_ALT_GPU`). Using a running game's live before/depth
contents as the render input is still **not implemented**.

## What is validated today

`--bridge-d3d11-handoff --draw-capture-dir <dir> --bridge-render-gpu <n>`:

1. The captured draw is replayed exactly on render GPU `n` (`RunCapturedDrawReplay`).
2. Its top-left 1024x1024 RGBA region is uploaded through host memory into a
   D3D11 shared texture (NT handle, keyed mutex) on the presenting adapter,
   using a Vulkan staging buffer on that adapter's device.
3. D3D11 reads the texture back and compares it byte-for-byte with the upload.

Executed evidence: draw 447 rendered on the RTX 5060, handed to the RX 6500 XT
shared texture, 0 mismatched pixels, keyed mutex used. A synthetic gradient
upload also validates.

## Live path today

`VultraLiveRender*` exports (live_render.cpp) call
`RenderCapturedDepthBackgroundToSharedLive*` (shader_probe.cpp), which calls
`RunCapturedDepthBackgroundReplay(capture, validation, control, gpu_index=0,
&live)`. Inside that function:

- the Vulkan instance/device is selected by the D3D11 adapter LUID;
- the live color/flag/before/depth D3D11 textures are imported as external
  memory on that device;
- the draw is rendered on that device and copied GPU-to-GPU into the shared
  color texture, with the flag written by a compute shader;
- keyed mutex acquire 0 / release 1 is attached to the submit.

## Planned live handoff

Insert an env-gated branch (for example `VULTRA_LIVE_RENDER_ALT_GPU=<index>`)
after the LUID device is created in `RunCapturedDepthBackgroundReplay`:

1. Render the capture on the alternate GPU from the captured data
   (`RunCapturedDepthBackgroundReplay(capture, validation, false, alt_gpu,
   nullptr)`) and compute the 4-word checksum on the host
   (`ComputeGpuChecksum`) to decide the flag value.
2. Import the live color and flag textures on the LUID device
   (`ImportD3D11ExternalImage`, `VK_FORMAT_R8G8B8A8_UNORM` and
   `VK_FORMAT_R8_UINT` 1x1) with `VK_KHR_win32_keyed_mutex`.
3. Upload the rendered pixels and the flag through host-visible staging
   buffers, with layout transitions UNDEFINED -> TRANSFER_DST -> GENERAL.
4. Submit once with keyed acquire 0 / release 1 for both memories and wait.

The live before/depth textures stay unused in this mode; a faithful version
needs them copied to host memory as well.

## Why it is not wired yet

`--translation-live-shared` only exercises the generic shared exports
(`VultraLiveRenderSharedGpu`/`SharedFlagged`), and the export it can reach
with a before texture (`VultraLiveRenderSharedFlaggedLiveBefore`) is the
generic Unity-pair path (`RenderCapturedDrawToSharedFlaggedLiveBefore`), not
the depth replay where the handoff belongs. The depth live path is ABI 7
`VultraLiveRenderSharedFlaggedLiveDepth`, which additionally needs a shared
depth-stencil texture created through the legacy KMT route
(`D3D11_RESOURCE_MISC_SHARED` + `GetSharedHandle`) and seeded with the captured
depth/stencil before it can reproduce a capture. A harness case for it was
attempted and reverted unvalidated, together with an unvalidated alt-GPU
branch; neither was committed.

## Next steps

1. Add a harness case for ABI 7 `VultraLiveRenderSharedFlaggedLiveDepth` with a
   KMT shared depth-stencil texture seeded from `depth_before.bin`.
2. Implement the env-gated branch above and validate with the exact per-draw
   comparison.
3. Extend it to import the live before/depth resources through host memory so
   the replacement draw uses live state on the second GPU.

## Limits

- One adapter pair (RX 6500 XT presenting, RTX 5060 rendering).
- Host-memory transfer, sequential render then upload, no overlap.
- The bridge texture is a fixed 1024x1024 RGBA8 target.
