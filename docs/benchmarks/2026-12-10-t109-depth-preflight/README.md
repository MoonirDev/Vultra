# T-109 / T-107b fifth increment: live depth-target capability preflight

Status: historical preflight. The specialized depth-background renderer has since
been wired experimentally (ABI 7, see
`docs/benchmarks/2026-12-10-t109-depth-live/`); this note records the earlier
capability slice and per-frame matching on the recurring depth draw.

## Why this slice exists

The recurring steady-state 20MTD draw is the depth-background pair
(`vs=0x9d5a11256c26965a`, `ps=0xd8e97a3256713781`) with three vertex streams,
four VS constant buffers, a D32_FLOAT_S8X24 depth target and a BC3 texture. The
direct D3D11 NT-handle route for the depth target failed on the tested adapter:

```text
CreateTexture2D(D32_FLOAT_S8X24, SHARED_NTHANDLE[|KEYEDMUTEX]) ->
E_INVALIDARG (0x80070057)
```

That failed with typed and typeless formats, `BindFlags=0`, depth-stencil bind
flags, with and without the keyed mutex. The legacy shared path worked in this
run:

- `MiscFlags = D3D11_RESOURCE_MISC_SHARED`
- `IDXGIResource::GetSharedHandle()` (KMT handle, not an NT handle)
- no keyed mutex; the D3D11 queue wait orders the copy before the Vulkan import
- shared texture format is the source typeless format (19,
  `R32G8X24_TYPELESS`); the depth-stencil view is format 20
  (`D32_FLOAT_S8X24_UINT`)

Scope: this legacy route is not strictly runtime-validated by D3D11 (the
`SHARED_NTHANDLE` flag is required for that), and the only evidence is one
RTX 5060 / NVIDIA driver with Vulkan 1.4.357. It is not a general fallback
until AMD, Intel and WARP (or at least the other local GPUs) are tested.

The helper's test-only `VultraLiveRenderProbeDepthKmt` creates a Vulkan
instance/device on the matching adapter, queries
`VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_KMT_BIT`, imports the KMT handle
with `VK_FORMAT_D32_SFLOAT_S8_UINT` and `TRANSFER_SRC`, allocates/binds memory,
then transitions the imported image from the D3D11-implied `GENERAL` layout and
copies both the depth and stencil aspects into an internal
`DEPTH_STENCIL_ATTACHMENT` image. When `VULTRA_LIVE_RENDER_VALIDATION=1` the
probe requests validation and fails if the layer is not enabled or reports an
error.

## What the probe proves and does not prove

Proves, on one adapter/driver:

- the KMT handle passed from the legacy shared depth texture is accepted by
  `vkGetMemoryWin32HandlePropertiesKHR`;
- a `VK_FORMAT_D32_SFLOAT_S8_UINT` external image can be created with
  `D3D11_TEXTURE_KMT_BIT`, `TRANSFER_SRC`, one mip/one array/single-sample;
- memory can be allocated with the handle and bound to that image;
- the imported image can be transitioned from `GENERAL` and copied
  (`DEPTH|STENCIL`) into an internal attachment image, and the submit/wait
  completes with zero validation errors when validation is enabled.

Does not prove:

- the copied depth/stencil content matches the D3D11 source (no readback or
  checksum);
- use as a depth attachment for a draw, sampling, or combined D32S8 stencil
  behavior in the renderer;
- import on the helper's render device (the probe creates its own device);
- reverse synchronization for the next D3D11 write, or handle ownership across
  frames;
- D3D11-side copy correctness (the debug layer was off; `CopyResource` is void).

## Evidence

Build: `2026-12-10T08:06:32Z 6a5dc06778ac` (clean Release build).

Environment:

```text
VULTRA_LIVE_RENDER=1
VULTRA_LIVE_RENDER_SHARED=0
VULTRA_LIVE_RENDER_POSTDRAW=1
VULTRA_LIVE_RENDER_LIVE_BEFORE=1
VULTRA_LIVE_RENDER_LIVE_RESOURCES=1
VULTRA_LIVE_RENDER_LIVE_DEPTH_PREFLIGHT=1
VULTRA_LIVE_RENDER_VALIDATION=1
VULTRA_LIVE_RENDER_EXTERNAL=1
VULTRA_LIVE_RENDER_SHADER_DIR=<translated shader dir>
VULTRA_DXBC_SPIRV_BACKEND=<dxbc_compiler.exe>
VULTRA_LIVE_RENDERER=<vultra_live_render.dll>
VULTRA_DRAW_REPLACE_DIR=<20MTD draw-2 depth capture>
VULTRA_DRAW_REPLACE_INDEX=1
VULTRA_DRAW_CAPTURE=<proxy draw log>
VULTRA_LIVE_RENDER_LOG=<helper log>
```

