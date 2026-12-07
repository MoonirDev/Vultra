# Agent 10 review — shared-texture live upload (T-103)

Date: 2026-12-07
Reviewer: Agent 10 (independent)
Reviewed state: `aecac1f` ("Archive shared-texture live upload evidence");
implementation `983ea0e` ("Add shared-texture live upload path"). The reviewed
code is unchanged between `983ea0e` and `aecac1f` (`git diff 983ea0e aecac1f --
src tests shaders CMakeLists.txt` is empty). I did not modify implementation
files and did not commit. The worktree already had uncommitted documentation
edits (`KNOWN_ISSUES.md`, `docs/research/MULTIGPU_RESEARCH.md`) from another
pass; I left them untouched.

Verdict: **conditional experimental acceptance of the shared-upload partial; no
Critical or High finding.** The archived checksums, marker sequences, sampled
Present colors and gate-fallback behavior are independently reproduced (the
archived raw-frame hashes/counts are run-specific and differ). A reviewer-only
out-of-game harness also proved that the shared D3D11 allocation contains
exactly the rendered frame (byte-identical to `rtv_after.bin`,
`mismatched_bytes=0`) on the RTX 5060. The path is a genuine GPU-side **upload**,
but it is **not zero-readback**: the helper still reads the full
8,294,400-byte frame back to compute the FNV checksum. T-105 remains open and
the experimental label must stay. Medium findings M1-M6 should be fixed before
promotion beyond the one-draw experimental label.

## What I verified independently

### Build and tests

```
powershell -ExecutionPolicy Bypass -File .\scripts\build.ps1 -Configuration Release
  -> success (MSVC /W4 /WX; vultra_live_render.dll rebuilt)

build\bin\vultra_tests.exe
  -> 68 test(s), 0 failure(s)   (includes live_renderer_abi_errors)

<VS>\...\CMake\bin\ctest.exe --test-dir build --output-on-failure -C Release
  -> 1/1 tests passed
```

The binary reports `aecac1ff36a0-dirty` only because of the pre-existing
uncommitted docs; the reviewed source is identical to `983ea0e`.

### Offline replay baseline

```
vultra_bench --translation-draw-replay --draw-capture-dir %TEMP%\vultra-20mtd-draw1-final
  -> rendered_checksum=0xd3bee66eb0f86325 reference=0xd3bee66eb0f86325, max_delta=0

vultra_bench ... --draw-capture-dir %TEMP%\vultra-20mtd-live-magenta
  -> rendered_checksum=0x7da76a5755f46b25, reference (unmodified)=0xd3bee66eb0f86325

vultra_bench ... --draw-capture-dir %TEMP%\vultra-20mtd-draw1-final --validation
  -> validation_enabled=true, rendered_checksum=0xd3bee66eb0f86325, no validation errors
```

These are exactly the two checksums used by the archived live evidence.

### Live normal shared run

Staged proxies, 20 Minutes Till Dawn, 8 s, `VULTRA_LIVE_RENDER=1`,
`VULTRA_LIVE_RENDER_SHARED=1`, `VULTRA_DRAW_REPLACE_DIR=%TEMP%\vultra-20mtd-draw1-final`,
`VULTRA_DRAW_REPLACE_INDEX=1`, plus a raw Present capture. Log:

```
live-render-abi=2
live-render-shared-checksum=0xd3bee66eb0f86325 size=8294400
live-render-shared-status=ok
replace-shared-upload
replace-skip
```

Raw first Present (R8G8B8A8): samples at `(40,40)`, `(960,540)`,
`(1880,1040)` were all `35,31,32,255`; SHA-256
`C93F7DFE8AA1CF7C21F4E03D318128556995F7F73E1799A1BE2AD0AFB27F3104`.

### Magenta-texture control

Same capture with the 4x4 texture replaced by magenta,
`VULTRA_LIVE_RENDER_CONTROL=1`:

```
live-render-abi=2
live-render-shared-checksum=0x7da76a5755f46b25 size=8294400
live-render-shared-status=control
replace-shared-upload
replace-skip
```

