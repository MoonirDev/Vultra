# Agent 10 follow-up review — shared-texture live upload (T-103)

Date: 2026-12-07
Reviewer: Agent 10 (independent)
Reviewed state: `abaab33` ("Refresh shared live-upload evidence after review fixes"),
implementation `f02ce7b` ("Address shared live-upload review findings"). The code is
identical between the two commits: `git diff f02ce7b abaab33 -- src tests shaders
CMakeLists.txt` is empty; `abaab33` changes documentation and evidence only. I did
not modify implementation files and did not commit. The only file I added is this
review.

## Verdict

The conditional acceptance in
`docs/reviews/2026-12-07-agent-10-game-live-shared.md` can now be treated as
**accepted-experimental for the shared-upload partial**. **No Critical or High
finding remains.** M1, M2, M3, M5 and the typeless-27/UNORM-28 part of M6 are
verified fixed. M4 remains open as **T-106** (automated valid-handle/fault-injection
harness), and **T-105** remains open: the helper still performs a full 8,294,400-byte
CPU readback to compute the checksum. This is therefore an acceptance at the
one-draw experimental label, not a zero-readback or production claim.

## M1-M6 verification

| Item | Status | Evidence |
|---|---|---|
| M1 — release only after a successful acquire | **Fixed** | `RenderLiveDrawShared` sets `mutex_acquired` only when `AcquireSync(1, 5000)` returns `S_OK` (`src/translate/device_wrapper.hpp:2065-2085`); `ReleaseSync(0)` is guarded by `mutex_acquired` (`:2113-2121`). `Release()` is still called on the COM interface after a failed acquire, which is correct. Residual Low: `WAIT_ABANDONED` is treated like a failure and not released. |
| M2 — query before copy; unconfirmed copy is a safe skip; release failure does not invalidate a confirmed copy | **Fixed (code-verified; not fault-injected)** | The event query is created at `:2086-2097`, before `CopyResource` at `:2101`. `copy_issued`/`copy_confirmed` distinguish issued from confirmed; an unconfirmed copy returns `SharedLiveResult::Unverified` (`:2137-2140`), and the caller logs `replace-shared-unverified` and sets `shared_uploaded`, so it skips instead of falling back over a possibly modified target (`:2200-2205`). A `ReleaseSync` failure only logs `live-render-shared-release-failed`; the success status is still tied to `copy_confirmed && device_ok` (`:2113-2135`). The Unverified, query-timeout and release-failure paths were inspected in code, not forced with a fault-injection test (that is T-106). Note that the Unverified path still reaches `HookDrawIndexed`'s `replace-skip`, so consumers must require `replace-shared-upload` as well; the docs already define that pair. |
| M3 — final status after the copy; mandatory markers; LUID/keyed-mutex | **Fixed** | The final `live-render-shared-status` is emitted at `:2128-2134`, after the copy, `ReleaseSync`, and resource cleanup. It includes `luid=%016llx` and `keyed_mutex=used`. Normal/control logs contain `replace-shared-upload` (`:2198`) and `replace-skip` (`:1478`); the docs define that pair as the mandatory success markers. Minor nit: the mismatch path emits `status=mismatch` and then `status=failed`, so there are two status lines (the last is `failed`). |
| M4 — automated valid-handle test | **Still open (T-106)** | `tests/vultra_tests.cpp:2569-2618` still covers only the ABI 2 export, null arguments and a missing capture with a bogus handle. TASKS `T-106` is on the board with the exact round-trip/fault-injection work, and T-103 says M4 remains T-106. It is not claimed fixed. |
| M5 — K-050/PROJECT_STATE ABI-2 wording | **Fixed** | K-050 now describes ABI 2 and the shared path, with the CPU/shared distinction and the mandatory markers (`KNOWN_ISSUES.md:436-473`). `PROJECT_STATE.md:139` says "ABI 1 at the time; helper now ABI 2", which is historical, not a current-state claim. No stale "ABI 1" current-state claim remains. |
| M6 — typeless 27 imported as Vulkan UNORM 28 on all three GPUs | **Fixed for the probe; in-game scope still RTX 5060** | `--bridge-d3d11-texture-typeless` creates `DXGI_FORMAT_R8G8B8A8_TYPELESS` and imports it as `VK_FORMAT_R8G8B8A8_UNORM` (`src/benchmark/d3d11_texture_share.cpp:35, 324-325`). I ran it on all three GPUs: RTX 5060, RTX 3050 and the AMD Radeon iGPU all reported `outcome=validated`, `mismatched_pixels=0`, `keyed_mutex_used=true`, `external_memory_importable=true`, `dedicated_only=true`. Evidence is archived in `docs/benchmarks/2026-12-07-d3d11-vulkan-typeless-shared-texture.{json,txt}`. The in-game live path is explicitly documented as RTX 5060 only in `COMPATIBILITY.md:49`, K-052, BENCHMARKS, the evidence JSON/TXT, README and `docs/GOAL_STATUS.md`. |

