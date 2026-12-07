# Agent 10 review - GPU-side checksum reduction for the shared live path (T-105)

Date: 2026-12-07
Reviewer: Agent 10 (independent)
Reviewed state: `85c57d0` ("Archive GPU-side checksum evidence"), implementation
`4bb7ac9` ("Add GPU-side checksum reduction for shared live path"). The code is
identical between the two commits (`git diff 4bb7ac9 85c57d0 -- src tests shaders
CMakeLists.txt` is empty); `85c57d0` changes evidence only. I did not modify
implementation files and did not commit. The only file I added is this review.

## Verdict

**Verdict: conditional acceptance as an experimental one-draw GPU-checksum
path, contingent on H1/H2. Not accepted yet.** The GPU reduction agrees with the
CPU reference exactly on the RTX 5060, the normal/magenta/fallback runs reproduce,
and the keyed-mutex copy path still behaves as it did in T-103. There is **no
Critical** finding, but there are **two High findings** that must be fixed and
re-evidenced before T-105 is marked accepted:

- **H1**: `checksum_result` is created without `VK_BUFFER_USAGE_TRANSFER_DST_BIT`
  but is cleared with `vkCmdFillBuffer`. This is a Vulkan spec violation and is
  reported as a validation error on this machine.
- **H2**: the archived "validation run" is not clean. The claim that no validation
  messages appeared cannot be observed from the capture log (validation goes to
  `OutputDebugString`), and I reproduced the H1 validation error on the same
  build. The evidence must be corrected and a validation log archived.

This is explicitly **not literal zero-readback**. The ABI-3 success path removes
the full-frame CPU readback, but it still performs a 16-byte host readback for the
gate. The ABI-2 (shared, CPU checksum) and ABI-1 (CPU live render) fallbacks still
read back the full 8,294,400-byte frame. Literal zero-readback remains T-107.

## Findings

### High

**H1 - `vkCmdFillBuffer` on a buffer without `TRANSFER_DST` (spec violation).**
`src/translate/shader_probe.cpp:1244-1247` creates `checksum_result` with
`VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT`.
`src/translate/shader_probe.cpp:1788-1789` then clears it with `vkCmdFillBuffer`,
which requires `VK_BUFFER_USAGE_TRANSFER_DST_BIT` (VUID-vkCmdFillBuffer-dstBuffer-00029;
older VUID 00031). I reproduced this with `VULTRA_LIVE_RENDER_VALIDATION=1` on the
reviewed build:

```
[Vulkan validation] vkCmdFillBuffer(): dstBuffer (VkBuffer 0x1d000000001d) was created
with VK_BUFFER_USAGE_2_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_2_STORAGE_BUFFER_BIT but requires
VK_BUFFER_USAGE_2_TRANSFER_DST_BIT.
The Vulkan spec states: dstBuffer must have been created with the
VK_BUFFER_USAGE_TRANSFER_DST_BIT usage flag set
(https://docs.vulkan.org/spec/latest/chapters/clears.html#VUID-vkCmdFillBuffer-dstBuffer-00029)
```

Impact: undefined/spec-violating behavior in the new gate path. It happens to work
on the RTX 5060, and a wrong/zero checksum falls back safely, so this is not
Critical, but the path is not API-conformant. Fix: add
`VK_BUFFER_USAGE_TRANSFER_DST_BIT` to the `checksum_result` creation, rebuild, and
rerun the validation-enabled live run with the validation output actually
captured.

**H2 - The validation-clean evidence claim is false and methodologically
unverifiable.** `docs/benchmarks/2026-12-07-translation-game-live-gpu-checksum.txt:94-98`
says "No Vulkan validation messages appeared in the capture log", and
`docs/benchmarks/2026-12-07-translation-game-live-gpu-checksum.json:86` says
"Vulkan validation layer enabled; no validation messages in the capture log". The
validation callback writes to `log::Write` (`src/vulkan/instance.cpp:11-24`),
which in the helper goes to `OutputDebugStringA`; it is not written to the proxy
draw log. The helper also discards `CapturedDrawRenderResult::validation_enabled`
/ `validation_note` (`src/translate/shader_probe.cpp:2859-2867`), so the log has no
marker proving the layer was enabled. I ran the normal capture with
`VULTRA_LIVE_RENDER_VALIDATION=1` and a DBWIN listener: the layer was active and
emitted the H1 error (quoted above) while the GPU checksum still matched. The
archived evidence therefore does not support a clean-validation claim, and a run
that actually observed the validation output would have caught H1.

