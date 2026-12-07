# Agent 10 follow-up review - GPU-side checksum reduction (T-105)

Date: 2026-12-07
Reviewer: Agent 10 (independent)
Reviewed state: `577e8af` ("Refresh GPU checksum evidence after validation fixes"),
implementation `b79ff78` ("Fix GPU checksum validation findings"). The source is
identical between the two commits (`git diff b79ff78 577e8af -- src tests shaders
CMakeLists.txt` is empty); `577e8af` changes `BENCHMARKS.md` and the two checksum
evidence files only. I did not modify implementation files and did not commit.
The only file I added is this review.

At review time the working tree also contained an uncommitted `ARCHITECTURE.md`
edit (the M3 wording correction) that I did not make or revert. It is not part of
`577e8af`; see M3 below.

## Verdict

**H1 and H2 are closed on this build. No Critical or High finding remains.
T-105 can be accepted as an experimental one-draw GPU-checksum gate, conditional
on committing the docs-only M1/M3 corrections below.** The GPU
reduction still matches the CPU reference exactly, the validation-enabled shared
run is VUID-clean, and normal/control/gate-fallback all reproduce. Two Medium
documentation residuals remain (M1 JSON/PROJECT_STATE qualification and M3
K-050/PROJECT_STATE/ARCHITECTURE wording). They do not invalidate the runtime
evidence, but the docs should not be called fully current until the small
docs-only fix lands; the committed `ARCHITECTURE.md` still has the M3 sentence.

This remains explicitly **not literal zero-readback**. The 16-byte gate readback
and the captured VB/IB/UBO/texture/RTV-before host uploads remain, so **T-107
stays open**. The automated GPU/live-shared correctness harness remains **T-106**.

## H1 - `TRANSFER_DST` on `checksum_result` (closed)

`src/translate/shader_probe.cpp:1260-1264` now creates `checksum_result` with
`STORAGE_BUFFER | TRANSFER_SRC | TRANSFER_DST`; the only `vkCmdFillBuffer` in the
new path is at `:1805`. There is no other fill on a buffer lacking
`TRANSFER_DST` (`rg vkCmdFillBuffer src` finds only this and the unrelated
host-memory bridge).

I ran the validation-enabled shared path with `VULTRA_LIVE_RENDER_VALIDATION=1`
and `VULTRA_LIVE_RENDER_LOG`:

```
live-render-abi=3
live-render-shared-mode=gpu-checksum
live-render-shared-gpu-checksum=253801eb904e01153e44ac6396e10102
live-render-shared-helper-ms=156
live-render-shared-validation=enabled
live-render-shared-status=ok luid=00000000000104dc keyed_mutex=used
replace-shared-upload
replace-skip
```

The helper log contained exactly the seven loader/instance/GPU/device-extension
lines, with **0 VUID and 0 `[ERROR]` lines**. That sink is demonstrably live (the
seven INFO lines were written through the same `log::Write` callback), so the
absence of the old `VUID-vkCmdFillBuffer-dstBuffer-00029` message is meaningful.
The checksum still equals the CPU reference `253801eb...`.

## H2 - validation evidence (closed)

`src/translate/device_wrapper.hpp:2130-2140` now emits
`live-render-shared-validation=enabled`, `=requested-unavailable` or `=disabled`
from the helper's effective state (`VultraLiveRenderLastValidationEnabled`,
`src/translate/shader_probe.cpp:34-43`, `:2755-2757`), not from the proxy capture
log. `src/translate/live_render.cpp:21-23` exports it. The helper log is created
by `InitializeLiveRenderLog()` from `VULTRA_LIVE_RENDER_LOG` in both ABI-2 and
ABI-3 shared entries (`shader_probe.cpp:2805`, `:2861`), before the Vulkan
instance is created.

The evidence txt/json now say validation messages go to the helper log and
`OutputDebugString`, not the proxy capture log (`...txt:94-101`, `...json:87-93`).
My independent run reproduced the archived claim: 7 helper-log lines, 0
VUID/ERROR, checksum `253801eb...`, `status=ok`, upload/skip. The prior
"no validation messages in the capture log" claim is no longer used as proof of
clean validation.