## Runs in this follow-up

Build and tests:

```
powershell -ExecutionPolicy Bypass -File .\scripts\build.ps1 -Configuration Release
  -> success (MSVC /W4 /WX; vultra_live_render.dll rebuilt)

build\bin\vultra_tests.exe
  -> 68 test(s), 0 failure(s)

<VS>\...\CMake\bin\ctest.exe --test-dir build --output-on-failure -C Release
  -> 1/1 tests passed
```

The binary reports `abaab33f5cc9` (not dirty). The reviewed code is identical to
`f02ce7b`.

Offline baseline:

```
vultra_bench --translation-draw-replay --draw-capture-dir %TEMP%\vultra-20mtd-draw1-final
  -> rendered_checksum=0xd3bee66eb0f86325 reference=0xd3bee66eb0f86325
vultra_bench ... --draw-capture-dir %TEMP%\vultra-20mtd-live-magenta
  -> rendered_checksum=0x7da76a5755f46b25 (reference 0xd3bee66eb0f86325; expected modified control)
vultra_bench ... --draw-capture-dir %TEMP%\vultra-20mtd-draw1-final --validation
  -> rendered_checksum=0xd3bee66eb0f86325, validation_enabled=true, no validation errors
```

Typeless probe (this follow-up, Release build):

| GPU index | GPU | dxgi_format | Vulkan format | mismatched | keyed_mutex_used |
|---:|---|---|---|---:|---|
| 0 | NVIDIA RTX 5060 | R8G8B8A8_TYPELESS | R8G8B8A8_UNORM | 0 | yes |
| 1 | NVIDIA RTX 3050 | R8G8B8A8_TYPELESS | R8G8B8A8_UNORM | 0 | yes |
| 2 | AMD Radeon(TM) Graphics | R8G8B8A8_TYPELESS | R8G8B8A8_UNORM | 0 | yes |

All three exited 0 with `outcome=validated`. The non-typeless
`--bridge-d3d11-texture` probe still reports `dxgi_format=R8G8B8A8_UNORM`,
`mismatched_pixels=0` on the RTX 5060, so the flag did not regress the typed
probe.

Live normal shared run (20 Minutes Till Dawn, 8 s, staged proxies, RTX 5060):

```
live-render-abi=2
live-render-shared-checksum=0xd3bee66eb0f86325 size=8294400
live-render-shared-status=ok luid=00000000000104dc keyed_mutex=used
replace-shared-upload
replace-skip
```

Present samples at `(40,40)`, `(960,540)`, `(1880,1040)` were all
`(35,31,32,255)`; Present SHA-256 `110EC964...4E9DFCA8` (run-specific; the
archived hash is `23823571...1888CD328`, as labelled).

Magenta control (`VULTRA_LIVE_RENDER_CONTROL=1`):

```
live-render-shared-checksum=0x7da76a5755f46b25 size=8294400
live-render-shared-status=control luid=00000000000104dc keyed_mutex=used
replace-shared-upload
replace-skip
```

Present samples were all `(35,0,32,255)`; Present SHA-256
`9BB8CAB9...DFE9BCC` (run-specific; archived `B05C79D8...D51DC76A`). The two raw
frames differed in 2,088,454 channel bytes, max channel delta 31 (the archived
count/max is 2,073,892/32); the count and hashes are run-specific because the
spinner phase differs. The sampled colour change is deterministic.

Gate fallback (same magenta capture without `VULTRA_LIVE_RENDER_CONTROL`):

```
live-render-shared-checksum=0x7da76a5755f46b25 size=8294400
live-render-shared-mismatch
live-render-shared-status=mismatch
live-render-shared-status=failed
live-render-shared-fallback
live-render-checksum=0x7da76a5755f46b25 size=8294400
live-render-mismatch
live-render-status=fallback
live-render-fallback
```

No `replace-shared-upload` or `replace-skip`; the real draw ran and the Present
returned to `(35,31,32,255)`. A shared copy that is issued but not confirmed is
documented and implemented as the `replace-shared-unverified` safe skip.

Magenta texture hash: the temporary control capture's `texture.bin` hashes to
`708FC95346ABFEB684225977F3F2BB0B6012FDEB47C80A884F7B46094C176768`, exactly the
value recorded in the evidence JSON/TXT.