Raw samples were all `35,0,32,255`; SHA-256
`8B39354826CBB80ED604D966920DB1089CE29B526EBF48FEDC29AADD10B40B50`.
The two raw frames differed in 2,090,310 channel bytes, max delta 31. The count
and hashes are run-specific because the spinner phase differs (the archived
values are 2,074,728 / max 32 and different hashes); the sampled color change is
deterministic and matches the archived `(35,31,32)` -> `(35,0,32)` claim.

### Gate fallback

Magenta capture **without** `VULTRA_LIVE_RENDER_CONTROL`:

```
live-render-abi=2
live-render-shared-checksum=0x7da76a5755f46b25 size=8294400
live-render-shared-mismatch
live-render-shared-fallback
live-render-checksum=0x7da76a5755f46b25 size=8294400
live-render-mismatch
live-render-status=fallback
live-render-fallback
```

No `replace-shared-upload` and no `replace-skip`; the real draw ran. This
matches the archived claim.

### Out-of-game helper harness (strongest new evidence)

I built a review-only C++ harness in `%TEMP%` (deleted afterwards, not
committed). It creates a D3D11 `Texture2D` with the same descriptor as the proxy
(1920x1080, `R8G8B8A8_TYPELESS`, `SHARED_NTHANDLE | SHARED_KEYEDMUTEX`,
`DEFAULT`, RT|SRV), exports an NT handle, calls `VultraLiveRenderShared` with
the normal capture, then acquires key 1, reads the same allocation back through
D3D11 staging, and compares it with `rtv_after.bin`:

```
adapter="NVIDIA GeForce RTX 5060" luid=00000000:000104dc
abi=2
shared_ok=1 checksum=0xd3bee66eb0f86325 expected=0xd3bee66eb0f86325 error=""
AcquireSync(1)=0x00000000
ReleaseSync(0)=0x00000000
shared_image_fnv=0xd3bee66eb0f86325 mismatched_bytes=0 max_delta=0 reference_ok=1 reference_compared=1
staging_row_pitch=7680 fnv_matches_helper=1
```

The same harness on the magenta capture:

```
shared_ok=1 checksum=0x7da76a5755f46b25 expected=0x7da76a5755f46b25 error=""
AcquireSync(1)=0x00000000
ReleaseSync(0)=0x00000000
shared_image_fnv=0x7da76a5755f46b25 mismatched_bytes=0 max_delta=0 reference_ok=1 reference_compared=0
staging_row_pitch=7680 fnv_matches_helper=1
```

This proves, on the RTX 5060, that the shared allocation is not stale or empty
after the helper returns: the D3D11 readback FNV equals the helper checksum, and
for the normal capture the bytes are identical to `rtv_after.bin`. It also
proves the key protocol externally: Vulkan acquired key 0 and released key 1,
then D3D11 acquired key 1 and released key 0.

With `VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation`, the loader log showed
`Insert instance layer "VK_LAYER_KHRONOS_validation"` and
`Inserted device layer`; the harness produced no validation messages. This is
weaker than an app-managed validation messenger (the helper does not create
one), but it exercises the same shared import/render/copy/keyed-mutex code.

### Cleanup

The game directory contains no `d3d11.dll`, `dxgi.dll` or
`vultra_live_render.dll`; no game, benchmark or test process remains. My raw
BGRA, logs, offline JSONs, new DXBC directories and harness were deleted.
`scripts\verify-cleanup.ps1` reports:

```
cleanup-check=ok
  staged-proxies=0
  game-processes=0
  tracked-dxbc=0
  temp-bgra=0
```

The cleanup checker correctly flagged my retained raw files during the
gate-fallback run (it now scans all `*.bgra` under TEMP), so this was a real
check, not a skipped one. Pre-existing capture/DXBC directories from earlier
evidence runs remain in TEMP; they are not mine and I did not use them as
outputs.

## Code review notes

### Vulkan side (import/copy/keyed mutex)

- `RenderCapturedDrawVulkan` selects a GPU whose `device_luid` equals the
  D3D11 adapter LUID (`shader_probe.cpp:1020-1036`) and creates the device with
  external-memory extensions (`:1037-1038`). The LUID packing matches
  `gpu_info.cpp` (`memcpy` of the 8-byte LUID).