Fix: route validation messages to a file/log that is archived with the evidence,
emit the effective validation state/layer note from the helper (for example
`live-render-shared-validation=1` and the validation note), correct the txt/json,
and regenerate the validation evidence after H1 is fixed.

### Medium

**M1 - "No full-frame CPU readback" is true only for the ABI-3 success path.**
The implementation is correct in that path (`src/translate/shader_probe.cpp:1091-1098`
omits the full-frame `readback` buffer; `:1803-1805` copies to a device-local
buffer; `:1837-1840` copies 16 bytes; `:1908-1919` reads only those bytes), but
several statements are unqualified. `docs/benchmarks/...json:95` has
`"cpu_full_frame_readback": false` in the `common` block even though the ABI-2
fallback and ABI-1 fallback still read the full frame (`shader_probe.cpp:1841-1844`
and `:1920-1923`; `device_wrapper.hpp:2061-2109` and `:2271-2286`). The txt says
"No full-frame CPU readback" before the fallback section, and README/CHANGELOG/
HANDOFF use the same unqualified phrase. The gate-fallback text does explain the
CPU live path, so this is a wording/precision issue rather than a hidden
readback.

Fix: say "no full-frame CPU readback in the ABI-3 GPU-checksum path" and add an
explicit fallback field to the JSON (for example
`abi3_full_frame_cpu_readback: false`, `abi2_fallback_full_frame_readback: true`,
`abi1_fallback_full_frame_readback: true`).

**M2 - The GPU checksum has no automated correctness test; the CPU test has no
known-answer vector.** `tests/vultra_tests.cpp:2431-2447` checks CPU determinism,
a one-bit change, and invalid-size handling, but not a fixed expected value. If
the CPU constants and the shader constants were changed together, the unit test
would still pass. The shader itself is exercised only by the manual in-game run,
and only on the RTX 5060. This is the residual correctly tracked by T-106, but it
is a real acceptance gap for a gate whose whole purpose is bit-exact agreement.

Fix: add a CPU known-answer test (for the existing 16-byte vector the value under
the reviewed constants is `5c57aa8286a95d5bac67b046eb6910d3`) and, in T-106, a
GPU-side test that dispatches `image_checksum.comp` over a synthetic buffer and
compares against `ComputeGpuChecksum` for: a multiple of 256 pixels, a
non-multiple (for example 5x3 and 17x9), a zero/black frame, and a one-word
change. Run it on the RTX 5060, RTX 3050 and AMD iGPU.

**M3 - Current-state docs still describe the old ABI and old readback behavior.**
`KNOWN_ISSUES.md:441-444` still says the helper uses ABI 2 and "still reads the
frame back for the checksum"; `KNOWN_ISSUES.md:457-459` says "The helper exports
ABI version 2 and the proxy accepts version 1 or 2". Both are false after
`4bb7ac9` (the helper exports 3 and the proxy accepts 1-3). `ARCHITECTURE.md:360-366`
also says the helper uses ABI 2 and "still reads the frame back ... not yet
zero-readback (T-105)". `PROJECT_STATE.md:139` retains "helper now ABI 2" in the
T-098 row (arguably historical, but it reads as current state). K-052, ADR-045,
TASKS, BENCHMARKS, README and COMPATIBILITY are current.

Fix: update K-050 and ARCHITECTURE to ABI 3/GPU checksum, say explicitly that
ABI 2 is the CPU-readback fallback, and replace "(T-105)" with "(T-107)".

### Low