Residual (Low): the raw helper log is summarized in the JSON (line count and
`errors_or_vuid: 0`), not archived in the repository. The claim is now
reproducible from the documented method, and I reproduced it, but the actual log
file is still not part of the evidence set.

## Medium verification

| Item | Status | Evidence |
|---|---|---|
| M1 - no-full-frame wording qualified to ABI 3 | **Partial** | Prose is qualified in README (`:198-200`), CHANGELOG (`:229`), HANDOFF (`:295`), COMPATIBILITY (`:50`), TASKS T-105 (`:94`), the evidence txt (`:105-107`) and the JSON `scope` (`:7`). But `...json:102` still has unqualified `"cpu_full_frame_readback": false` in `common`, `...json:109` still says "The full-frame CPU checksum readback is gone" without the ABI-3 qualifier, and `PROJECT_STATE.md:142` says "No full-frame CPU readback" without mentioning the ABI-2 fallback. Add `abi3_full_frame_cpu_readback=false` / `abi2_fallback_full_frame_readback=true` (as originally recommended) and qualify those two notes. |
| M2 - CPU known-answer test | **Fixed (CPU)** | `tests/vultra_tests.cpp:2436-2439` now asserts `5c57aa82 86a95d5b ac67b046 eb6910d3` for the existing 16-byte vector. I reimplemented `gpu_checksum.hpp` in Python and got `5c57aa8286a95d5bac67b046eb6910d3` for the same vector and `253801eb904e01153e44ac6396e10102` for the normal `rtv_after.bin` (8,294,400 bytes). The GPU-shader known-answer/non-multiple/zero/one-word cases remain **T-106**. |
| M3 - ABI-2 stale wording | **Partial** | `KNOWN_ISSUES.md:444` still says "the helper still reads the frame back for the checksum (K-052)", false for ABI 3; `PROJECT_STATE.md:139` still says "helper now ABI 2". The reviewed commit `577e8af`'s `ARCHITECTURE.md:360-366` still says "The helper still reads the frame back ... not yet zero-readback (T-105)". The uncommitted working-tree ARCHITECTURE edit corrects that sentence and says the ABI-2 fallback still reads the full frame, but it must be committed. K-052 itself is correct. |

## Runs in this follow-up

Build/tests (Release):

```
cmake --build build
  -> ninja: no work to do (artifacts already at b79ff78; source identical in 577e8af)
build\bin\vultra_tests.exe
  -> 69 test(s), 0 failure(s)
ctest --test-dir build --output-on-failure
  -> 1/1 tests passed
```

Live runs (20 Minutes Till Dawn, 8 s, staged proxies, RTX 5060, raw first
Present captured, sampled, then deleted):