The proxy log has 10 `postdraw-live-depth=prepared` lines (width 1920, height
1080, format 19), 9 observed `postdraw-live-depth=kmt-import-ok` lines and 9
`postdraw-error=live depth renderer not wired` lines. The 10th prepare's probe
outcome is unknown because the game process was killed after the capture
threshold. All 9 observed Vulkan KMT imports succeeded and there were no observed
create/import failures. Each of the 9 logged errors returned false, so the real
D3D11 depth draw ran and the frame was not replaced; that behavior is
code-inspected, not a visual or frame-capture comparison.

### Transition/copy increment

The probe was then extended to transition the imported image from `GENERAL` and
copy both depth/stencil aspects into an internal attachment image, with
validation requested through the same env flag. The later run reached 2
`postdraw-live-depth=prepared` and 2 `postdraw-live-depth=kmt-copy-ok` lines,
with 0 observed copy/create failures and 0 validation errors. Both observed
draws succeeded; the sample is 2 draws because the capture threshold ended
before more frames reached the depth draw. It still does not check copied
content or use the image as a depth attachment. Logs:
`ingame-depth-copy.txt`, `ingame-depth-copy-vulkan.log`. Build:
`2026-12-10T08:19:23Z e0c1d241a238` (clean Release build; 10 frames captured, 2
reached the depth draw before the threshold).

The depth pair was reached on later frames after the first segment's different
draw order; the ordinal detail relies on the prior per-frame evidence, because
this capture log lacks frame markers. It remains a capability preflight, not a
replacement.

The depth bundle layout (three VBs, IB, four CBs) is covered by
`live_depth_bundle_layout`; it computes the 256-byte-aligned offsets and the
same 64-bit size/dispatch limits as the single-stream layout. It is a helper for
the future ABI 7 renderer and is not used by this preflight.

## Cost, lifetime and synchronization limits

The preflight is test-only: per matched depth draw it creates a new shared
texture, copies about 16.6 MB (1920x1080 D32S8), waits up to 5000 ms on the
D3D11 queue and creates a fresh Vulkan instance/device in the probe. It does not
cache the depth target or its handle. The KMT handle is borrowed from the D3D11
texture and the texture is released after the probe; a wired renderer must keep
it alive (or own a duplicate resource) and design reverse synchronization
against the next D3D11 write. The legacy `SHARED` route cannot be combined with
`SHARED_KEYEDMUTEX`, so there is no keyed mutex.

## What remains

The ABI 7 renderer still needs to:

- import the KMT depth image on the helper's real device, transition/copy it into
  the internal D32S8 depth image (this probe proves the transition/copy on its
  own device), add a content/stencil check, and use it as the depth attachment;
- bind the live three-VB/IB/four-CB bundle at the computed offsets instead of
  host uploads;
- keep the captured BC3 texture chain for this slice;
- render the depth-background draw into the shared color/flag path and apply
  the post-draw overwrite;
- define handle lifetime and reverse synchronization (fence/double-buffer) and
  update the proxy ABI cap plus stale-DLL tests from 6 to 7.

Until that lands, cross-frame cache hits for the depth draw, repeated live
resource imports for its bundle and an exact depth-draw replacement remain
unexercised. The preflight itself is test-only, runs only for the depth shader
pair, returns false before the color/flag/before path, and fails closed.

## Tests

`vultra_tests.exe`: 144 tests, 0 failures (adds `live_depth_bundle_layout`,
including null-out, zero-size, 4-CB overflow and dispatch-limit boundaries).
CTest: 3/3. There is no automated positive test for `CreateSharedDepthTarget`,
`ProbeLiveDepthKmtImport` or the helper export; the 10-prepare evidence is
manual in-game evidence. `verify-cleanup.ps1`: clean (staged
proxies/processes/temp outputs only; not a GPU handle-leak measurement).