- **L1 - Portability assumptions are undocumented.** The CPU reduction assumes
  little-endian word loads (`gpu_checksum.hpp:31-55`); this is fine on Windows
  x86-64/ARM64 but should be a comment. The shader uses `local_size_x = 256`;
  Vulkan's minimum guaranteed `maxComputeWorkGroupSize[0]` is 128, so a
  spec-minimum device could reject the pipeline. Either document the 256-wide
  assumption or check the limit at device creation / fall back to 128.
- **L2 - The gate is an additive 4x32-bit checksum, not a cryptographic digest.**
  Order-independent sums admit deliberate collisions and are not a substitute for
  a byte comparison; the docs already call this out
  (`BENCHMARKS.md:1296-1300`, evidence txt). Keep the "not cryptographic" wording
  and do not describe it as a byte-exact digest in later docs.
- **L3 - Evidence JSON cleanup field is ambiguous.** `...json:99-100` has
  `"game_processes": 4` in `common` while cleanup reports `game-processes=0`.
  This appears to mean four game launches, not four live processes, but it reads
  as a contradiction. Rename it to `game_runs` or move it out of `cleanup`.
- **L4 - The helper time includes the ABI-2 fallback when ABI 3 fails.** In
  `device_wrapper.hpp:2048`, `helper_start_ms` is taken before the ABI-3 attempt
  and the `live-render-shared-helper-ms` line is emitted after a possible ABI-2
  retry (`:2112-2118`). For the GPU path it is a useful end-to-end number, but
  label it `shared-path-ms` or split GPU/fallback timings so a slow fallback is
  not mistaken for GPU compute time.
- **L5 - Exceptions after Vulkan resource creation still bypass the cleanup
  lambda.** The new checksum resources are covered by `cleanup()` on every checked
  failure return (`shader_probe.cpp:1183-1230`), but an allocation exception
  between creation and the next checked return would unwind without freeing the
  Vulkan objects. This is the pre-existing T-102 error-cleanup class, not a new
  T-105 regression; note it in T-102.

## Checks performed

### 1. GPU/CPU hash agreement

I inspected the shader and CPU reference line by line:

- `shaders/image_checksum.comp:31-67` and
  `src/include/vultra/translate/gpu_checksum.hpp:31-55` use the same `Hash()`
  constants and the same four mixes: index/word
  `(i, w)`, `(i^0x9E3779B9, w^0xA5A5A5A5)`,
  `(i+0x85EBCA6B, w+0x27D4EB2F)`, `(i^0x165667B1, w^0xFD7046C5)`.
- Words are 4 RGBA8 bytes; the image is copied byte-for-byte into the buffer
  (`shader_probe.cpp:1803-1805`), and the CPU uses `std::memcpy` of 4 bytes
  (`gpu_checksum.hpp:46-48`). On little-endian Windows both read
  `R | G<<8 | B<<16 | A<<24`.
- `result_sums` is zeroed with `vkCmdFillBuffer` before dispatch (`:1788-1789`);
  the fill-to-compute barrier is present (`:1790-1802`), and the image-copy-to-
  compute barrier is present (`:1806-1817`). The shared-memory reduction starts
  after a barrier (`image_checksum.comp:46-58`), and the four atomics are issued
  after the reduction (`:60-67`).
- Dispatch is `ceil(width*height/256)` (`shader_probe.cpp:1823-1824`). The shader
  guards `index < pixels.length()` (`:49-50`); `LoadCapturedDraw` enforces
  `rtv_before.size() == width*height*4` (`:938-943`), so for the reviewed capture
  the guard equals the pixel count exactly. Padding invocations add zero.
- Integer addition over `uint32` is associative/commutative modulo 2^32, so the
  arbitrary workgroup atomic order does not change the result. The normal run was
  reproducible across two separate runs (normal and validation) with the same
  `253801eb...` value.

Independent check: I reimplemented the CPU reduction in Python from the constants
above and computed it directly over `%TEMP%\vultra-20mtd-draw1-final\rtv_after.bin`
(8,294,400 bytes). The result was:

```
253801eb904e01153e44ac6396e10102
```

which is exactly the GPU value in the evidence and in my live run. **The GPU
checksum matches the CPU reference bit-for-bit on this hardware and capture.**