- The shared image is queried for
  `VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT` importability, created with
  that handle type, imported through `VkImportMemoryWin32HandleInfoKHR` with a
  dedicated allocation, and bound (`:1198-1319`). Memory-type selection
  intersects `vkGetMemoryWin32HandlePropertiesKHR::memoryTypeBits` with the
  image requirements (`:1285-1296`). Dedicated is always used, which is safe
  even when `DEDICATED_ONLY` is advertised.
- The internal color image is rendered, copied to the shared image
  (`:1646-1676`), and transitioned to `TRANSFER_DST_OPTIMAL` then `GENERAL` with
  transfer-write -> all-commands/memory-read|write barriers. The internal image
  is read back to a host buffer for the checksum (`:1639-1645`), then the same
  image is copied to the shared image in the same command buffer.
- The keyed mutex is attached to the submit with acquire key 0 (5 s timeout) and
  release key 1 (`:1682-1697`). The fence wait ensures the release happens after
  the Vulkan work; the D3D11 side then acquires key 1. The out-of-game harness
  confirmed this protocol works on the success path.
- `cleanup()` destroys the pipeline/render pass/framebuffer/descriptor objects,
  shared image, shared memory, internal images/buffers, and shader modules
  (`:1163-1196`); image-before-memory order is correct. New shared-path early
  returns use `cleanup()`.
- Pre-existing T-102 issues remain: several early returns before/around
  shader-module/sampler/buffer creation still leak Vulkan objects
  (`:1106-1111`, `:1148-1151`); device destruction reclaims them, but these are
  not API-clean. The new shared path does not add to that set.

### D3D11 side (shared texture, copy, query)

- The proxy creates a texture with `SHARED_NTHANDLE | SHARED_KEYEDMUTEX`,
  `DEFAULT`, RT|SRV, one mip/array/sample, and the target's format
  (`device_wrapper.hpp:1983-1991`). It exports an NT handle with read/write
  access (`:2007-2010`), obtains the adapter LUID (`:2012-2024`), and calls the
  helper (`:2028-2030`). The handle stays open until the helper returns; the
  D3D11 texture is released after the copy (`:2088-2092`). No double release was
  found.
- `CopyResource` from the shared texture to the game RTV is format-compatible
  because the shared texture uses the target's texture format; the query wait
  (`D3D11_QUERY_EVENT`, 5 s) confirms completion (`:2062-2083`), and
  `GetDeviceRemovedReason` is checked at return (`:2093`).
- The key protocol is the documented 0/1 ping-pong: Vulkan acquires 0 and
  releases 1; D3D11 acquires 1 and releases 0. The harness confirmed both
  transitions.

### Correctness gate and fallback

- The checksum is computed from the internal render (`shader_probe.cpp:2599`),
  not from the shared allocation. The shared copy is a separate command in the
  same submission. The harness proves these are byte-identical on the RTX 5060,
  but the proxy's gate itself does not read the shared texture. Residual risk is
  a silent driver/format failure on an untested adapter; see L1.
- The proxy skips only after `RenderLiveDrawShared` returns true, which requires
  `copy_ok` and a healthy device (`device_wrapper.hpp:2093`, `:2145-2150`).
  The pre-copy mismatch path is safe and was reproduced: no target write and no
  skip.
- The CPU live fallback and real-draw path are intact: the gate-fallback run
  attempted the CPU helper, failed its gate, and ran the real draw. The normal
  CPU live path from T-098 is unchanged. The docs' wording "then the real draw"
  is imprecise because a shared-only failure can fall back to a successful CPU
  upload and skip (L4).
- The shared texture cannot be stale on the success path in the tested case:
  the harness read exactly the rendered frame against `rtv_after.bin`.

### Security and compatibility

- Same-adapter only: the helper filters Vulkan physical devices by the D3D11
  adapter LUID (`shader_probe.cpp:1020-1036`); there is no cross-GPU path.
- No DRM/anti-cheat bypass: the test title (20 Minutes Till Dawn) is
  unprotected; the proxy stages `d3d11.dll`/`dxgi.dll` in the game directory and
  removes them; no protected title is touched.
