# T-107 zero-readback analysis

Date: 2026-12-07
Status: T-107a first increment implemented experimentally as T-108. T-107b first
increment implemented experimentally as T-109: the pre-draw RTV is now supplied
as a GPU-shared texture and copied GPU-to-GPU, skipping the 8 MB `rtv_before`
host upload. T-107b second increment adds ABI 6
`VultraLiveRenderSharedFlaggedLiveResources`: with
`VULTRA_LIVE_RENDER_LIVE_RESOURCES=1` the proxy reads the live IA VB/IB and VS
CB0-2, compute-packs them into a shared R8_UINT texture, and the helper copies
them into one device buffer and binds it at offsets, skipping the captured
VB/IB/CB host uploads. The pre-draw checksum gate remains the default, so the
16-byte readback is still present on that path. The 64-byte texture upload, disk
read/host vectors and persistent GPU residency remain. T-105/T-106 remain
accepted experimental.

## Current path

The ABI-3 shared path:

1. Uploads captured VB/IB/UBOs/texture/RTV-before from host-visible buffers.
2. Renders the captured draw to an internal VkImage.
3. Copies the image to a device-local buffer and runs `image_checksum.comp`.
4. Copies 16 checksum bytes to a host-visible buffer and maps them.
5. The proxy compares the checksum with `rtv_after.bin`, then copies the shared
   texture to the game RTV and skips the real D3D11 draw, or falls back to the
   CPU live path / real draw.

Only step 4 is a GPU->CPU readback. Steps 1 and 5 are CPU->GPU/GPU->GPU traffic.

## Why the 16-byte readback cannot be removed in isolation

The draw hook currently decides **before** the real draw whether to skip it. To
remove the checksum readback while preserving an exact **real-draw** fallback,
the Vultra output must be applied **after** the game has already drawn, because
the mismatch decision cannot reach the CPU. The viable design is:

1. Always let the real D3D11 draw run.
2. Vulkan renders the captured draw into a shared color texture and writes a
   1-bit pass/fail flag into a separate 1x1 shared texture (R8_UINT), comparing
   the GPU reduction with the expected checksum using push constants.
3. After the real draw, the proxy runs a small D3D11 fullscreen pixel shader that
   reads the flag and the shared color texture. If the flag is 1 it overwrites
   the game RTV; if 0 it discards, leaving the real draw intact.

This needs a new ABI (two shared handles), a Vulkan flag-write pass, a D3D11
shader/pipeline created in the proxy, and keyed-mutex handling for both
textures. It doubles the draw work (real draw + Vulkan) but gives exact fallback
with no readback. This is a behavior change from the current skip-before-draw
replacement and should be approved before implementation.

A cheaper alternative is to pre-copy the game RTV into the shared texture and
have Vulkan overwrite it only on a checksum match. On mismatch the proxy would
copy the pre-draw content back, so the draw is omitted but the target is not
corrupted. That is **not** a real-draw fallback and can visibly drop the draw.

## Why captured-resource host uploads remained before ABI 6

The capture is a disk snapshot. The helper has no live GPU copy of the game's
VB/IB/UBOs/texture, so the first use must transfer those bytes CPU->GPU. A
persistent helper cache can avoid **repeated** uploads for the same capture, but
not the first one. Removing captured-resource uploads entirely requires live
GPU resource capture/shared game resources (T-095/T-101 follow-on), which is a
different feature and does not follow from zero-readback.

ABI 6 now shares the live VB/IB/VS-CB bytes through a compute-packed shared
texture (T-109 second increment), so those host uploads are skipped on the
opt-in live-resources path. Imported D3D11 source images use
`VK_IMAGE_LAYOUT_GENERAL` as the first old layout (the external implied layout)
while creation keeps `UNDEFINED`; the pack layout is bounded in 64-bit. A
process-persistent D3D11 pack cache (T-109 third increment) now reuses the
shader, params, raw-view buffer/SRV and shared texture/handle while the layout
matches, exercised by a same-prepare cache self-test and a poison-second
refresh control. Packing is gated on live-before; ABI 6 helper/acquire/queue
failures invalidate the cache, and the returned bundle owns AddRef'd
texture/resource plus a duplicated handle. Replacement matching now uses a
per-frame ordinal reset at Present (named event shared by the D3D11/DXGI
proxies). The exact captured 20MTD argument tuple is one-time; the Unity shader
pair recurs at frame ordinal 0 in later segments with advancing arguments, and
the invariant recurring draw is the depth-background pair. A test-only live
depth preflight shows direct D3D11 NT-handle depth sharing fails (`E_INVALIDARG`)
but legacy KMT depth sharing works: the helper imports/binds it, transitions it
from `GENERAL` and copies both depth/stencil aspects into an internal attachment
image (validation enabled; content/checksum and depth-attachment use unproven) on
one RTX 5060/NVIDIA run; the legacy route is not strictly runtime-validated and
has no AMD/Intel/WARP coverage. ABI 7 `VultraLiveRenderSharedFlaggedLiveDepth`
now renders the recurring depth draw from shared color/before/flag plus the KMT
depth, reusing captured invariant BC3/3VB/IB/4CB data, and gates the existing
post-draw overwrite on the GPU flag; the clean-build in-game run applied 8/8
reached depth draws with `flag=1` and 0 validation errors, and a wrong-checksum
control reached 7 draws with 7 `flag=0`/`postdraw-flag=0` and 0 `flag=1`, so the
shader discarded the overwrite. ABI 8 adds the live 3-VB/IB/4-CB bundle and a
cross-frame depth cache; the default captured path passes 8/8 with 7 cache
hits/1 miss, while the opt-in live bundle packs 8/8 (7 pack hits/1 miss) but
yields flag=0 because live CB0/CB2 differ from the capture, so the captured
reference checksum is stale and the overwrite is correctly refused. It is still a
post-draw overwrite (the real draw runs), not a skipped draw;
the cross-frame depth cache and the opt-in live 3VB/4CB bundle are now
exercised (default 8/8 flag=1 with 7 cache hits; live bundle 8/8 prepared,
flag=0 because CB0/CB2 differ). The helper still creates a Vulkan
instance/device/pipeline per call; the
64-byte texture upload and the disk read/host vectors still exist.

"Zero-readback" normally means no GPU->CPU readback, not no CPU->GPU upload.
If the requirement is literally no CPU->GPU transfer either, the remaining
64-byte texture upload and any fallback path still violate it.

## Options

- **A. Zero-readback, exact fallback, uploads allowed (recommended).** Implement
  the post-draw conditional overwrite (new ABI, 1x1 flag, D3D11 conditional
  blit). Keeps exact real-draw fallback and removes the 16-byte readback. Captured
  resources are still uploaded once per capture.
- **B. Keep the current 16-byte gate until live GPU resources exist.** Do not
  change fallback semantics; revisit after live state capture/shared resources.
- **C. Zero-readback with pre-draw preservation.** No real draw on mismatch; the
  frame keeps pre-draw content. Simpler, but not an exact fallback.

## Recommendation

Split the work:

- **T-107a:** post-draw conditional overwrite, remove the 16-byte readback,
  keep exact real-draw fallback and captured-resource uploads.
- **T-107b:** live GPU resource residency/cache to remove repeated (and
  ultimately first-use) host uploads, dependent on live capture/shared resources.

Do not claim literal zero-readback until both are done.
