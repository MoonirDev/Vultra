# T-109 seventh increment: ABI 8 live depth bundle and cross-frame depth cache

Status: experimental. The live 3-VB/IB/4-CB bundle and the cross-frame shared
depth texture/handle are implemented. The accepted ABI 7 captured-geometry path
remains the default; the ABI 8 live bundle is opt-in because the captured
reference checksum is stale for the live frame (see below).

## What changed

- ABI 8 `VultraLiveRenderSharedFlaggedLiveDepthResourcesStrided` imports a
  shared `R8_UINT` bundle plus color/before/flag and the legacy KMT depth. The
  helper copies the bundle into one device buffer and binds three vertex streams
  at `bundle.vb_offset[]`, the index buffer at `bundle.ib_offset`, and four VS
  CBs at `bundle.cb_offset[]`. The `...Strided` name is a signature check: a
  stale ABI 8 DLL without it fails to resolve and the proxy falls back to ABI 7.
- The proxy packs the live IA VB0-2, IB and VS CB0-3 with
  `PackLiveDepthResourcesIntoSharedTexture` (3-VB/IB/4-CB layout) and keeps the
  packed texture/UAV/params/SRV in a separate process-persistent cache. It
  reads: `vb0=48/12/0 vb1=32/8/0 vb2=20/0/0 ib=57/12/0
  cb=48/176/368/32` for this draw.
- `CreateSharedDepthTarget` now keeps the legacy `D3D11_RESOURCE_MISC_SHARED`
  depth texture and its borrowed KMT handle in a process-persistent cache. Each
  frame copies the live depth into the cached texture; no keyed mutex is used.
- Opt-in: `VULTRA_LIVE_RENDER_LIVE_DEPTH_RESOURCES=1`. Without it the proxy uses
  the accepted ABI 7 captured-geometry path. ABI 8 bumps the proxy cap and the
  stale/bad-ABI fixtures; the live-shared harness accepts ABI 3-8.

## Evidence

Build: `2026-12-10T10:27:21Z ba946c1c5f5d` (clean Release build).

Environment (both runs):

```text
VULTRA_LIVE_RENDER=1
VULTRA_LIVE_RENDER_POSTDRAW=1
VULTRA_LIVE_RENDER_LIVE_BEFORE=1
VULTRA_LIVE_RENDER_LIVE_RESOURCES=1
VULTRA_LIVE_RENDER_LIVE_DEPTH_PREFLIGHT=1
VULTRA_LIVE_RENDER_VALIDATION=1
VULTRA_LIVE_RENDER_EXTERNAL=1
VULTRA_LIVE_RENDERER=<vultra_live_render.dll>
VULTRA_DRAW_REPLACE_DIR=<20MTD draw-2 depth capture>
VULTRA_DRAW_REPLACE_INDEX=1
```

The live-bundle run additionally sets
`VULTRA_LIVE_RENDER_LIVE_DEPTH_RESOURCES=1`; the default run leaves it unset.
The helper log records `live depth validation enabled=1 messenger=1` for each
render, so the 0-error claim is pinned to an active messenger.

### Default ABI 7 path plus depth cache

`VULTRA_LIVE_RENDER_LIVE_RESOURCES=1` (Unity bundle), depth bundle opt-in **off**:

```text
frames captured:        11
depth draws reached:     8
applied flag=1:          8
flag=0:                  0
depth cache hits/misses: 7 / 1
Vulkan validation:       0 errors (8 enabled+messenger lines)
```

The cross-frame depth cache works and the accepted captured path matches the
captured four-word GPU checksum (not byte-exact pixels or the final RTV). The
bench JSON reports `exit_code=1` with `capture_end_reason=frame-threshold`; that
is the harness terminating the game, not a helper failure.

### Opt-in ABI 8 live bundle

`VULTRA_LIVE_RENDER_LIVE_DEPTH_RESOURCES=1`:

```text
frames captured:        11
depth draws reached:     8
resources prepared:      8
pack cache hits/misses:  7 / 1
applied flag=0:          8
flag=1:                  0
depth cache hits:        7
Vulkan validation:       0 errors (8 enabled+messenger lines)
```

The live bundle is packed and bound without validation errors, but every frame
is rejected by the flag. A test-only one-shot buffer dump compared the live
bytes with the capture:

| stream | live size | captured size | identical |
|---|---:|---:|---|
| vb0 | 48 | 48 | yes |
| vb1 | 32 | 32 | yes |
| vb2 | 20 | 20 | yes |
| ib | 12 | 12 | yes |
| cb0 | 48 | 48 | **no** |
| cb1 | 176 | 176 | yes |
| cb2 | 368 | 368 | **no** |
| cb3 | 32 | 32 | yes |

Raw SHA-256 evidence is in `live-vs-capture.txt`; it is reproducible by setting
`VULTRA_LIVE_RENDER_DEPTH_DUMP=1` for one live-bundle run and comparing
`%TEMP%\vultra-depth-live\*.bin` with `%TEMP%\vultra-20mtd-draw2-depth3`
(`vb*.bin`, `ib.bin`, `vs_cb*.bin`). The dump is test-only and one-shot.

The live CB0/CB2 values (camera/transform state) differ from the captured
frame. The captured `rtv_after` checksum is therefore stale for the live frame,
and `flag=0` is the correct result: the helper must not overwrite the live RTV
with a frame built from a different reference. The default ABI 7 path instead
replays the captured frame and matches the captured checksum; that is why it
reports `flag=1`, but it is not a live-data replacement.

## What remains

- A live reference gate: run the real draw, copy its RTV to a shared reference,
  have the helper compare its live-bundle render to that reference on the GPU,
  and use that flag to gate the overwrite. Then the ABI 8 bundle can be the
  default instead of the captured replay.
- The live bundle path still needs a positive flag=1 run, a second game, and
  cross-vendor coverage.
- The helper still creates a Vulkan instance/device/pipeline per call; the
  depth/pack caches are D3D11-side only. The depth-cache mutex covers the copy
  and queue wait, not the helper's later use; the live path is currently one
  immediate context/swapchain, and an ABI 8 helper failure skips the overwrite
  for that frame rather than retrying ABI 7 in the same frame.
- No GPU handle-leak measurement; the caches are process-lifetime retained.

## Tests

`vultra_tests.exe`: 144 tests, 0 failures. CTest: 3/3. The ABI test expects
version 8, checks both depth exports and their null-argument rejection; the
bad-ABI fixture returns 9. `verify-cleanup.ps1`: clean (staged
proxies/processes/temp outputs only; not a GPU handle-leak measurement).