Cleanup:

```
cleanup-check=ok
  staged-proxies=0
  game-processes=0
  tracked-dxbc=0
  temp-bgra=0
```

My raw BGRA files, temporary DXBC directories and temporary JSONs were deleted.
The game directory contains no `d3d11.dll`, `dxgi.dll` or
`vultra_live_render.dll`; no game, benchmark or test process remains. The
`temp-bgra=0` check ran without `-SkipTempBgra`, so it was a real check.

## Remaining findings

**No Critical or High findings.**

### Medium / open tasks

- **M4 / T-106 remains open.** There is no repository test for a valid
  typeless/keyed-mutex handle round-trip, and no fault injection for
  `AcquireSync`/query/`ReleaseSync` failures. The M2 Unverified path and the
  `ReleaseSync`-failure path are verified by code inspection only. T-106 is the
  correct tracking item; this follow-up does not claim it is fixed.
- **T-105 remains open.** The helper still reads the full 8,294,400-byte frame
  back to compute the FNV-1a checksum (`src/translate/shader_probe.cpp:2599`).
  The upload to the game RTV is GPU-side `CopyResource`, but the path is **not
  zero-readback**. BENCHMARKS, ADR-044, K-052, TASKS and the evidence JSON/TXT
  all say so honestly.

### Low findings / residuals

- **L1 gate provenance.** The proxy gates on the helper's CPU checksum of the
  internal render, not on a readback of the shared allocation. The previous
  review's out-of-game harness proved the shared allocation was byte-exact on the
  RTX 5060, but that harness is not yet a repository test. T-106/T-105 close this.
- **L2 validation mode.** The live helper still hardcodes validation off; no
  in-game validation-layer run exists. The offline replay validation run is clean.
- **L4 residual wording.** ADR-044, K-050 and K-052 now say a shared failure may
  fall back to a successful CPU live upload and that the real draw runs only if
  both fail. The evidence TXT path description still says "then tries the
  existing CPU live path, then the real draw" without the "only if the CPU path
  also fails" qualifier; update that sentence.
- **M3 minor status duplication.** The mismatch path logs
  `live-render-shared-status=mismatch` and then `live-render-shared-status=failed`.
  The mandatory success pair (`replace-shared-upload` + `replace-skip`) is
  unambiguous, but the duplicate status is noisy for log consumers.
- **L7 partial.** The magenta texture hash is now recorded and matches, but the
  capture-generation procedure is still manual; there is no script that recreates
  the magenta `texture.bin`.
- **Stale probe note.** The archived typeless JSON's per-run `note` (and
  `src/benchmark/d3d11_texture_share.cpp:721-723`) still says "the live renderer
  still copies through CPU until integration is validated separately". That
  contradicts the now-validated shared path. This is an evidence-consistency
  issue, not an M6 failure; the top-level scope and note are correct.
- **WAIT_ABANDONED.** `AcquireSync` returning `WAIT_ABANDONED` is treated as a
  failed acquire and the mutex is not released. `WAIT_ABANDONED` confers ownership
  unlike `WAIT_TIMEOUT`; the fresh-texture-per-call design makes this low risk, but
  it should be distinguished when T-106 adds fault injection.
- **`live-render-shared-release-failed`** is logged but not described in the
  docs. It is a diagnostic marker only; the confirmed copy still succeeds by
  design.

## Scope and limitations of this follow-up

I did not force a query timeout, an `AcquireSync` failure, a `ReleaseSync` failure
or a device loss; those paths are code inspection. I did not run the live helper
on the RTX 3050 or AMD iGPU; only the standalone typeless import probe covers
those GPUs. I did not run the in-game helper with the validation layer. I did not
test MSAA, mips, arrays, MRT, depth, a non-typeless target, a frame loop,
cross-adapter sharing or a protected title. The in-game evidence remains one
1920x1080 RGBA8 draw on the RTX 5060.

## Final verdict

**Accepted-experimental for the T-103 shared-upload partial; no Critical/High.**
The shared-upload code findings are addressed, the typeless-27/UNORM-28 probe is
exact on all three GPUs, and the updated markers/evidence reproduce. The
acceptance is explicitly limited: the helper still performs a full CPU checksum
readback (not zero-readback, T-105), the automated valid-handle harness remains
T-106/M4, and the in-game path is one draw on the RTX 5060 only. Keep the
experimental label and the zero-readback caveat until T-105 is completed; complete
T-106 before making broader correctness or compatibility claims.