- No system modification: the only writes are the staged proxy DLLs (removed)
  and temporary capture/log files; the shared NT handle is created unnamed and
  non-inheritable; no registry, service or driver changes.
- The helper DLL is loaded from an absolute, user-provided path with no
  signature/allowlist check (existing K-050 risk); the shared path adds no new
  cross-process exposure because the handle is not named or inherited. All of
  this is opt-in via environment variables.
- Requirements: D3D11.1 NT shared handles, a keyed mutex,
  `VK_KHR_external_memory_win32` and `VK_KHR_win32_keyed_mutex`, same
  adapter/driver, Windows 8+; WARP does not support shared resources and falls
  back.
- Compatibility is one 1920x1080 RGBA8 single-sample full-target draw with a
  typeless 27 D3D11 target imported as Vulkan R8G8B8A8_UNORM 28 on the RTX
  5060; MSAA, mips, arrays, MRT, depth, other games and the AMD/3050 typeless
  combination are untested.

### Docs, CLI and tests consistency

- ABI 2 is consistent in the helper, proxy, test, BENCHMARKS, ADR-044, README,
  HANDOFF, CHANGELOG and the evidence JSON/TXT. The exception is K-050 (M5).
- There is no new CLI flag; the feature is `VULTRA_LIVE_RENDER_SHARED=1` on top
  of the existing live-render environment. T-103 is on the board and T-105
  remains in the backlog.
- The normal, control and gate-fallback logs match the archived snippets. The
  `status=ok` marker is emitted before the upload (M3). `size=8294400` is
  derived from the capture dimensions rather than returned by the helper; the
  helper validates the capture size, so the archived value is consistent.
- 68/68 tests pass, but the new shared path is covered only by the ABI/error
  test (M4).
- The evidence is honest about zero-readback; the fallback wording needs the L4
  clarification. The Present hashes/count are run-specific (L6) and the magenta
  control capture is not reproducible from the archive (L7).

## Findings

### Critical

None.

### High

None. The core claim — helper ABI 2 imports the proxy's keyed-mutex D3D11
shared texture, renders the captured draw, the proxy gates the checksum and
GPU-copies the allocation to the game RTV, and the draw is skipped — is
reproduced, including a byte-exact readback of the shared allocation. No
finding rises to High for the scoped, opt-in, one-draw experimental path.

### Medium

**M1 — `ReleaseSync(0)` is called even when `AcquireSync(1)` failed.**
`device_wrapper.hpp:2054-2061` sets `ok=false` when the acquire fails, but
`:2084-2087` releases the mutex whenever the interface was queried, regardless
of acquire success; `:2093` then returns false. `ReleaseSync` on a mutex not
owned by the device returns `E_FAIL` and is an API misuse. The T-101 probe got
this right with a `mutex_acquired` guard
(`src/benchmark/d3d11_texture_share.cpp:612-626, 653-663`). Fix: release only
when `AcquireSync` returned `S_OK`; handle `WAIT_ABANDONED` by recreating and
`WAIT_TIMEOUT` by falling back without releasing.

**M2 — A post-copy failure can leave the game RTV modified and then run the
real draw over it.**
`device_wrapper.hpp:2064` issues `CopyResource`, then a query-creation/query-wait
failure or a `ReleaseSync` failure (`:2069-2087`) makes `copy_ok` false and
returns false (`:2093`). The caller falls back to the CPU live path
(`:2143-2166`); if that also fails, `HookDrawIndexed` (`:1475-1480`) runs the
real game draw over whatever the shared copy left in the RTV. The pre-copy
mismatch path is safe, and this requires a rare query/release failure, but the
fallback does not restore the pre-draw target. Fix: create the event query
**before** `CopyResource`; do not treat `ReleaseSync` failure as a copy failure;
if a post-copy failure must fall back, restore the target (or document and
implement a safe skip policy). This is the fallback-correctness gap the project
rules require every optimization to address.

