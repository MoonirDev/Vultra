# T-109 / T-107b second increment: live VB/IB/CB resource bundle

Status: experimental. ABI 6 adds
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
the dispatch. The helper imports the texture as `VK_FORMAT_R8_UINT` with an
`UNDEFINED` initial layout, acquires key 1 / releases 0, copies the image into a
device-local `VkBuffer` with `vkCmdCopyImageToBuffer`, and binds that buffer for
the draw at the supplied byte offsets:

- vertex buffer 0 at `vb_offset`;
- index buffer at `ib_offset`, type `UINT16`;
- uniform buffers 0-2 at `cb0_offset`/`cb1_offset`/`cb2_offset`, with ranges
  capped to the captured CB sizes.

When this succeeds the helper skips the host `memcpy` of the captured VB, IB and
CB bytes. The pre-draw RTV host upload is also skipped because ABI 6 requires the
ABI 5 live-before path.

The earlier single shared-buffer bundle was rejected by
`ID3D11Device::CreateBuffer` with `E_INVALIDARG` (`0x80070057`) on the RTX 5060,
so no shared-buffer ABI was shipped. The texture-backed route above replaces
that attempt. A direct buffer-to-texture `CopySubresourceRegion` was also tried
and produced an all-zero texture; Microsoft documents that the source and
destination must be the same resource type, so the compute packing step is
required.

## Evidence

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

Build: `2026-12-10T03:44:11Z 51ac11cbe638` (clean Release build).
Game: 20 Minutes Till Dawn, `DrawIndexed`, draw index 1, 1920x1080,
`R8G8B8A8_UNORM` (DXGI 28). The shader pair is the external
`dxbc-spirv`-translated Unity pair.

Markers:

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

The helper validation log is `ingame-vulkan-log.txt`; it contains no ERROR or
VUID lines. Denorm warnings are expected on this NVIDIA adapter.

The same build also passes the ABI 5 regression with
`VULTRA_LIVE_RENDER_LIVE_RESOURCES=0`:
`postdraw-live-before=applied`, `postdraw-flag=1`, exact target.

## Limitations

- One game, one `DrawIndexed`, one UNORM attachment, RTX 5060 only. sRGB and
  cross-vendor live-resource import are untested.
- The shared texture is recreated per postdraw preparation, including the
  temporary raw-view buffer, SRV/UAV, compute shader and constant buffer. There
  is no persistent GPU resource cache and no measured performance result.
- The capture's disk read, host `vb.bin`/`ib.bin`/`vs_cb*.bin` vectors and the
  64-byte texture upload remain. Only the VB/IB/CB host uploads are skipped on
  this path.
- The imported image uses `UNDEFINED`; the first layout transition may discard
  contents under the Vulkan specification. It happens to preserve the packed
  bytes on the tested NVIDIA driver. Cross-vendor content preservation is
  unvalidated.
- The compute packing path is not checked by the D3D11 debug layer because the
  game device is created without it. Correctness is demonstrated by the exact
  target and the GPU flag, not by a D3D11 validation log.
- No positive automated ABI 6 harness test or negative control exists yet; the
  in-game run is the only ABI 6 evidence. The unit suite checks the ABI 6
  export/version and null-argument rejection.
- An ABI 6 call failure logs `postdraw-live-resources=failed` and fails closed;
  it does not retry ABI 5. ABI 5 live-before is used only when the ABI 6 bundle
  is unavailable (for example, `VULTRA_LIVE_RENDER_LIVE_RESOURCES=0`).
- The default path is still the pre-draw 16-byte checksum gate. Post-draw
  remains opt-in (ADR-061).
