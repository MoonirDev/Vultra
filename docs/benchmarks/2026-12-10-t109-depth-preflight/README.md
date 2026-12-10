# T-109 / T-107b fifth increment: live depth-target capability preflight

Status: experimental enabling slice. The specialized depth-background renderer
is not wired yet, but the live depth-target path and per-frame matching on the
recurring depth draw are now exercised.

## Why this slice exists

The recurring steady-state 20MTD draw is the depth-background pair
(`vs=0x9d5a11256c26965a`, `ps=0xd8e97a3256713781`) with three vertex streams,
four VS constant buffers, a D32_FLOAT_S8X24 depth target and a BC3 texture. The
direct D3D11 NT-handle route for the depth target failed:

```text
CreateTexture2D(D32_FLOAT_S8X24, SHARED_NTHANDLE[|KEYEDMUTEX]) ->
E_INVALIDARG (0x80070057)
```

That failed with typed and typeless formats, `BindFlags=0`, depth-stencil bind
flags, with and without the keyed mutex. The legacy shared path works:

- `MiscFlags = D3D11_RESOURCE_MISC_SHARED`
- `IDXGIResource::GetSharedHandle()` (KMT handle)
- no keyed mutex; the D3D11 queue wait orders the copy before the Vulkan import
- shared texture format is the source typeless format (19,
  `R32G8X24_TYPELESS`); the depth-stencil view is format 20
  (`D32_FLOAT_S8X24_UINT`)

The helper's test-only `VultraLiveRenderProbeDepthKmt` creates a Vulkan
instance/device on the matching adapter, queries
`VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_KMT_BIT`, imports the KMT handle
with `VK_FORMAT_D32_SFLOAT_S8_UINT` and `TRANSFER_SRC`, allocates/binds memory
and reports success. It does not render or read back.

## Evidence

Build: `2026-12-10T07:37:15Z d678c46e098f` (clean Release build).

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
1080, format 19) and 9 observed `postdraw-live-depth=kmt-import-ok` lines; the
last probe line is absent because the game process was killed after the capture
threshold. Every observed Vulkan KMT import succeeded. Each prepare then logged
`postdraw-error=live depth renderer not wired` and returned false, so the real
D3D11 depth draw ran and the frame was not replaced.

This also shows per-frame matching reaching the recurring depth draw: the depth
pair matched at frame ordinal 1 in the later frames, after the first segment's
different draw order. It remains a capability preflight, not a replacement.

The depth bundle layout (three VBs, IB, four CBs) is covered by
`live_depth_bundle_layout`; it computes the 256-byte-aligned offsets and the
same 64-bit size/dispatch limits as the single-stream layout.

## What remains

The ABI 7 renderer still needs to:

- import the KMT depth image and copy it into the internal D32 depth image;
- bind the live three-VB/IB/four-CB bundle at the computed offsets instead of
  host uploads;
- keep the captured BC3 texture chain for this slice;
- render the depth-background draw into the shared color/flag path and apply
  the post-draw overwrite.

Until that lands, cross-frame cache hits for the depth draw, repeated live
resource imports for its bundle and an exact depth-draw replacement remain
unexercised. The preflight itself is test-only and fails closed.

## Tests

`vultra_tests.exe`: 144 tests, 0 failures (adds `live_depth_bundle_layout`).
CTest: 3/3. `verify-cleanup.ps1`: clean (staged proxies/processes/temp outputs
only; not a GPU handle-leak measurement).