**M3 — The shared success marker is emitted before the upload.**
`device_wrapper.hpp:2036-2052` logs `live-render-shared-status=ok` immediately
after the helper checksum, before the keyed-mutex acquire and `CopyResource`
(`:2054-2087`). A copy failure logs `live-render-shared-copy-failed` and
`live-render-shared-fallback`, but the log still contains `status=ok`.
`replace-shared-upload` (`:2146`) is the actual upload marker. The archived
evidence uses `status=ok` alongside `replace-shared-upload`; a log consumer
checking only `status=ok` could misread a failed upload. Define
`replace-shared-upload` + `replace-skip` as the mandatory shared-success
markers, and emit one final shared status (`uploaded`/`fallback`/`mismatch`/
`control`) after the copy. Also log the selected Vulkan GPU and `keyed_mutex=used`.

**M4 — No automated valid-handle shared-path test.**
`tests/vultra_tests.cpp:2569-2618` checks the ABI 2 export, the null arguments,
and a missing capture with a bogus handle (`:2600`). The bogus handle is never
passed to Vulkan because `LoadCapturedDraw` fails first
(`shader_probe.cpp:2565-2574`). There is no test for format 27/29, extent
mismatch, a bogus/missing LUID, the keyed-mutex acquire, the allocation
readback, or the checksum. The review harness above is exactly the missing
test; add it (small synthetic or captured frame) and run it with validation.
This would catch success-path regressions and provides the base for the
fault-injection tests needed for M1/M2.

**M5 — K-050 is stale at `aecac1f`.**
`KNOWN_ISSUES.md:451-453` (K-050 at the reviewed commit) still says "the helper
exports ABI version 1" and "not shared-texture/GPU interop", while the code
exports ABI 2 (`src/translate/live_render.cpp:17-19`), the test requires 2
(`tests/vultra_tests.cpp:2593`), and the shared path exists
(`device_wrapper.hpp:1950-2094`; K-052). The worktree has an uncommitted ABI-2
correction, but the surrounding K-050 text still describes only the CPU path.
Update K-050 to ABI 2/shared, link this review, and commit the pending docs.
`PROJECT_STATE.md`'s T-098 row also still says "ABI 1"; it is historical, but
the current-state table should not conflict with the ABI-2 helper.

**M6 — Typeless D3D11 import as typed Vulkan UNORM is validated only on the
RTX 5060, and the evidence does not record the GPU.**
The proxy creates the shared texture with the target texture format (27,
typeless) (`device_wrapper.hpp:1984`), while the helper requires
`VK_FORMAT_R8G8B8A8_UNORM` and only accepts `dxgi_format == 28`
(`shader_probe.cpp:1210-1214, 2565-2568`). The T-101 three-GPU validation used
a **typed** `R8G8B8A8_UNORM` texture
(`src/benchmark/d3d11_texture_share.cpp:317-331`). My harness used the live
typeless-27/Vulkan-28 combination on the RTX 5060 and got byte-exact results,
which is good, but the RTX 3050 and AMD iGPU are untested for this combination,
and the live evidence JSON/TXT does not record the Vulkan GPU or an explicit
keyed-mutex-used marker (the JSON `keyed_mutex` field is a capability flag, not
proof that the live run acquired the mutex). Run the harness on the other two
GPUs, record the GPU/LUID and `keyed_mutex=used`, and keep the same-adapter/
one-GPU scope explicit.

### Low

**L1 — Gate provenance is one step removed from the uploaded allocation.**
`RenderCapturedDrawToShared` hashes `render.pixels`, the internal-image CPU
readback (`shader_probe.cpp:2599`); the shared copy is at `:1646-1676`, and the
proxy gate is at `device_wrapper.hpp:2036-2064`. The harness proved the shared
allocation equals the rendered frame on the RTX 5060, but a silent copy failure
on another driver would pass the gate. Add a permanent shared-readback/checksum
test (M4/T-105); an optional diagnostic mode that hashes the shared image after
the helper returns would close the gap without changing the hot path.