Residual: the GPU values are compared only as the final four sums, not per-pixel
intermediates; the magenta GPU value (`0a417992...`) has no CPU reference file
because the magenta capture's `rtv_after.bin` is the normal image and only its
`texture.bin` is changed. The magenta run is validated by the changed Present,
not by an independent CPU reduction of a magenta reference.

### 2. Full-frame readback removal

The ABI-3 helper does **not** create the host-visible full-frame `readback` buffer
when `gpu_checksum_output != nullptr` (`shader_probe.cpp:1091-1098`), does not
copy the image to a host-visible buffer (the only ABI-3 `vkCmdCopyImageToBuffer`
targets `checksum_source`, a device-local buffer, `:1803-1805`), and does not
populate `result.pixels` (`:1908-1919`). The only ABI-3 host read is 16 bytes
(`checksum_readback`, `:1248-1251`, `:1837-1840`). The proxy compares the returned
four sums against `expected_gpu_checksum`, which is computed once from
`rtv_after.bin` at load (`device_wrapper.hpp:1751-1757`), not from a GPU readback.
No proxy full-pixel comparison is performed in this path.

The ABI-1/ABI-2 paths still contain the full-frame `vkCmdCopyImageToBuffer` and
`result.pixels.assign` (`:1841-1844`, `:1920-1923`), and the proxy deliberately
falls back to them (see below). This is the precise sense in which the change is
"no full-frame CPU readback" but not "zero readback".

### 3. Fallback behavior

- Missing ABI-3 export or helper ABI < 3: `live.shared_gpu == nullptr` /
  `abi_version < 3` skips the GPU branch and calls the ABI-2 shared export
  (`device_wrapper.hpp:2049-2077`, `:2078-2109`). ABI-2 failure then reaches the
  ABI-1 CPU live render (`:2271-2286`).
- ABI-3 helper failure (resource creation, submit, readback): logs
  `live-render-shared-gpu-failed` plus the helper error, then falls through to
  ABI-2 (`:2068-2077`, `:2078-2109`).
- GPU checksum mismatch: logs `live-render-shared-mismatch` and
  `live-render-shared-status=mismatch`, sets `ok = false`, and **skips the ABI-2
  shared call** (`:2061-2067`, `:2078`), so no shared `CopyResource` is issued and
  the caller does not emit `replace-shared-upload`/`replace-skip`. The caller logs
  `live-render-shared-fallback` and runs the CPU live path
  (`:2267-2286`); if that CPU gate also mismatches, the real draw runs.
- Mutex/query/copy failures after a passing checksum: no copy is issued, or an
  issued-but-unconfirmed copy returns `Unverified` and becomes a safe skip
  (`:2120-2204`). This is unchanged T-103 behavior.

Markers are distinguishable: `live-render-shared-mode=gpu-checksum` versus
`cpu-checksum`, `live-render-shared-gpu-failed` versus
`live-render-shared-failed`, and `status=ok|control|mismatch|unverified|failed`.
One nuance worth documenting: a GPU checksum mismatch forbids a *shared* upload,
but the subsequent CPU live path can still upload and skip if its own checksum
passes. The archived magenta-without-control run happens to fail both gates, so
its "does not upload/skip" result is test-specific, not a general rule.

### 4. Resource lifetime and cleanup

The checksum shader module, descriptor set layout, pipeline layout, pipeline,
descriptor pool, descriptor set, source/result/readback buffers are all declared
before the `cleanup` lambda and destroyed in it (`shader_probe.cpp:1170-1230`).
Every checked failure return in the new block calls `cleanup()` before returning,
and the success path reads the 16 bytes and then calls `cleanup()` (`:1907-1927`).
`DestroyBuffer` is null-safe and unmaps before freeing (`src/vulkan/device.cpp:200-216`).
The descriptor set is released with its pool. The command-buffer/fence failure
path also calls `cleanup()` (`:1898-1906`). The remaining exception-unwind gap is
L5/T-102, and the helper module itself is still loaded once and not freed (K-050),
both pre-existing.

