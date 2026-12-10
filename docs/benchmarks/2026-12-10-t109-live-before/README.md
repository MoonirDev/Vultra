# T-109 / T-107b: GPU-shared pre-draw RTV

Date: 2026-12-10
Status: experimental first increment. Independent review requested.
Build: `2026-12-10T03:04:23Z a97777d990df`.

## What changed

- ABI 5 adds `VultraLiveRenderSharedFlaggedLiveBefore`.
- The proxy's opt-in `VULTRA_LIVE_RENDER_LIVE_BEFORE=1` path creates a
  shared NT-handle D3D11 copy of the game RTV before the real draw, acquires its
  keyed mutex, copies the target on the GPU, releases key 1, waits for the
  D3D11 queue, and passes its NT handle to the helper. Vulkan acquires key 1
  and releases key 0 for that texture.
- The helper imports the shared RTV as `rt_format` (UNORM or SRGB), copies it
  into its internal color image with `vkCmdCopyImage`, and skips creation and
  upload of the 8 MB `rtv_before.bin` host-visible buffer. The 8 MB disk read
  and host vector still occur; only the CPU-to-GPU upload is removed.
- The existing post-draw flag/overwrite contract is unchanged. If the ABI 5
  export or shared-before creation is unavailable, the proxy uses the ABI 4
  host-upload path (`postdraw-live-before=unavailable`). If the ABI 5 call
  itself fails, it logs `postdraw-live-before=failed` and fails closed; it does
  not retry, to avoid reusing already-released keyed-mutex state.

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

`ingame-vulkan-log.txt` contains the helper's validation-enabled log and has no
ERROR or VUID lines (denorm warnings are expected on this NVIDIA adapter).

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

- This removes the pre-draw RTV host upload only. The ABI 6 follow-up
  (`docs/benchmarks/2026-12-10-t109-live-resources/`) adds live VB/IB/CB
  residency; captured texture uploads, the `rtv_before.bin` disk read and 8 MB
  host allocation remain on this ABI 5 path.
- Live-before requires a shared NT-handle copy and a D3D11 queue wait per
  prepared draw; it is not a persistent resource cache. Performance versus the
  host upload is **untested**.
- One 20MTD `DrawIndexed`, one game, UNORM. sRGB and cross-vendor live-before
  are not exercised. External-image creation requires `UNDEFINED`. This archived
  run used the earlier `UNDEFINED` first barrier; the reviewed code now uses
  `VK_IMAGE_LAYOUT_GENERAL` as the first old layout (the D3D11 external implied
  layout), with the ABI 5 regression re-run in
  `docs/benchmarks/2026-12-10-t109-live-resources/`. Only the RTX 5060 was
  tested.
- The test-only RTV capture still reads the target back; production live-before
  mode does not.
- There is no positive automated ABI 5 harness test or imported-before negative
  control yet; the in-game run is the positive evidence.
- Post-draw remains opt-in; the pre-draw checksum gate remains the default.