| Run | GPU checksum | CPU reference | Present samples `(40,40)/(960,540)/(1880,1040)` | Markers |
|---|---|---|---|---|
| Normal | `253801eb904e01153e44ac6396e10102` | `253801eb...` (exact) | `(35,31,32,255)` all | `abi=3`, `mode=gpu-checksum`, `helper-ms=141`, `validation=disabled`, `status=ok`, `replace-shared-upload`, `replace-skip` |
| Magenta control | `0a4179920aa445ddfc11de1171c3b61d` | no CPU reference (magenta capture's `rtv_after.bin` is the normal image) | `(35,0,32,255)` all | `mode=gpu-checksum`, `helper-ms=172`, `validation=disabled`, `status=control`, upload/skip |
| Gate fallback (magenta, no control) | `0a4179920aa445ddfc11de1171c3b61d` | n/a | `(35,31,32,255)` all (real draw ran) | `mode=gpu-checksum`, `mismatch`, `status=mismatch`, `helper-ms=141`, `validation=disabled`, `shared-fallback`, CPU `live-render-checksum=0x7da76a5755f46b25`, `live-render-mismatch`, `status=fallback`; no upload/skip |
| Validation | `253801eb904e01153e44ac6396e10102` | `253801eb...` (exact) | `(35,31,32,255)` all | `validation=enabled`, `helper-ms=156`, `status=ok`, upload/skip; helper log 7 lines, 0 VUID/ERROR |

Normal/control raw frames differed in 2,073,838 channel bytes, max channel delta
31 (run-specific spinner phase; the archived evidence records 2,073,624/max 32).
Present SHA-256 values in my runs were run-specific:
`D366FB38...61F13C` (normal), `057CE413...99CBE7` (control),
`65E724E2...2D93159` (gate fallback), `9774E51E...7B9AA4` (validation).

No run logged `live-render-shared-gpu-failed`, `live-render-shared-unverified`,
`capture_error`, or any VUID/ERROR. The gate-fallback run logged the expected
GPU mismatch and the CPU fallback mismatch, and the real draw reached Present.

## Cleanup

After deleting my temporary review directory (logs, raw `.bgra` frames and DXBC
capture directories from these four runs):

```
scripts\verify-cleanup.ps1
  -> cleanup-check=ok
     staged-proxies=0
     game-processes=0
     tracked-dxbc=0
     temp-bgra=0
```

No proxies, game processes, DXBC files or raw BGRA from these runs remain. The
pre-existing `%TEMP%\vultra-gpu-*-dxbc` directories from earlier implementation
runs were left untouched.

## T-106 / T-107 and remaining findings

- **T-106 remains open** (`TASKS.md:127`) and is still the automated valid-handle
  round-trip/fault-injection harness. Its text still mentions only
  `VultraLiveRenderShared` (ABI 2); update it to include
  `VultraLiveRenderSharedGpu`/`image_checksum.comp` and the validation log.
- **T-107 remains open** (`TASKS.md:128`). The docs do not claim literal
  zero-readback: the JSON has `"zero_readback": false`,
  `"gpu_checksum_readback_bytes": 16` and
  `"captured_resource_host_uploads": true`, and
  TASKS/BENCHMARKS/README/COMPATIBILITY point to T-107.
- **Medium M1 residual**: unqualified `cpu_full_frame_readback: false` in the JSON
  `common` block, the JSON closing note, and `PROJECT_STATE.md:142`.
- **Medium M3 residual**: K-050's "still reads the frame back" sentence,
  `PROJECT_STATE.md:139`'s "helper now ABI 2", and the stale ARCHITECTURE
  sentence still present in commit `577e8af` (the working-tree fix is uncommitted).
- **Low**: the JSON `common` block still contains `"game_processes": 4` while the
  cleanup result is `game-processes=0`; rename it to `game_runs`.
- **Low**: `InitializeLiveRenderLog()` opens with `std::ios::trunc` on every shared
  call. If `VULTRA_LIVE_RENDER_LOG` equals the proxy capture log it wipes the
  proxy markers; if ABI 3 fails and the proxy falls back to ABI 2 in the same
  process, the ABI-2 call truncates the ABI-3 log and can hide earlier validation
  messages. Document the distinct-path requirement and consider append or
  once-per-process initialization.
- **Low**: the validation marker is only emitted after a successful helper call
  and only when the new export exists; failed-helper runs have no marker.
- **Low**: the ABI test does not `GetProcAddress` the new
  `VultraLiveRenderLastValidationEnabled` export; add it to T-106.
- L1 (little-endian/workgroup-256 assumptions), L2 (non-cryptographic checksum
  wording) and L4/L5 (helper timing split/exception cleanup) remain as recorded in
  the prior review; no new regression observed.

## Recommendation

Accept T-105 as an experimental one-draw GPU-checksum gate with H1/H2 closed,
once the docs-only corrections below are committed. In that docs-only follow-up,
commit the ARCHITECTURE correction, fix K-050 and the PROJECT_STATE T-098 row,
qualify the JSON `common`/closing note and PROJECT_STATE row 142, and update the
T-106 row to cover the GPU checksum. Keep T-106 and T-107 open; do not describe
this path as literal zero-readback until T-107 lands.
