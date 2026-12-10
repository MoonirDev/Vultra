# Agent 10 review: T-109 third increment (persistent D3D11 pack cache)

Date: 2026-12-10
Reviewer: Agent 10 (independent Security/Compatibility/Review subagent)
Scope: commits `9589ab4` (cache), `8ff557c` (self-test key handshake),
`34680c8` (docs), `97803cd` (pinned evidence); HEAD is `97803cd`.
`git diff --stat 34680c8..HEAD -- src tests shaders CMakeLists.txt` is empty,
so the archived evidence build `34680c855784` is the HEAD source.

Verdict: **request fixes**. The same-prepare cache-hit claim is accepted as
evidence, but H1 is a new stateful failure mode introduced by persistence and
must be fixed before the cache is treated as a cross-frame retention feature.
M1 and M2 should be fixed before repeated prepares are enabled.
Findings: 0 Critical, 1 High, 3 Medium, 7 Low.

## What the increment does

`LivePackResources()` owns one `LivePackCacheEntry` per process
(`src/translate/device_wrapper.hpp:4414-4425`). The entry owns the compute
shader, parameter buffer, raw-view staging buffer/SRV, and the shared
`R8_UINT` texture/UAV/keyed mutex/`IDXGIResource1`/NT handle
(`:4348-4412`). A pack reuses the size-dependent objects when
`width`, `height` and `packed_size` match (`:4492-4494`), otherwise it
releases and recreates them (`:4495-4574`). A device change releases the whole
entry and re-adds the new device (`:4457-4461`). The returned
`LiveResourceBundle` is borrowed (`owns_resources = false` at `:4711`), so the
caller's `live_bundle.Release()` is a no-op (`:4326-4341`, `:5188`).

The self-test packs the same live state twice in one prepare. The first pack
acquires key 0 and releases key 1; a D3D11 fake consumer acquires 1 and
releases 0 (`:5083-5097`); the second pack acquires 0 and releases 1
(`:5098-5105`); the real Vulkan helper acquires 1 and releases 0
(`src/translate/shader_probe.cpp:4905-4927`). The archived draw 1 and draw 4
runs log `cache-miss`, `cache-hit`, `hits=1 misses=1`, `selftest`, `prepared`,
`flag=1` and an exact target.

## Findings

### Critical

None. No double-release, use-after-free or corruption was found on the normal
paths. The path is opt-in, the helper gate fails closed, and the D3D and Vulkan
sides both use the same keyed-mutex key convention.

### High

#### H1 - A skipped or failed ABI 6 consumption leaves the cached keyed mutex at key 1; every later cache hit blocks for 5 s and fails

The pack publishes the texture with `ReleaseSync(1)`
(`device_wrapper.hpp:4684-4689`). Apart from the test-only fake consumer, the
only consumer is the ABI 6 helper call, and that call is conditional on
`live_resources_ready && live_before_requested
&& before_handle != nullptr && abi_version >= 6 &&
shared_flagged_live_resources != nullptr` (`:5132-5144`). The cache is
reachable in every one of these non-consumption cases:

- `VULTRA_LIVE_RENDER_LIVE_RESOURCES=1` with `LIVE_BEFORE=0`: the pack gate at
  `:5029-5037` checks only the ABI 6 export and the live-resources flag, so the
  pack still runs; the ABI 6 branch is skipped and ABI 5/ABI 4 runs instead
  (`:5151-5171`). The key remains 1.
- `LIVE_BEFORE=1` but the before texture/copy/handle fails (`:4985-5024`):
  `before_handle` is null, so the ABI 6 branch is skipped after the pack has
  already run. The key remains 1.
- The ABI 6 helper returns before its Vulkan submission consumes the key. The
  helper has many early failures (`shader_probe.cpp:11499-11560`), including
  the pinned shader-pair check (`:11514-11519`), capture loading and the
  keyed-mutex extension check (`:3806-3812`). The keyed-mutex acquire/release
  is only attached to the submit at `:4905-4927` and `:4945`. The proxy sees a
  failed status and logs `live-resources=failed` (`:5145-5150`), but it has no
  way to know whether the helper consumed the key. A post-submit failure can
  also leave the key state unknown.