**L2 — The live helper hardcodes validation off.**
`RenderCapturedDrawToShared` passes `false` to `RenderCapturedDrawVulkan`
(`shader_probe.cpp:2589-2591`), and there is no environment/ABI switch. I
force-inserted the validation layer for the out-of-game harness and saw no
validation messages, but the repo has no supported, repeatable validation run
for this path. Add `VULTRA_LIVE_RENDER_VALIDATION=1` (or an ABI flag) with a
debug messenger, and record a validation-clean shared-path run.

**L3 — Helper failure details are discarded.**
`RenderLiveDrawShared` captures `message` from the helper
(`device_wrapper.hpp:2026-2033`) but the caller declares `shared_error` and
never logs it (`:2144-2150`); the log only says `live-render-shared-failed`.
Log the helper message (and selected GPU/LUID) so LUID/import/driver failures
are diagnosable.

**L4 — Fallback wording overstates the real-draw path.**
ADR-044 (`DECISIONS.md:327-328`), K-052 (`KNOWN_ISSUES.md:482-483`) and the
evidence TXT (`docs/benchmarks/2026-12-07-translation-game-live-shared.txt:22-23`)
say a mismatch/failure falls back to the CPU live path "and then the real draw".
A shared-only failure can fall back to a successful CPU live upload and
`replace-upload`/`replace-skip`; the real draw runs only if the CPU path also
fails. Clarify this in ADR-044/K-052/TXT.

**L5 — COMPATIBILITY scope omits key limits.**
`COMPATIBILITY.md:48` says "same-adapter, one draw" but not "RTX 5060 only so
far", "typeless 27 -> Vulkan 28", or "requires
`VK_KHR_external_memory_win32` and `VK_KHR_win32_keyed_mutex`". Add these to
avoid reading the row as cross-vendor validation.

**L6 — Present hashes/counts are run-specific but not labelled.**
The TXT/JSON present SHA-256 values and the 2,074,728/max-32 count are one
spinner phase. My normal/control hashes were `C93F...`/`8B39...` and the pair
was 2,090,310/max 31. The TXT says the count is run-specific but not the
hashes; label both as run-specific and keep the sampled color change as the
deterministic claim.

**L7 — The magenta control capture is not reproducible from the archive.**
The TXT describes overwriting `texture.bin` in a temporary capture copy
(`docs/benchmarks/2026-12-07-translation-game-live-shared.txt:58-60`), but the
magenta texture, its hash, and the copy procedure are not committed. Add a
small script or record the magenta `texture.bin` hash so the control can be
recreated.

**L8 — Minor ABI/robustness nits.**
`dxgi_format` is the RTV view format (28), not the shared texture format
(typeless 27); document that in `shader_probe.hpp:194-197` and the TXT.
`VULTRA_LIVE_RENDER_SHARED` accepts any value starting with `1` (for example
`10`) (`device_wrapper.hpp:1810-1814`), matching the pre-existing live/control
parsers. The Vulkan fence wait is unbounded (`shader_probe.cpp:1700`) while the
keyed-mutex acquire has a 5 s timeout; consider a bounded wait/device-loss path
for a helper that runs inside a game. The image-format query includes
`COLOR_ATTACHMENT` even though the shared image is only a transfer target
(`:1224-1226`), which can reject importable formats unnecessarily on some
drivers. Pre-existing T-102/T-104 items remain; the new shared early returns use
`cleanup()`.

## Evidence honesty and T-105

The documentation is honest about the central limitation: the helper still does
a full-frame CPU readback for the checksum. BENCHMARKS
("Shared-texture live upload (T-103)"), ADR-044, K-052, TASKS T-103 and the
evidence JSON/TXT all say this is **not zero-readback** and point to T-105.
`"zero_readback": false` and
`"cpu_full_frame_readback_for_checksum": true` are present in the JSON. The
helper also still uploads the captured VB/IB/UBOs/texture/RTV-before through
host-visible buffers; the removed CPU work is the game-RTV staging upload, not
all CPU traffic. The evidence does not claim otherwise.