Live runs showed no proxy/game/DXBC/BGRA leftovers after cleanup (below). I did
not observe a leak or a use-after-free in the new path; the only Vulkan error was
H1.

### 5. Keyed mutex / copy semantics

`git diff 66ea644 4bb7ac9 -- src/translate/device_wrapper.hpp` shows the
`AcquireSync(1)`, event-query-before-copy, `CopyResource`, `ReleaseSync(0)` and
post-copy status block are not changed; only helper selection/checksum handling
before that block changed. The new GPU work is submitted inside the same
keyed-mutex acquire/release submission as the shared image copy
(`shader_probe.cpp:1886-1898`), so the keyed-mutex contract is the accepted T-103
one. Live runs reported `keyed_mutex=used`, `replace-shared-upload`,
`replace-skip` in normal/control and no shared copy in the mismatch run. No
regression observed.

### 6. Evidence honesty

The docs are mostly explicit that the 16-byte readback and captured-resource host
uploads remain and that literal zero-readback is T-107
(`BENCHMARKS.md:1296-1303`, evidence txt/json, ADR-045, K-052, TASKS T-105/T-107).
The exceptions are the unqualified "no full-frame CPU readback" statements and
the `cpu_full_frame_readback: false` JSON field (M1) and the false validation
claim (H2). The GPU checksum is described as a four-sum hash, not an encrypted
digest, and the evidence notes the RTX 5060-only in-game scope. Those parts are
honest.

### 7. Tests

`build\bin\vultra_tests.exe` -> **69 tests, 0 failures**; CTest -> **1/1 passed**.
The new `gpu_checksum_cpu_reference` test (`tests/vultra_tests.cpp:2431-2447`)
passes determinism, mismatch and invalid-size checks; the ABI test
(`:2585-2635`) checks export presence and version 3 and null/missing-capture
rejection. No test exercises the compute shader or a valid shared handle. That is
T-106, and M2 recommends the concrete additional cases.

### 8. Security/compatibility

Same-adapter/same-driver only, caller-owned keyed-mutex NT handle imported as
`D3D11_TEXTURE`, LUID selection, one 1920x1080 RGBA8 typeless-27/UNORM-28 game
target. No DRM/anti-cheat bypass, no system modification, no kernel driver, no
new persistence or network behavior. The helper path is still an unsigned,
unallowlisted absolute-path DLL (K-050) and the new export only adds a checksum
output pointer; the trust model is unchanged. The 256-wide workgroup is the only
new portability assumption (L1). The 16-byte readback remains, so this is not a
zero-readback or cross-GPU claim.

## Runs in this review

Build was already up to date with `4bb7ac9`:

```
<VS>\...\CMake\bin\cmake.exe --build build
  -> ninja: no work to do
build\bin\vultra_tests.exe
  -> 69 test(s), 0 failure(s)
<VS>\...\CMake\bin\ctest.exe --test-dir build --output-on-failure
  -> 1/1 tests passed
```

Independent CPU reduction:

```
python reimplementation of gpu_checksum.hpp over
%TEMP%\vultra-20mtd-draw1-final\rtv_after.bin (8,294,400 bytes)
  -> 253801eb904e01153e44ac6396e10102
```

Live normal run (20 Minutes Till Dawn, 8 s, staged proxies, RTX 5060, raw frame
captured, sampled, then deleted):

```
live-render-abi=3
live-render-shared-mode=gpu-checksum
live-render-shared-gpu-checksum=253801eb904e01153e44ac6396e10102
live-render-shared-status=ok luid=00000000000104dc keyed_mutex=used
replace-shared-upload
replace-skip
samples (40,40), (960,540), (1880,1040) = (35,31,32,255)
```

Magenta control (`VULTRA_LIVE_RENDER_CONTROL=1`, magenta texture capture):

```
live-render-shared-mode=gpu-checksum
live-render-shared-gpu-checksum=0a4179920aa445ddfc11de1171c3b61d
live-render-shared-status=control luid=00000000000104dc keyed_mutex=used
replace-shared-upload
replace-skip
samples = (35,0,32,255)
```

Gate fallback (magenta capture, no control):