- The pack itself fails after releasing key 1, for example
  `WaitForD3D11Queue` returns false (`:4690-4694`). Only the
  `ReleaseSync` failure path evicts the size-dependent objects (`:4684-4689`);
  acquire failure (`:4614-4619`) and queue-wait failure leave the cached
  texture/mutex in place with the key at 1.

On the next pack with the same layout, the cache reports `cache-hit` and then
`AcquireSync(0, 5000)` waits the full 5 seconds and fails (`:4614-4619`). There
is no invalidation, retry or fresh texture. Every subsequent matched prepare
repeats the stall. The prior review recorded the pack-without-live-before case
as a Low residual because each prepare created a fresh texture
(`docs/reviews/2026-12-10-agent-10-t109-live-resources.md:513-518`); the cache
converts that wasted pack into persistent state. The current matcher fires once
per process, so the archived runs do not show the stall; the cache's stated
purpose is reuse across prepares, and the next increment that enables repeated
matches will hit this immediately.

Suggested fix: do not pack unless the ABI 6 call will actually be made
(`live_before_requested && before_handle != nullptr`), and introduce an
`InvalidateLivePackCache()` that evicts the size-dependent objects on acquire
timeout, on any post-release pack failure, and after every failed ABI 6 helper
call (the helper's key state is unknown). A one-time retry with a fresh texture
would recover the first 5-second stall.

### Medium

#### M1 - The borrowed bundle is used after the cache lock is released; only the documented single-thread assumption prevents eviction or invalidation

`PackLiveResourcesIntoSharedTexture` holds `cache.mutex` only for its own body
(`device_wrapper.hpp:4454-4455`, released at function exit `:4719`). It returns
raw borrowed pointers (`:4708-4711`). The caller then uses
`live_bundle.texture` for the fake consumer (`:5084-5097`) and
`live_bundle.handle` in the helper call (`:5137-5143`) without holding the
cache lock. A second thread entering a pack can evict and release the entry
(`:4457-4461`, `:4495-4496`, `:4363-4395`), invalidating the first thread's
borrowed texture/handle. `live.mutex` covers the ABI check (`:5032-5037`) and
the helper call (`:5127-5184`), but not the pack-to-helper gap.

`HookDrawIndexed` excludes deferred contexts (`:2835-2838`) but does not
exclude multiple immediate contexts/devices. The README discloses the
single-thread assumption (`docs/benchmarks/2026-12-10-t109-live-cache/README.md:104-106`),
but the code does not enforce or detect it. For experimental same-prepare use
this is acceptable; for cross-frame retention it is a lifetime bug waiting for
a second device or a worker-thread draw.

Suggested fix: give the bundle a lease/refcount held until the helper returns,
or duplicate/AddRef the texture/handle into the bundle, or add an explicit
thread/context assertion and a single-entry "in use" guard. Do not hold
`cache.mutex` across the synchronous helper call.

#### M2 - The static cache destructor releases D3D11 COM objects and a device reference at teardown, unlike the intentionally retained helper module

`LivePackCache::~LivePackCache()` calls `entry.Release()` (`:4419`), which
releases the texture/UAV/SRV/buffers/shader/params and finally the cached
`ID3D11Device` reference (`:4397-4411`, AddRef at `:4460`). This runs from a
function-local static destructor when the proxy DLL is unloaded or the process
exits. The code already documents that the helper module is deliberately kept
loaded because Vulkan state cannot be safely torn down by `FreeLibrary`
(`:3788-3793`); the cache is inconsistent with that policy.

Depending on unload order, the destructor can release D3D objects under the
loader lock, after the game has torn down its device/swapchain, or after the
D3D runtime has begun teardown. Releasing the cache's `ID3D11Device` AddRef can
also be the last reference, deferring device destruction into DLL detach.
This is unverified, not a demonstrated crash, but it is a process-exit risk and
the cache is process-lifetime state by design.

Suggested fix: intentionally leak the cache for the process lifetime (the
helper module is already retained), or add an explicit teardown invoked while
the D3D device is known to be alive, and never rely on static destruction.

#### M3 - The self-test proves the hit branch and the key handshake, but not that a hit refreshes the texture, nor cross-frame or repeated-import behavior

Both self-test packs pass the same `vb`, `ib`, `cbs`, sizes and `poison` value
(`device_wrapper.hpp:5099-5105`). A cache-hit implementation that skipped the
copies and dispatch entirely would still pass, because the first pack already
wrote byte-identical data to the same texture. The code does perform the
copies/dispatch on every call (`:4656-4669`), so this is a verification gap,
not a demonstrated defect. The self-test also cannot detect a stale-tail bug
because the helper reads the same offsets.

What the self-test does prove: the `cache-hit` branch is taken only when
`entry.texture != nullptr` and the layout matches (`:4492-4494`, `:4575-4578`),
the second pack uses that same entry, and the key handshake
(acquire 0 / release 1, acquire 1 / release 0, acquire 0 / release 1,
acquire 1 / release 0) executes. What it does not prove: cross-frame reuse
(the replacement matcher
fires once per process; README `:107-108`), repeated Vulkan imports of the same
NT handle, layout-change eviction (`:4495-4496`), device-change eviction
(`:4457-4461`), concurrent prepares, or a fresh-content hit. A differential
second pack (flip `poison` only on the second pack, or change one CB byte and
expect `flag=0`/a changed target) would prove that the hit path refreshes the
cached objects.

### Low

#### L1 - Summary documentation is stale or contradictory about the cache

- `COMPATIBILITY.md:50` still says "per-frame shader compile/object
  creation/full queue wait and persistent caching remain". The third increment
  caches the pack shader/params/objects; only the helper's Vulkan objects and
  the per-prepare before/color/flag/post-draw objects remain per-call.
- `PROJECT_STATE.md:176` ends the T-109 entry with "re-review accepted
  experimental retention" after describing the third increment. That sentence
  belongs to the second increment's re-review; `KNOWN_ISSUES.md` K-052d
  correctly says "review of the cache is requested" (`:618-619`). As written,
  PROJECT_STATE implies the third increment is already accepted.
- `TASKS.md:183` still says "the 64-byte texture upload, disk read/host vectors
  and a persistent cache remain" in the second-increment sentence, then adds
  the third increment in the same cell.

#### L2 - Draw 4 is correctly caveated, but its exact target is the same image as draw 1 and cannot independently validate the packed VB/IB/CB

The README's draw 4 section is accurate (`README.md:69-75`): same shader pair,
different `start`/`base`, cache miss/hit/self-test, `flag=1`, exact target, not
a second visible draw. I read the archived captures in `%TEMP%`:
`vultra-20mtd-draw1-final/rtv_before.bin` hashes to
`788AE014...D1AB49` and `rtv_after.bin` to `17705F08...3ED020`;
`vultra-20mtd-draw4/rtv_before.bin` and `rtv_after.bin` both hash to
`17705F08...3ED020`. Draw 4's before is draw 1's after. Because the expected
output equals the pre-existing image, exact-target plus `flag=1` can also pass
a replay that leaves the before image untouched; it is cache/ordinal/argument
coverage, not independent evidence that the packed VB/IB/CB bytes were
consumed correctly. The summary docs should repeat that limitation rather than
only "passes the same check".

#### L3 - The second-game blocker is accurate in substance, but the first gate is the pinned shader pair and "or" understates Aperture

The live ABI 6 wrapper rejects every shader pair except the captured 20MTD
Unity pair (`shader_probe.cpp:11514-11519`), before MSAA or BC3/mips matter.
The proxy also rejects a non-single-sample RTV (`device_wrapper.hpp:4870-4878`),
and the generic replay format table is RGBA8/BGRA8 only
(`shader_probe.cpp:1108-1125`, `:1405-1416`). The README's Aperture
(4x MSAA sRGB + separate specialized replay) and Lethal Company (BC3/mips)
reasons are accurate, but Aperture needs a specialized live wrapper **and**
MSAA resolve, and Lethal Company fails the pinned pair before BC3/mips. The
conclusion "needs a new specialized live wrapper or MSAA resolve support"
(`README.md:96-98`) is directionally right but imprecise.

#### L4 - No automated test executes the cache

`build\bin\vultra_tests.exe` passes 142 tests, but the only related test is
`live_bundle_layout_bounds` (`tests/vultra_tests.cpp:6642-6664`), which tests
pure layout math. No test constructs a D3D11 device (WARP would suffice) and
exercises `LivePackResources`, the miss/hit transition, eviction, device
change, or the borrowed-bundle contract. The in-game self-test is the only
execution of the cache.

#### L5 - The fake consumer's acquire 1/release 0 is not logged

The fake consumer is at `device_wrapper.hpp:5083-5097`.
`verification.txt:2` asserts the handshake and `README.md:26-29` describes it,
but the raw `draw1-cache-selftest.txt:9-14` only shows `cache-miss` then
`cache-hit` (plus the counters). The
successful second `AcquireSync(0)` and the `selftest` marker prove the handshake
indirectly (an unreleased key 1 would produce `acquire-failed` and
`selftest-failed`), but the artifact is not self-describing. Log a
`postdraw-live-resources=selftest-key-handoff` marker after
`ReleaseSync(0)`.

#### L6 - The compute dispatch reads up to 255 bytes past `packed_size`; safe by raw-SRV OOB semantics, but untested under the D3D11 debug layer

`dispatch_groups = ceil(width*height/256)` (`:3625-3626`), each group has 64
threads and each thread reads a 4-byte word (`device_wrapper.hpp:4283-4293`).
The final group can read up to 255 bytes
beyond `packed_size` (`:3639`); the SRV is sized to `packed_size/4` words
(`:4541-4548`). HLSL raw/byte-address SRV out-of-bounds reads return zero by
spec, so this is not a correctness defect, but it is unnecessary and the
D3D11 debug layer was not run on this path. Guard `base < packed_size` in the
shader or size the SRV to the dispatch-rounded size.

#### L7 - `LiveResourceBundle` ownership is now a trap

`owns_resources` defaults to true (`:4326`) and `Release()` releases
texture/resource/handle (`:4327-4341`), but every current producer sets it to
false (`:4711`). The struct's name and default say "owning"; the cache path is
borrowed. A future path that fills the fields and forgets to clear the flag
will release cache-owned objects. Rename/document the bundle as borrowed (or
add an assertion/lease type) so the ownership contract is explicit.

## Focus answers

1. **Safe reuse across packs?** Under the documented serialized hook, yes by
   inspection: the cache owns the texture/UAV/mutex/resource/handle/shader/
   params/packed/SRV; eviction releases in a safe order; a layout or device
   change recreates. The bundle is borrowed and `Release()` is a no-op. I found
   no double-release or leak on the normal/failure paths. The caveats are H1
   (key state), M1 (borrow outlives the lock) and M2 (teardown).
2. **Is the keyed-mutex protocol correct?** The key sequence is internally
   consistent: normal first pack 0/1, helper 1/0; self-test fake consumer 1/0;
   second pack 0/1; real helper 1/0. The self-test proves the D3D key state
   transitions; the normal run proves the first pack → real helper handshake
   once. The fake consumer is not a Vulkan import, and repeated imports are not
   proven. H1 is the failure-state gap: none of these paths define recovery
   when the helper does not consume the key.
3. **Does the self-test prove the cache?** It proves the hit branch executes
   and reuses the same entry (the `cache-hit` log is emitted only for a
   non-null, matching entry, and the second pack uses that entry). It does not
   prove cross-frame reuse, repeated Vulkan handle imports, layout/device
   eviction, fresh content on a hit, or thread safety.
4. **Are the draw 4 and second-game claims sufficient?** Draw 4 is accurately
   caveated as argument/ordinal coverage, but its exact target is the same
   image as draw 1 and cannot independently validate the packed VB/IB/CB
   content. The second-game blocker is accurate in substance; the hard-coded
   20MTD shader pair is the first gate, and the "or" wording understates what
   Aperture needs. No second-game attempt or artifact is archived here, so the
   blocker is a status claim, not independent evidence.

## Evidence checked

- `git status --short`: clean. `git log --oneline -1`: HEAD `97803cd`.
- `git diff --stat 34680c8..HEAD -- src tests shaders CMakeLists.txt`: empty.
  `git diff --stat 9589ab4..HEAD -- src tests shaders CMakeLists.txt`: only the
  24-line `8ff557c` self-test change, so the reviewed source is the evidence
  build.
- Ran `build\bin\vultra_tests.exe`: **142 test(s), 0 failure(s)**. The binary
  timestamp (2026-12-09 23:05:03) matches the evidence build window
  (`2026-12-10T05:04:42Z` local UTC-6).
- Read `build/Testing/Temporary/LastTest.log`: `vultra_tests`,
  `vultra_launcher_smoke` and `vultra_addon_host_smoke` all `Test Passed`
  (3/3). I did not rerun CTest.
- Read `docs/benchmarks/2026-12-10-t109-live-cache/` (`README.md`,
  `verification.txt`, the draw 1/draw 4 self-test and normal logs, the Vulkan
  helper logs and the target-hash files) and the prior
  `docs/reviews/2026-12-10-agent-10-t109-live-resources.md`.
- Hashed the archived `%TEMP%` draw 1 and draw 4 captures read-only to confirm
  the draw 4 `rtv_before`/`rtv_after` claim (no capture rerun).
- I did **not** rerun the in-game capture, Vulkan validation, the D3D11 debug
  layer or `scripts/verify-cleanup.ps1`; no GPU handle-leak measurement was
  performed. The "zero validation errors" claim is based on the archived logs
  and the helper validation env documented in the prior evidence set, not on a
  fresh validation run here.

## Residual limitations

- One game, one shader pair, one draw family, one UNORM target, RTX 5060 only;
  sRGB, MSAA and cross-vendor live import are untested for this path.
- Cross-frame cache hits are not exercised; the replacement matcher fires once
  per process. Repeated Vulkan imports of the same NT handle are not exercised.
- Layout-change eviction and device-change eviction are code-inspected only.
- The cache is single-entry and assumes serialized immediate-context hook
  calls; no multi-device or multi-thread test.
- No performance measurement; the helper still creates a Vulkan
  instance/device/pipeline per call, and the before/color/flag textures,
  shared handles and post-draw D3D objects are still created per prepare.
- No GPU handle-leak measurement, D3D11 debug-layer run or cache teardown test.
- A second game remains blocked. The current failure stays closed (ABI 5/4
  fallback and the real draw), but H1's 5-second stalls are not acceptable for
  a cross-frame path.

## Verdict

**Request fixes.** The same-prepare cache-hit evidence is consistent and the
code inspection found no double-release or leak on the normal paths. However,
H1 is a new stateful protocol failure: one skipped or failed ABI 6 consumption
leaves the cached key at 1, and every later hit blocks for 5 seconds and fails.
Fix H1 (gate the pack on live-before/before-handle, evict on acquire timeout and
all post-release failures, invalidate after any ABI 6 failure, and add a
differential self-test), then fix M1 and M2 before enabling repeated prepares.
Until then, keep the cache scoped to the same-prepare self-test; it can remain
experimentally retained but must not be described as a cross-frame/process-
persistent retention feature.