The Present evidence is valid for the scoped diagnostic claim: the normal
Present is the game's uniform fade plus spinner and is non-diagnostic; the
magenta-texture control changes the sampled frame from `(35,31,32)` to
`(35,0,32)`, and the control log contains `replace-shared-upload` and no CPU
`replace-upload`, so the changed pixels came from the shared `CopyResource`.
The gate-fallback run proves a wrong shared render is rejected without a target
write or skip, and then the CPU path and real draw are attempted. The archived
raw frames were hashed and deleted, as the TXT says; I reproduced the sampled
color change with new raw captures and deleted mine.

## T-105 recommendations (concrete)

1. Replace the helper's full-frame `vkCmdCopyImageToBuffer` + host readback
   (`shader_probe.cpp:1639-1645`, `:2599`) with a GPU-side reduction (compute
   shader FNV/CRC or a reduced checksum), or explicitly document a sampled/
   latency trade-off. Preserve the exact mismatch fallback and validate the
   reduction against the captured `rtv_after.bin` on every supported GPU.
2. Add the out-of-game harness as a repository test: create a typeless
   keyed-mutex D3D11 shared texture on the game adapter, call
   `VultraLiveRenderShared`, acquire key 1, read the allocation back, compare
   with `rtv_after.bin` and the helper checksum, release key 0, and assert
   `mismatched_bytes=0`. Run it with the validation layer. This is the missing
   automated correctness check (M4) and the permanent form of the strongest
   evidence in this review.
3. Fix the keyed-mutex failure path: release only after a successful acquire;
   distinguish `WAIT_ABANDONED` (recreate) from `WAIT_TIMEOUT` (fallback); add a
   marker/field for `keyed_mutex_used`.
4. Fix the post-copy fallback: create the query before `CopyResource`, do not
   turn a `ReleaseSync` failure into a copy failure, and either restore the
   target or implement an explicit safe-skip policy if the GPU copy cannot be
   confirmed. Add a fault-injection test for query/release failure.
5. Make the success marker unambiguous: `replace-shared-upload` + `replace-skip`
   are mandatory; emit one shared status after the copy; log the helper error,
   selected Vulkan GPU, adapter LUID and keyed-mutex use.
6. Add a supported validation mode for the live helper and record a
   validation-clean shared-path run; keep the offline validation run as the
   baseline.
7. Run the typeless-27/Vulkan-28 shared path on the RTX 3050 and AMD iGPU, and
   record the GPU/LUID. If a driver rejects the typeless import, document the
   fallback; if the driver accepts it, add the result to BENCHMARKS.
8. Update K-050 to ABI 2/shared, fix the "then the real draw" wording in
   ADR-044/K-052/TXT, add the RTX-5060/typeless/keyed-mutex limits to
   COMPATIBILITY, label the Present hashes/count as run-specific, and make the
   magenta control reproducible.
9. Keep the "partial zero-readback" label until the readback is actually
   removed; T-105 remains the gate for any zero-readback claim. Measure the
   readback cost (8.3 MB per call) and the end-to-end latency in the T-105
   report.
10. Expand `live_renderer_abi_errors` with format 27/29, extent mismatch, a
    bogus LUID, and a valid-handle round-trip; the current test covers only
    export/version and early failures.

## Scope and limitations of this review

I did not test the live shared path on the RTX 3050 or AMD iGPU, a non-typeless
target, MSAA, mips, arrays, MRT, depth, other games, cross-adapter sharing, a
frame loop, or a DRM/anti-cheat title. I did not force a shared-only failure
with a successful CPU fallback (the gate-fallback run fails both gates); M2 is
code inspection. I did not run the game with the validation layer (the helper
would need an env/ABI option); I ran the same helper code out-of-game with the
layer force-inserted. I did not exercise the proxy's query-timeout/device-loss
path. The harness used the same capture directory and the same helper DLL, but
it is not an in-game run.

## Final verdict

**Conditional experimental acceptance of the T-103 shared-upload partial; no
Critical/High.** The archived claims are honest and independently reproduced,
and the shared allocation is byte-exact on the RTX 5060. It is not
zero-readback; the helper still reads the full frame for the checksum, and
T-105 remains. Fix M1-M6 (keyed-mutex failure handling, post-copy fallback,
marker semantics, an automated round-trip test, K-050, and the typeless GPU
coverage) before promoting this beyond the scoped one-draw experimental label.
