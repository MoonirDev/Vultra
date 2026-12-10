# T-109 / T-107b third increment: persistent pack resource cache

Status: experimental. The ABI 6 live VB/IB/CB pack now keeps its D3D11
resources in a process-persistent cache instead of creating them for every
prepared draw.

## What is cached

`LivePackResources()` owns one `LivePackCacheEntry` per process:

- the compiled pack compute shader and its 16-byte constant buffer;
- the raw-view staging buffer and its `BUFFEREX` SRV;
- the shared `R8_UINT` texture, its UAV, keyed mutex, `IDXGIResource1` and NT
  shared handle.

The shader and constant buffer are created once per D3D11 device. The
size-dependent objects are reused while the layout's width, height and packed
size match; a layout change releases and recreates only those objects. The
per-call work that remains is the keyed-mutex acquire/release, the live
buffer-to-buffer copies, the compute dispatch, the D3D11 queue wait, the
compute-state/predication save and restore, and the helper's Vulkan call.

The cache is process-persistent, not multi-frame-verified: the replacement
matcher still fires once per process because `DrawOrdinal()` is not reset per
frame. A test-only self-test packs the same live state twice in one prepare so
the second call must exercise the cache-hit path with real D3D11 resources. It
also simulates the helper's keyed-mutex handshake (acquire 1 / release 0)
between the packs, so the hit uses the normal producer acquire-0/release-1
protocol before the real helper call.

## Evidence

Build: `2026-12-10T05:00:28Z 9589ab457602` (clean Release build).

### Draw 1, cache self-test

Environment adds:

```text
VULTRA_LIVE_RENDER_LIVE_RESOURCES_CACHE_SELFTEST=1
```

Markers:

```text
postdraw-live-resources=cache-miss
postdraw-live-resources-cache hits=0 misses=1
postdraw-live-resources=cache-hit
postdraw-live-resources-cache hits=1 misses=1
postdraw-live-resources=selftest
postdraw-live-resources=prepared
postdraw-live-before=applied
postdraw-live-resources=applied
postdraw-prepared
postdraw-flag=1
postdraw-applied
```

The target is exactly `rtv_after.bin` (`17705F08...3ED020`), the helper
validation log has no ERROR/VUID lines, and the run logs both the cache miss
and hit.

### Draw 1, normal cache path

Without the self-test, the run logs `cache-miss`, `hits=0 misses=1`,
`prepared`, `live-before=applied`, `live-resources=applied`, `flag=1`, and the
target matches exactly.

### Draw 4, cache self-test

Using the `vultra-20mtd-draw4` capture and `VULTRA_DRAW_REPLACE_INDEX=4`, the
run logs the same cache miss/hit/self-test sequence, `flag=1`, and the target
matches exactly. Draw 4's `rtv_before.bin` and `rtv_after.bin` are identical
(`17705F08...3ED020`), so this is a second draw ordinal/argument set and cache
reuse check, **not** a second visible draw or a second game.

### Tests

`vultra_tests.exe`: 142 tests, 0 failures. CTest: 3/3. `verify-cleanup.ps1`:
clean (staged proxies/processes/temp outputs only; it is not a GPU handle-leak
measurement).

## Second-game blocker

The live ABI 6 wrapper accepts only the captured 20MTD Unity VS/PS pair and the
proxy's postdraw path requires a single-sample R8G8B8A8 RTV. The available
second-game captures do not fit that path:

- Aperture Desk Job draw 10 uses a 4x MSAA `R8G8B8A8_UNORM_SRGB` RTV and a
  separate specialized replay/shader pair; the proxy rejects the MSAA RTV and
  the live wrapper would reject the shader pair.
- Lethal Company uses BC3/mips that the generic replay path does not support.
- The other captured games/draws have no approved translated shader pair for
  this live path.

A second game therefore needs a new specialized live wrapper or MSAA resolve
support, not just a capture. The current path fails closed for unsupported
shader pairs/RTVs and leaves the real draw intact.

## Limitations

- The helper still creates a Vulkan instance/device/pipeline and uploads the
  64-byte texture per call; the cache covers the D3D11 pack objects only.
- The cache has one size-dependent entry and assumes the immediate-context draw
  hook is serialized; a layout change evicts the previous texture. It is not a
  general multi-size or multi-threaded cache.
- The cache is not exercised across frames, only by the same-prepare self-test.
- Draw 4 is argument/ordinal coverage only; its RTV is unchanged.
- One game, one shader pair, one UNORM target, RTX 5060 only. sRGB/cross-vendor
  live import remains untested.
- The 64-byte texture upload, disk read/host vectors and host-visible upload
  buffers remain.
- No performance measurement, GPU handle-leak measurement or D3D11 debug-layer
  check.