```
live-render-shared-mode=gpu-checksum
live-render-shared-gpu-checksum=0a4179920aa445ddfc11de1171c3b61d
live-render-shared-mismatch
live-render-shared-status=mismatch
live-render-shared-fallback
live-render-checksum=0x7da76a5755f46b25 size=8294400
live-render-mismatch
live-render-status=fallback
live-render-fallback
no replace-shared-upload / replace-skip
samples = (35,31,32,255)  (real draw ran)
```

Validation-enabled normal run (`VULTRA_LIVE_RENDER_VALIDATION=1`), with a DBWIN
listener capturing `OutputDebugString` because the capture log does not receive
Vulkan validation output:

```
live-render-shared-gpu-checksum=253801eb904e01153e44ac6396e10102
live-render-shared-status=ok luid=00000000000104dc keyed_mutex=used
replace-shared-upload
replace-skip
[Vulkan validation] vkCmdFillBuffer(): dstBuffer ... requires
VK_BUFFER_USAGE_2_TRANSFER_DST_BIT. (VUID-vkCmdFillBuffer-dstBuffer-00029)
```

This is H1/H2: the run's functional result still matches, but it is not
validation-clean.

Cleanup after the runs:

```
verify-cleanup.ps1
  -> cleanup-check=ok
     staged-proxies=0
     game-processes=0
     tracked-dxbc=0
     temp-bgra=0
```

The temporary raw BGRA files I used for the sample checks were deleted; no
proxies, game processes, DXBC files or raw frames remain.

## Recommendations

**Before T-105 is accepted (H1/H2):**

1. Add `VK_BUFFER_USAGE_TRANSFER_DST_BIT` to `checksum_result`
   (`src/translate/shader_probe.cpp:1244-1247`); rebuild and rerun the normal,
   magenta-control and fallback live runs. Validation must be clean on the same
   build.
2. Capture validation output to a file (or a log line the evidence can quote),
   expose the helper's effective validation state in the draw log, and archive the
   captured log. Correct the txt/json validation statements.
3. Correct the unqualified "no full-frame CPU readback" wording and the JSON
   `cpu_full_frame_readback` field to distinguish the ABI-3 success path from the
   ABI-2/ABI-1 fallbacks (M1).
4. Update K-050 and ARCHITECTURE (and the current-state part of PROJECT_STATE) to
   ABI 3 and the GPU checksum (M3).

**For T-106 (automated live-shared round-trip):**

- Extend the ABI test beyond null/missing-capture: create a typeless keyed-mutex
  D3D11 texture, call `VultraLiveRenderSharedGpu`, acquire key 1, read the
  allocation back through D3D11, compare it with `rtv_after.bin`, compare the
  helper sums with `ComputeGpuChecksum`, release key 0, and assert zero mismatch
  and zero validation errors.
- Add the compute-shader known-answer cases listed in M2, including a
  non-multiple-of-256 extent, a zero frame, and a one-word perturbation.
- Use this harness for the H1-style validation run and for the keyed-mutex
  acquire-timeout / wrong-LUID / wrong-format fault injection that T-106 already
  tracks.

**For T-107 (literal zero-readback):**

- Keep the current claim precise: the 16-byte gate readback and the captured
  VB/IB/UBO/texture/RTV-before host uploads remain, so T-105 is "no full-frame
  CPU readback", not zero-readback.
- If literal zero-readback is required, compare the reduction on-device (upload
  the expected four sums once and write a pass/fail flag) and make the
  shared-to-game copy conditional on a GPU-side predicate, or accept a small
  (4-16 byte) gate readback as the practical design. A persistent mapped gate
  still involves a host read and does not by itself satisfy "zero readback".
- Do not let T-107 remove the gate before T-106 proves the shared allocation
  round-trip and the fault-injection paths.

**Low-priority cleanup:** add the little-endian/workgroup-size comments (L1),
rename the ambiguous `game_processes` JSON field (L3), and split the helper timing
between GPU and fallback (L4). Keep the non-cryptographic checksum wording (L2)
and track the exception-unwind cleanup under T-102 (L5).
