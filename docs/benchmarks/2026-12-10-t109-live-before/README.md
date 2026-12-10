# T-109 / T-107b: GPU-shared pre-draw RTV

Date: 2026-12-10
Status: experimental first increment. Independent review requested.
Build: `2026-12-10T02:11:08Z 03616533bc0f`.

## What changed

- ABI 5 adds `VultraLiveRenderSharedFlaggedLiveBefore`.
- The proxy's opt-in `VULTRA_LIVE_RENDER_LIVE_BEFORE=1` path creates a
  keyed-mutex D3D11 shared copy of the game RTV before the real draw, copies the
  target to it on the GPU, waits for the D3D11 queue, and passes its NT handle
  to the helper.
- The helper imports the shared RTV as `VK_FORMAT_R8G8B8A8_UNORM`, copies it
  into its internal color image with `vkCmdCopyImage`, and skips creation and
  upload of the 8 MB `rtv_before.bin` host-visible buffer.
- The existing post-draw flag/overwrite contract is unchanged. If the ABI 5
  export or shared-before creation fails, the helper falls back to the ABI 4
  host-upload path and logs `postdraw-live-before=unavailable`.

## In-game evidence

Command shape: post-draw mode with `VULTRA_LIVE_RENDER_LIVE_BEFORE=1`, external
`dxbc-spirv` shaders, draw 1, validation enabled.

`ingame-postdraw-live-before.txt`:

```text
postdraw-live-before=applied
postdraw-prepared
postdraw-flag=1
postdraw-captured
postdraw-applied
```

`target-hash.txt`:

```text
capture_size=8294400
reference_size=8294400
capture_sha256=...3ED020
reference_sha256=...3ED020
exact_match=True
mismatched_bytes=0
```

## Limits

- This removes the pre-draw RTV host upload only. Captured texture, VB, IB and
  constant-buffer uploads remain; buffer residency is the next T-107b step.
- Live-before requires a shared NT-handle copy and a D3D11 queue wait per
  prepared draw; it is not a persistent resource cache.
- One 20MTD `DrawIndexed`, one game, UNORM; the sRGB live-before proxy path is
  not yet exercised.
- The test-only RTV capture still reads the target back; production live-before
  mode does not.
- Post-draw remains opt-in; the pre-draw checksum gate remains the default.
