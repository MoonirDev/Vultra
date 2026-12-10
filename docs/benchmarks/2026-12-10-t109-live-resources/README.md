# T-109 / T-107b second increment: live VB/IB/CB resource bundle

Status: experimental, review fixes applied. ABI 6 adds
`VultraLiveRenderSharedFlaggedLiveResources` and the opt-in
`VULTRA_LIVE_RENDER_LIVE_RESOURCES=1` path. It is used only together with
`VULTRA_LIVE_RENDER_POSTDRAW=1` and `VULTRA_LIVE_RENDER_LIVE_BEFORE=1`.

## What the increment does

At post-draw preparation the proxy reads the currently bound live D3D11
resources:

- IA vertex buffer 0 and index buffer,
- VS constant buffers 0, 1 and 2.

Their whole `ByteWidth` ranges are packed into one byte stream at 256-byte
aligned offsets. Because D3D11 `CopySubresourceRegion` requires the source and
destination to be the same resource type, buffers cannot be copied directly into
a texture. The proxy therefore:

1. copies each live buffer into a temporary D3D11 buffer created with
   `D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS` using buffer-to-buffer copies;
2. binds a raw `R32_TYPELESS`/`BUFFEREX` SRV and a `R8_UINT` UAV on a shared
   `DXGI_FORMAT_R8_UINT` 2D texture;
3. runs a small compute shader that writes the packed bytes into the texture in
   linear row-major order;
4. waits for the D3D11 queue and publishes an NT shared handle
   (`D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX`).

The proxy holds the keyed mutex (acquire 0 / release 1) across the copies and
the dispatch. The helper imports the texture as `VK_FORMAT_R8_UINT`, acquires
key 1 / releases 0, copies the image into a device-local `VkBuffer` with
`vkCmdCopyImageToBuffer`, and binds that buffer for the draw at the supplied
byte offsets:

- vertex buffer 0 at `vb_offset`;
- index buffer at `ib_offset`, type `UINT16`;
- uniform buffers 0-2 at `cb0_offset`/`cb1_offset`/`cb2_offset`, with ranges
  capped to the captured CB sizes.

When this succeeds the helper skips the host `memcpy` of the captured VB, IB and
CB bytes. The pre-draw RTV host upload is also skipped because ABI 6 requires the
ABI 5 live-before path.

The earlier single shared-buffer bundle was rejected by
`ID3D11Device::CreateBuffer` with `E_INVALIDARG` (`0x80070057`) on the RTX 5060,
and a direct buffer-to-texture `CopySubresourceRegion` produced an all-zero
texture because D3D11 requires same-type resources. The compute packing step
replaces both; these are implementation notes, not archived error logs.

## Review fixes

- **H1 (layout):** the first transition of both imported D3D11 source images
  (the ABI 6 bundle and the ABI 5 before image) now uses
  `VK_IMAGE_LAYOUT_GENERAL` as `oldLayout`, keeping `initialLayout =
  VK_IMAGE_LAYOUT_UNDEFINED` at creation. The Vulkan external-memory implied
  layout for `D3D11_TEXTURE_BIT` is `GENERAL`, so this preserves the externally
  written bytes without relying on driver behavior. Validation stays clean on
  the tested driver.
- **H2 (dispatch bound):** the bundle layout is computed in 64-bit and rejected
  with `postdraw-live-resources=too-large` when the pack would exceed
  `D3D11_CS_DISPATCH_MAX_THREAD_GROUPS_PER_DIMENSION` (65535), the 16384 texture
  limit, or 32-bit offsets/sizes. A unit test covers the normal layout, a
  >16.7 MB bundle, an overflow-sized layout and an empty layout.
- **M1 (CS state):** the pack saves and restores compute-shader class instances,
  not just the shader pointer.
- **M2 (predication):** predication is saved, disabled around the
  `UpdateSubresource`/copies/dispatch, and restored.
- **M4 (ABI gate):** the pack only runs after the live renderer is loaded and
  ABI 6 with the export is available; otherwise it logs
  `postdraw-live-resources=abi-unavailable` and the ABI 5 path remains.
- **M7 (IA metadata):** the capture manifest's `stride`, `vb_offset`,
  `ib_format` and `ib_offset` are parsed. The live values must match, and the
  offsets must be zero; otherwise the pack is skipped with
  `postdraw-live-resources=ia-mismatch`.

## Evidence

Build: `2026-12-10T04:30:33Z 7d4c2332ea9f` (clean Release build).
Game: 20 Minutes Till Dawn, `DrawIndexed`, draw index 1, 1920x1080,
`R8G8B8A8_UNORM` (DXGI 28). The shader pair is the external
`dxbc-spirv`-translated Unity pair.

Environment:

```text
VULTRA_LIVE_RENDER=1
VULTRA_LIVE_RENDER_SHARED=0
VULTRA_LIVE_RENDER_POSTDRAW=1
VULTRA_LIVE_RENDER_LIVE_BEFORE=1
VULTRA_LIVE_RENDER_LIVE_RESOURCES=1
VULTRA_LIVE_RENDER_VALIDATION=1
VULTRA_LIVE_RENDER_EXTERNAL=1
VULTRA_DRAW_REPLACE_INDEX=1
```

Positive markers:

```text
postdraw-live-resources=prepared
postdraw-live-before=applied
postdraw-live-resources=applied
postdraw-prepared
postdraw-flag=1
postdraw-captured
postdraw-applied
```

The captured target is byte-identical to the existing reference:

```text
capture_size=8294400
reference_size=8294400
capture_sha256=17705F08385870D0BF6B251476E2948A08BE0223559858B43ECECE2BC93ED020
reference_sha256=17705F08385870D0BF6B251476E2948A08BE0223559858B43ECECE2BC93ED020
exact_match=True
mismatched_bytes=0
vulkan_errors=0
```

### Differential control

`VULTRA_LIVE_RENDER_LIVE_RESOURCES_POISON=1` flips the high byte of the first
index used by the capture during the pack. The run logs
`postdraw-live-resources=poison`, `postdraw-live-resources=prepared`,
`postdraw-live-resources=applied`, `postdraw-flag=0` and
`postdraw-applied`; the target still matches the reference because the flag=0
D3D11 replacement discards and leaves the real game draw intact. This proves the
packed live index bytes feed the replay and that a mismatch is contained. It
does not by itself prove the bytes came from the live buffer rather than the
captured host vector; that part remains code inspection plus the exact positive
match. Log: `ingame-postdraw-live-resources-poison.txt`; per-run hashes:
`poison-target-hash.txt`.

### ABI 5 regression

With `VULTRA_LIVE_RENDER_LIVE_RESOURCES=0`, the same build logs
`postdraw-live-before=applied`, `postdraw-prepared`, `postdraw-flag=1`,
`postdraw-captured` and `postdraw-applied`; the target matches exactly and the
helper log has no ERROR/VUID lines. Log:
`ingame-postdraw-abi5-regression.txt`; helper log: `ingame-vulkan-abi5-log.txt`;
per-run hashes: `abi5-target-hash.txt`.

## Cost and evidence limits

- The pack path creates a temporary raw-view buffer, SRV/UAV, shared texture,
  constant buffer and compute shader per prepared draw, and compiles the pack
  shader with `D3DCompile` each time. It then performs a full D3D11 queue wait
  (event query, `Flush`, up to 5 s of `Sleep(1)` polling) and a synchronous
  helper call that creates a fresh Vulkan instance/device/pipeline and waits on
  a fence. There is no precompiled/cached pack shader, no persistent GPU
  resource cache and no performance measurement.
- `cleanup_check=ok` in `target-hash.txt` comes from
  `scripts/verify-cleanup.ps1`, which checks staged proxy files, running
  game/test processes, tracked DXBC and temporary raw outputs. It is **not** a
  D3D11/Vulkan resource-leak or handle-leak measurement.
- One game, one `DrawIndexed`, one UNORM attachment, RTX 5060 only. sRGB and
  cross-vendor live-resource import are untested.
- The capture's disk read, host `vb.bin`/`ib.bin`/`vs_cb*.bin` vectors and the
  64-byte texture upload remain. The host-visible VB/IB/CB upload buffers are
  still allocated even though their `memcpy` is skipped.
- The imported image uses `initialLayout = UNDEFINED` at creation and a
  `GENERAL -> TRANSFER_SRC_OPTIMAL` first barrier; cross-vendor preservation is
  still unvalidated.
- The helper sets its bundle extent to `bundle_width * bundle_height`; it
  trusts the proxy for the packed byte count. The proxy's own 64-bit layout
  check is the production bound.
- There is no dedicated unit test for the CS class-instance, predication or
  IA-mismatch paths; they are inspection/evidence based. The H2 test covers the
  65,472-group allowed case and the 65,536-group rejection, the 20 MB case, an
  overflow-sized layout and an empty layout.
- The markers distinguish helper success from the GPU decision:
  `postdraw-live-resources=applied` means the helper call returned success, not
  that `postdraw-flag=1`. Only `postdraw-flag` (read under the capture test
  path) reports the GPU checksum decision.
- ABI 5 live-before is used when the ABI 6 bundle is unavailable, the ABI 6
  export is missing, or the live-resources option is off. An ABI 6 call failure
  fails closed; it does not retry ABI 5.
- No GPU resource-leak measurement, no positive automated ABI 6 harness test,
  and no automated capture of the in-game run exist. The unit suite now has 142
  tests and includes the layout boundary test and the ABI 6 export/version
  checks.
