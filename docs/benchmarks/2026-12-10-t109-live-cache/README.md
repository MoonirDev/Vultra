# T-109 / T-107b third increment: persistent pack resource cache

Status: experimental; re-review accepted experimental retention. The ABI 6
live VB/IB/CB pack keeps
its D3D11 resources in a process-persistent cache instead of creating them for
every prepared draw.

## What is cached

`LivePackResources()` owns one `LivePackCacheEntry` for the process lifetime
(the cache is intentionally retained with `new`; it is not torn down by a static
destructor while the game/D3D runtime is exiting):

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

The returned `LiveResourceBundle` is an **owning** snapshot: the texture and
resource are `AddRef`'d and the NT handle is duplicated. The caller's
`Release()` closes the duplicate and releases those references, so a later cache
eviction cannot invalidate the bundle while the helper uses it. The cache keeps
its own references and handle.

The cache is process-persistent, not multi-frame-verified: the replacement
matcher still fires once per process because `DrawOrdinal()` is not reset per
frame. A test-only self-test packs the same live state twice in one prepare so
the second call must exercise the cache-hit path with real D3D11 resources. It
also simulates the helper's keyed-mutex handshake (acquire 1 / release 0)
between the packs, so the hit uses the normal producer acquire-0/release-1
protocol before the real helper call.

## Failure handling

- Packing is gated on the exact ABI 6 conditions, including
  `VULTRA_LIVE_RENDER_LIVE_BEFORE=1` and a valid before handle. If live-before
  is off or the before copy/handle fails, the run logs
  `postdraw-live-resources=live-before-unavailable` and does not pack.
- An acquire timeout, release failure, queue-wait failure, or a failed ABI 6
  helper call invalidates the size-dependent cache objects
  (`postdraw-live-resources=invalidated`). The next prepare creates a fresh
  texture/handle instead of inheriting a key-1 state and stalling.
- A skipped/ABI-5 path after a successful pack also invalidates the bundle.

## Evidence

Build: `2026-12-10T05:27:08Z 869a061eefa6` (clean Release build).

### Draw 1, cache self-test

Environment adds:

```text
VULTRA_LIVE_RENDER_LIVE_RESOURCES_CACHE_SELFTEST=1
```

Markers:

```text
postdraw-live-resources=cache-miss
postdraw-live-resources-cache hits=0 misses=1
postdraw-live-resources=selftest-key-handoff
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

### Draw 1, cache-hit refresh control

Adding `VULTRA_LIVE_RENDER_LIVE_RESOURCES_CACHE_SELFTEST_POISON_SECOND=1`
poisons only the second (cache-hit) pack. The run still logs the miss/hit,
`selftest-key-handoff`, `selftest` and `selftest-poison-second`, but the helper
now reports `postdraw-flag=0`; the target remains the reference because the
post-draw pass discards. If the hit path skipped the copies/dispatch, the first
pack's unpoisoned texture would remain and the flag would stay 1. This control
therefore proves the hit path refreshes the cached texture contents.

### Draw 1, normal cache path

Without the self-test, the run logs `cache-miss`, `hits=0 misses=1`,
`prepared`, `live-before=applied`, `live-resources=applied`, `flag=1`, and the
target matches exactly.

### Draw 1, helper failure invalidation

With a missing external shader directory, the pack runs, the helper fails before
its Vulkan submit, and the proxy logs:

```text
postdraw-live-resources=cache-miss
postdraw-live-resources=prepared
postdraw-live-resources=failed
postdraw-live-resources=invalidated
postdraw-prepare-failed
postdraw-error=shader manifest was not created
```

The real draw is left intact (no post-draw capture target is written in this
failure case). This exercises the H1 recovery path.

### Draw 1, live-before disabled

With `VULTRA_LIVE_RENDER_LIVE_RESOURCES=1` but
`VULTRA_LIVE_RENDER_LIVE_BEFORE=0`, the run logs
`postdraw-live-resources=live-before-unavailable`, no cache markers, and the
ABI 4 path still applies (`postdraw-flag=1`, exact target). This is the gating
fix for the key-1 leftover case.

### Draw 4, cache self-test

Using the `vultra-20mtd-draw4` capture and `VULTRA_DRAW_REPLACE_INDEX=4`, the
run logs the same cache miss/hit/self-test sequence, `flag=1`, and the target
matches exactly. Draw 4's `rtv_before.bin` and `rtv_after.bin` are identical
(`17705F08...3ED020`), so this is a second draw ordinal/argument set and cache
reuse check, **not** a second visible draw or a second game. Because the
expected output equals the pre-existing image, draw 4 cannot independently
prove the packed VB/IB/CB content was consumed; that remains draw 1 plus the
poison control.

### Tests

`vultra_tests.exe`: 142 tests, 0 failures. CTest: 3/3. `verify-cleanup.ps1`:
clean (staged proxies/processes/temp outputs only; it is not a GPU handle-leak
measurement).

## Second-game blocker

The live ABI 6 wrapper accepts only the captured 20MTD Unity VS/PS pair. The
proxy's postdraw path also requires a single-sample R8G8B8A8 RTV. The available
second-game captures do not fit that path:

- Aperture Desk Job draw 10 uses a 4x MSAA `R8G8B8A8_UNORM_SRGB` RTV and a
  separate specialized replay/shader pair; it needs both a new specialized live
  wrapper and MSAA resolve support.
- Lethal Company fails the pinned 20MTD shader pair before BC3/mips matters; the
  generic replay also does not support that texture chain.
- The other captured games/draws have no approved translated shader pair for
  this live path.

The current path fails closed for unsupported shader pairs/RTVs and leaves the
real draw intact. A second game remains a new specialized live wrapper task,
not a capture-only task.

## Limitations

- The helper still creates a Vulkan instance/device/pipeline and uploads the
  64-byte texture per call; the cache covers the D3D11 pack objects only.
- The cache has one size-dependent entry and assumes the immediate-context draw
  hook is serialized. The owning bundle prevents lifetime invalidation if an
  eviction occurs, but concurrent producers would still contend on the keyed
  mutex; no multi-thread test exists.
- The cache is not exercised across frames, only by the same-prepare self-test.
  Repeated Vulkan imports of the same NT handle and layout/device eviction are
  code-inspected only.
- Draw 4 is argument/ordinal coverage only; its RTV is unchanged.
- One game, one shader pair, one UNORM target, RTX 5060 only. sRGB/cross-vendor
  live import remains untested.
- The 64-byte texture upload, disk read/host vectors and host-visible upload
  buffers remain.
- No performance measurement, GPU handle-leak measurement or D3D11 debug-layer
  check. The cache is intentionally process-lifetime retained, so teardown is
  not tested.
