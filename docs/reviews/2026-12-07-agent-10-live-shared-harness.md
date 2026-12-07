# Independent review — T-106 automated live-shared harness

- Reviewer: Agent 10 (Security / Compatibility / Review)
- Date: 2026-12-07
- Reviewed commit: `8d3d424` (implementation `6f5d6e9`)
- Scope: `src/benchmark/live_shared_harness.cpp`,
  `src/include/vultra/benchmark/live_shared_harness.hpp`, the
  `--translation-live-shared` / `--draw-capture-dir` / `--gpus` plumbing in
  `src/cli/main.cpp`, `tests/vultra_tests.cpp:2452-2482`, and
  `CMakeLists.txt:193`.
- Related docs read: `TASKS.md` (T-105/T-106/T-107), `BENCHMARKS.md`
  "Automated live-shared harness (T-106)" (`:1307-1334`), `COMPATIBILITY.md:51`,
  `README.md:165-171`, `HANDOFF.md:299-306`, and
  `docs/benchmarks/2026-12-07-live-shared-harness.{json,txt}`.

## Verdict

**Conditional acceptance.** The out-of-game ABI-3 round trip and the invalid
input rejection are implemented correctly and reproduce exactly on the RTX 5060,
RTX 3050 and AMD Radeon iGPU. The magenta capture is detected as a mismatch and
returns exit code 3. No Critical finding was found.

There is **one High** finding, but it is a scope/coverage gap rather than a
defect in the positive round trip: **T-106's "fault-injection" scope is not
met.** The harness exercises invalid inputs only; it does not force keyed-mutex,
query, copy-confirmation or device-loss failures. The evidence txt is honest
about this, but `TASKS.md:94` and `BENCHMARKS.md:1332-1333` still describe it
as a fault-injection harness/base while the runtime faults are absent. If the
coordinator narrows T-106 to "invalid-input harness", H1 drops to a Low
documentation finding and the harness can be accepted as experimental. Until
then, keep T-106 open.

## Finding summary

| ID | Severity | Finding |
|----|----------|---------|
| H1 | High (scope) | Only invalid-input coverage; no keyed-mutex/query/device-loss/copy fault injection |
| M1 | Medium | Negative cases pass on any failure; no specific error/status assertion; six-case count not enforced |
| M2 | Medium | `--validation` is silently ignored; no validation-layer evidence or report field |
| M3 | Medium | Harness does not record which Vulkan GPU the helper selected; wrong-LUID test is a no-match test, not a cross-adapter test |
| M4 | Medium | Helper ABI check accepts ABI > 3 and calls the ABI-3 function pointer |
| M5 | Medium | `--gpus` help text describes bridge modes only; live-shared DXGI index/default 0 is undocumented in `--help` |
| L1 | Low | Shared NT handle is never closed; `ReleaseSync` result ignored; `WAIT_ABANDONED` not handled |
| L2 | Low | No poison/known-initial-state check of the shared texture before the helper call |
| L3 | Low | Unit test covers only the success report by substring; no failure/default/mismatch cases |
| L4 | Low | Bad-format uses 99 instead of boundary formats 27/29; bad extent tests width+1 only |
| L5 | Low | `expected_size` multiplication is not overflow-checked |
| L6 | Low | `VULTRA_LIVE_RENDERER` accepts a relative path, unlike the proxy |
| L7 | Low | Report lacks validation status, helper GPU identity, capture/reference hashes and timing |

No Critical findings. H1 is the only High; M1-M5 are Medium; L1-L7 are Low.

## What the harness actually does

Confirmed by code inspection and by running it:

- It parses `manifest.txt` and requires `rtv_format=28`, then reads
  `rtv_after.bin` and checks its size against the manifest dimensions
  (`live_shared_harness.cpp:221-244`).
- It loads `d3d11.dll` explicitly from System32 with
  `LOAD_LIBRARY_SEARCH_SYSTEM32` (`:107-119`), creates a DXGI factory and the
  requested DXGI adapter, and records the adapter LUID (`:252-274`).
- It loads `vultra_live_render.dll`, requires the ABI-3 exports, and calls
  `VultraLiveRenderSharedGpu` with the capture directory, NT handle, extent,
  `dxgi_format=28`, LUID, `has_adapter_luid=1`, `keyed_mutex=1`
  (`:134-173`, `:337-339`).
- It creates a 1920x1080 `DXGI_FORMAT_R8G8B8A8_TYPELESS` texture with
  `D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE` and
  `D3D11_RESOURCE_MISC_SHARED_NTHANDLE |
  D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX`, matching the proxy's keyed-mutex and
  RT|SRV shape (`:300-310` vs `src/translate/device_wrapper.hpp:2009-2017`).
  The harness always uses typeless 27 and passes view format 28; the proxy
  preserves the captured target format (27, 28 or 29), so the harness does not
  exercise the typed-28/29 create variants.
- It acquires key 1, copies the shared allocation to a staging texture, maps it,
  and compares every visible byte with `rtv_after.bin` (`:350-384`,
  `CompareReference` `:176-197`). The helper acquires key 0 and releases key 1
  (`src/translate/shader_probe.cpp:1905-1920`); the harness's successful
  `AcquireSync(1)` is evidence that the helper released key 1.
- It compares the helper's four 32-bit GPU checksum values with
  `ComputeGpuChecksum(rtv_after.bin)` (`:345-348`).
- It reports `success` only when checksum, byte comparison and all negative
  cases pass (`:416-429`), and writes a JSON report with a note that this is not
  the in-game Present evidence and does not remove the T-107 readbacks
  (`:433-481`).

## Findings

### H1 — High (scope): fault injection is not implemented; only invalid-input coverage exists

**Locations:** `src/benchmark/live_shared_harness.cpp:392-414` (the complete
negative-case list), `docs/benchmarks/2026-12-07-live-shared-harness.txt:59-60`
(the admission), `TASKS.md:94` (the task title), `BENCHMARKS.md:1332-1333`.

The six cases are: null capture, missing capture, bad format (99), bad extent
(width+1), null handle, and an inverted LUID. These are argument/capture
validation, not runtime fault injection. The harness never:

- holds key 0 to force the helper's Vulkan `AcquireSync` to time out;
- tests `WAIT_ABANDONED` or a failed `ReleaseSync`;
- creates or fails the proxy's `D3D11_QUERY_EVENT` used before the shared-to-game
  `CopyResource` (`device_wrapper.hpp:2171-2194`);
- forces a `CopyResource`/query timeout and the `replace-shared-unverified`
  path;
- removes the D3D11 device or injects `VK_ERROR_DEVICE_LOST`;
- tests the proxy's `GetDeviceRemovedReason` branch (`device_wrapper.hpp:2210`);
- tests a missing helper export, an older/newer ABI, a missing Vulkan loader,
  a missing `VK_KHR_win32_keyed_mutex`, an import/allocation failure, or a
  cross-adapter handle.

The evidence txt is explicit: "It does not force keyed-mutex/query/device-loss
failures; those remain code-inspected and can be added to this harness later"
(`...txt:59-60`). That honesty is good, but it means T-106 as titled is not
complete. The prior T-105 review specifically asked T-106 for
"keyed-mutex acquire-timeout / wrong-LUID / wrong-format fault injection"
(`docs/reviews/2026-12-07-agent-10-gpu-checksum.md:426-428`) and for a
query/release failure test (`docs/reviews/2026-12-07-agent-10-game-live-shared.md:484`).

**Recommendation:** Either implement the fault injections, or rename T-106 and
the TASKS/BENCHMARKS wording to "invalid-input harness" and open a separate
task for runtime fault injection. Keep the evidence txt caveat either way. A
useful minimum set is: keyed-mutex key-0 contention/timeout, abandoned mutex,
ReleaseSync failure, helper ABI mismatch/missing export, device loss before and
after the helper, query creation/timeout and the unverified-copy branch, plus a
valid other-GPU LUID with a handle from the first GPU.

### M1 — Medium: negative cases accept any failure and do not enforce the six-case matrix

**Locations:** `live_shared_harness.cpp:199-210` (`passed = status == 0`),
`:392-414`, `:416-428`; helper status convention in
`src/translate/live_render.cpp:89-115`.

`VultraLiveRenderSharedGpu` returns only 0 (failure) or 1 (success), so the
harness cannot distinguish "bad format rejected" from "Vulkan loader missing",
"capture corrupt" or any other unrelated failure. `RunNegativeCase` records the
helper's error string but never asserts it. `missing-capture` uses the hard-coded
path `Z:\vultra-missing-capture`; a drive or path change can alter the reason.
`wrong-luid` is only a no-match test. If the adapter LUID were 0, the case is
skipped (`:409`) and `all_of` still succeeds, so the claimed 6/6 is not enforced.

**Recommendation:** Add distinct ABI status codes or assert expected error
substrings for each case; require exactly six cases and fail if one is skipped;
use a generated temp path for missing-capture; test formats 27 and 29 and
height+1/zero extents; add a cross-adapter case with a valid other-GPU LUID and
a handle created on the first GPU.

### M2 — Medium: `--validation` is ignored; no validation evidence

**Locations:** `src/cli/main.cpp:897-910` calls
`RunLiveSharedHarness(draw_capture_dir, gpu_index)` with no validation flag;
`live_shared_harness.cpp:214-215` has no validation parameter and `:337-339`
calls the helper without one; the helper reads
`VULTRA_LIVE_RENDER_VALIDATION` internally (`src/translate/shader_probe.cpp:2888-2896`);
the report has no validation fields (`live_shared_harness.cpp:433-481`).

I ran `--translation-live-shared ... --gpus 0 --validation`: exit 0, but the
JSON had no validation field and the helper log contained only loader/GPU/device
lines, no validation message or error. A user would reasonably expect
`--validation` to enable the Vulkan validation layer (the CLI help says so). The
T-105 follow-up asked for an H1-style validation run and zero validation errors;
the harness cannot currently demonstrate that. D3D11 debug-layer coverage is also
absent.

**Recommendation:** Pass `validation` into the harness, set/restore the helper's
validation environment for the call or extend the ABI, record
`validation_requested`, `validation_enabled`, `validation_note` and captured
messages in JSON, and run all three GPUs with validation. Optionally enable the
D3D11 debug layer under the same flag.

### M3 — Medium: helper GPU identity is not recorded; wrong-LUID is shallow

**Locations:** `live_shared_harness.cpp:259-274` (DXGI adapter and LUID),
`:409-414` (inverted LUID), `:433-481` (no helper GPU fields); helper selection
in `src/translate/shader_probe.cpp:1045-1060`.

The report's `gpu_name` and `luid` come from DXGI, not from the Vulkan device the
helper actually used. The inverted LUID matches no Vulkan `deviceLUID` on this
machine, so the helper fails at device selection before importing the handle.
That proves the
selection filter rejects a nonexistent LUID, but not that a valid non-default
LUID selects that GPU, and not that a handle from a different adapter is
rejected at import.

My manual `VULTRA_LIVE_RENDER_LOG` runs did show the correct selection
(`--gpus 0` -> RTX 5060, `--gpus 1` -> RTX 3050, `--gpus 2` -> AMD Radeon), so
this run is fine. The harness itself does not capture that provenance.

**Recommendation:** Extend the helper result or log with the selected Vulkan
device name/LUID and record it in the JSON. Add a cross-adapter negative:
create the texture on adapter A, call the helper with adapter B's valid LUID, and
require a specific import/selection failure. Require the wrong-LUID case to
assert its "no usable Vulkan GPU matches..." error.

### M4 — Medium: ABI > 3 is accepted with the ABI-3 signature

**Location:** `live_shared_harness.cpp:168-171`.

`if (version() < 3)` accepts ABI 4 and later, then calls
`VultraLiveRenderSharedGpu` through a function pointer typed with the ABI-3
signature. The proxy rejects `abi_version > 3`
(`src/translate/device_wrapper.hpp:1919`). A future helper with a changed
signature could corrupt the stack or checksum buffer.

**Recommendation:** Require exactly 3 (or a compatible range only if the ABI
explicitly negotiates the signature) and mirror the proxy's check. Add a fake
DLL/ABI test.

### M5 — Medium: `--gpus` help does not describe live-shared semantics

**Locations:** `src/cli/main.cpp:73`, `:112`, `:136-137`, `:897-902`.

The harness correctly interprets `--gpus` as a **DXGI adapter index** and
defaults to 0 when omitted (`:902`). The CLI help says "GPU indices for bridge
modes (default: first two usable ...)" and never says live-shared accepts one
DXGI index or defaults to 0. README/TASKS/BENCHMARKS/COMPATIBILITY say
`dxgi-index`, but a user reading `--help` can easily pass a Vulkan index. On this
machine DXGI and Vulkan order happen to agree (0=5060, 1=3050, 2=AMD); that is
not guaranteed. `--gpus 3` selected the Microsoft Basic Render Driver and failed
with exit 3, which is a useful illustration of the index space.

**Recommendation:** Update the usage/help text to state "live-shared: one DXGI
adapter index, default 0"; print the DXGI index/name/LUID mapping; consider a
separate option or an `adapter_api` field in JSON. Keep the at-most-one check.

## Low findings

### L1 — Shared NT handle is not closed; release result is ignored

`CreateSharedHandle` at `live_shared_harness.cpp:326-328` has no matching
`CloseHandle` on any path. The process exit reclaims it, so this is not a
system-wide leak, but it does not meet "cleanup on every path" and differs from
the proxy (`device_wrapper.hpp:2208`). `ReleaseSync(0)` at `:385` ignores the
result; `AcquireSync` at `:357` accepts only `S_OK`, not `WAIT_ABANDONED`
(the proxy handles abandoned at `device_wrapper.hpp:2148-2153`). Add an RAII
handle wrapper, check `ReleaseSync`, and handle `WAIT_ABANDONED` as acquired
while logging it.

### L2 — No poison/known-state check

The shared texture is created at `:300-317` and handed straight to the helper;
its contents before the helper call are undefined. If the helper wrote nothing
and the allocation happened to contain the reference bytes, the readback could
pass. Clear the texture to a known poison pattern before the call and record a
pre-call hash, or read it back once before the helper and require a difference.
The magenta control proves the helper can write a different image, but it does
not prove the positive run started from a known state.

### L3 — Unit test is shallow

`tests/vultra_tests.cpp:2452-2482` builds only a successful result and checks
six substrings. It does not test the failure/default report, `outcome=failed`,
a `negative_cases` entry with `passed=false`, nonzero `max_delta`/
`mismatched_bytes`, `gpu_index`, `luid`, `keyed_mutex`, the note/T-107 caveat,
or JSON parse round-trip. Add a failure report test, a default-values test, a
nonzero-mismatch test and a round-trip parse; ideally test `RunNegativeCase`/
`CompareReference` as helpers.

### L4 — Negative-case boundary choices are narrow

`bad-format` uses 99 (`:400-402`), not the realistic boundary values 27
(typeless) and 29 (SRGB). `bad-extent` tests only width+1 (`:403-405`), not
height+1, zero, or a valid format with a mismatched capture. The positive path
also only exercises a typeless-27 texture, not the typed-28/29 texture the proxy
can create. Add those cases.

### L5 — Size multiplication is not overflow-checked

`expected_size = size_t(width) * height * 4` at `:238-240` can wrap for extreme
manifest values. D3D11 creation is likely to reject the texture first, so this is
not an observed OOB, but use a checked multiply and cap dimensions (for example
16384) before allocating.

### L6 — Relative helper DLL path is accepted

`LiveHelper::Load` at `:136-155` accepts `VULTRA_LIVE_RENDERER` as-is and calls
`LoadLibraryW`; a relative path uses the default search order. The proxy
explicitly requires an absolute path (`device_wrapper.hpp:1890-1897`). Enforce
an absolute path (or use the exe-directory default only) and optionally
`LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR`.

### L7 — Report is missing provenance fields

The JSON at `:433-481` lacks validation status, helper-selected GPU, capture/
reference/texture hashes, helper elapsed time, adapter flags (software/remote)
and handle/ReleaseSync cleanup fields. These would make the evidence easier to
reproduce and audit.

## Answers to the review questions

1. **Does it call ABI-3 and verify the shared allocation byte-for-byte?**
   Yes. It loads `VultraLiveRenderSharedGpu`, creates a typeless 27 keyed-mutex
   texture with the same flags as the proxy, passes the view format 28 and the
   exact LUID, acquires key 1, copies to staging, maps and compares every visible
   byte with `rtv_after.bin`, and compares the helper GPU checksum with the CPU
   reduction. The one cleanup defect is the unclosed NT handle; ComPtrs and the
   module destructors release the D3D11/Vulkan resources.

2. **Negative cases: are they meaningful, can a wrong LUID accidentally
   succeed, are errors propagated, does the harness continue?**
   All six requested cases are present and rejected on this machine. The wrong
   LUID (all bits inverted) does not match any Vulkan device here and fails with
   a specific no-match error (a collision with another real GPU LUID is
   theoretically possible, but would make the negative fail rather than pass).
   It is not a valid-other-GPU/cross-adapter
   test, and it is skipped if the adapter LUID is 0. Any helper failure counts
   as a pass; the error strings are recorded but not asserted. Positive errors
   are propagated into `result.error`; negative errors are in each case entry.
   The harness continues through all negative cases and fails the overall result
   if any case was not rejected. The top-level error for a negative failure is
   generic, but the JSON contains the details.

3. **CLI plumbing.** Mode conflicts are correct: live-shared counts as a
   translation mode, cannot be combined with bridge/present/benchmark modes, and
   `--draw-capture-dir` is accepted only with draw-replay or live-shared.
   `--gpus` accepts at most one index and defaults to DXGI adapter 0; it is a
   DXGI index, not a Vulkan index. The `--help` text does not say this. Capture
   validation is good: manifest/format 28/exact `rtv_after.bin` size; missing
   capture and unsupported format return 2. JSON/exit codes are 0 success, 2
   setup/unsupported/report-write, 3 mismatch/helper/negative failure; all were
   observed.

4. **Test/schema.** The report test is a basic serialization smoke test, not a
   schema test: it covers only the success path, by substring, with one
   negative case and no defaults or failure fields. Add failure/default/
   mismatch tests and parse the JSON.

5. **Evidence honesty.** The exact checksums and zero mismatch on all three GPUs
   reproduce. The magenta capture is detected (`0a417992...` vs `253801eb...`,
   2,073,600 bytes, max delta 31, exit 3). The out-of-game caveat is in
   BENCHMARKS and README; the T-107 caveat (16-byte gate readback and
   captured-resource host uploads remain) is in the evidence txt, the JSON note,
   README and COMPATIBILITY. Two wording
   issues remain: "fault-injection" in TASKS/BENCHMARKS is not qualified, and the
   harness's own full-frame staging readback should be explicitly labeled
   test-only so it is not confused with the production ABI-3 zero-full-frame-
   readback claim. "All pixels differ" is consistent with
   `mismatched_bytes=2,073,600` (one byte per pixel), but the field is bytes, not
   pixels; keep the wording precise.

6. **Security/compatibility.** D3D11 is dynamically loaded from System32 with
   `LOAD_LIBRARY_SEARCH_SYSTEM32`; no system modification, proxies, game process,
   DRM/anti-cheat interaction or raw output is involved. Helper default path is
   the executable directory; the relative `VULTRA_LIVE_RENDERER` override is a
   minor DLL-search concern. Same-adapter is enforced through the DXGI LUID and
   the helper's Vulkan LUID filter; a valid other-GPU LUID with a handle from the
   first GPU is not tested. `CreateDXGIFactory1` is statically imported, so a
   staged `dxgi.dll` in the search path is a theoretical concern, not observed
   (the build directory contains `vultra_dxgi_proxy.dll`, not `dxgi.dll`).

7. **Fault injection — explicit answer.** **Only invalid-input coverage exists.**
   The harness does not inject keyed-mutex acquire timeout/abandoned/release
   failure, query creation/timeout, shared-copy failure, device loss, helper ABI
   mismatch, missing extension/import failure, or a valid cross-adapter LUID.
   The evidence txt says so. T-106's fault-injection scope is therefore **not
   fully met**.

## Evidence of runs

All commands were run from the repository root on 2026-12-07.

### Build, tests and CTest

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\build.ps1 -Configuration Release
.\build\bin\vultra_tests.exe
& "C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe" --test-dir .\build --output-on-failure
```

- Release build at `8d3d424a983d`, 50 targets rebuilt, warnings-as-errors, no
  warnings or errors.
- `vultra_tests`: **70 test(s), 0 failure(s)**.
- CTest: **1/1 passed**.

### Positive round trip

```powershell
foreach ($gpu in 0,1,2) {
  .\build\bin\vultra_bench.exe --translation-live-shared `
    --draw-capture-dir "$env:TEMP\vultra-20mtd-draw1-final" --gpus $gpu `
    --json "$env:TEMP\vultra-t106-review-gpu$gpu.json"
}
```

| GPU index | DXGI adapter | LUID | Helper checksum | CPU checksum | Mismatched bytes | Max delta | Keyed mutex | Exit |
|---:|---|---|---|---|---:|---:|---|---:|
| 0 | NVIDIA GeForce RTX 5060 | `00000000000104DC` | `253801eb904e01153e44ac6396e10102` | same | 0 | 0 | true | 0 |
| 1 | NVIDIA GeForce RTX 3050 | `0000000000013D75` | `253801eb904e01153e44ac6396e10102` | same | 0 | 0 | true | 0 |
| 2 | AMD Radeon(TM) Graphics | `0000000000016617` | `253801eb904e01153e44ac6396e10102` | same | 0 | 0 | true | 0 |

Each run reported `outcome=validated`, `success=true`, `checksum_match=true`,
`reference_match=true`, and six negative cases rejected. Manual
`VULTRA_LIVE_RENDER_LOG` runs confirmed the helper created the logical device on
the matching GPU (RTX 5060 for 0, RTX 3050 for 1, AMD Radeon for 2).

### Magenta control

```powershell
.\build\bin\vultra_bench.exe --translation-live-shared `
  --draw-capture-dir "$env:TEMP\vultra-20mtd-live-magenta" --gpus 0 `
  --json "$env:TEMP\vultra-t106-review-magenta.json"
```

- Exit code **3**, `outcome=failed`, `success=false`.
- Helper checksum `0a4179920aa445ddfc11de1171c3b61d`; CPU checksum
  `253801eb904e01153e44ac6396e10102`.
- `mismatched_bytes=2073600`, `max_delta=31`, `reference_match=false`,
  `checksum_match=false`; all six negative cases still passed.
- `rtv_after.bin` SHA-256 is identical between the normal and magenta captures
  (`17705F08385870D0BF6B251476E2948A08BE0223559858B43ECECE2BC93ED020`); only
  `texture.bin` differs (`8667E718...` normal, `708FC953...` magenta). This
  confirms the control is a changed render, not a changed reference.

### Failure and CLI paths

| Invocation | Exit | Observed outcome |
|---|---:|---|
| Missing capture directory | 2 | `setup-failed`, `could not read capture manifest` |
| Temp copy with `rtv_format=27` | 2 | `unsupported`, `harness currently supports R8G8B8A8_UNORM captures` |
| `VULTRA_LIVE_RENDERER` set to a missing DLL | 2 | `setup-failed`, `could not load vultra_live_render.dll` |
| `--gpus 0,1` | 2 | `--translation-live-shared accepts at most one DXGI adapter index` |
| live-shared + draw-replay | 2 | translation modes cannot be combined |
| live-shared without `--draw-capture-dir` | 2 | requires `--draw-capture-dir <dir>` |
| `--gpus 3` (Basic Render Driver) | 3 | `no usable Vulkan GPU matches the D3D11 adapter LUID` |

### Validation and cleanup

- `--validation` run: exit 0; JSON had no validation field; helper log had no
  validation messages. This is finding M2.
- `scripts/verify-cleanup.ps1`: `cleanup-check=ok`,
  `staged-proxies=0`, `game-processes=0`, `tracked-dxbc=0`, `temp-bgra=0`.
- The harness produced no proxies, game processes, DXBC or raw BGRA. The `.dxbc`
  files that pre-exist under `%TEMP%` from earlier work (for example
  `vultra-negative-vs.dxbc`) were not created by this harness and were left
  untouched. Review scratch files under `%TEMP%\vultra-t106-review-*` were
  removed; the pre-existing capture directories were not modified.

## Evidence honesty and T-107

The archived evidence is accurate for the tested path: all three GPUs return the
exact CPU checksum and a byte-exact shared allocation, and the magenta capture is
detected. The docs correctly say this is out-of-game and not a replacement for
the in-game Present evidence (`BENCHMARKS.md:1316-1334`, `README.md:165-171`,
`src/include/vultra/benchmark/live_shared_harness.hpp:42-49`). The 16-byte gate
readback and captured-resource host uploads are explicitly kept open as T-107
(evidence txt `:56-58`, JSON `note`, `README.md:203-207`,
`COMPATIBILITY.md:50`, `TASKS.md:93,127`). The harness's own full-frame staging
readback is a test verification, not a production path; labeling it test-only
would prevent a misreading of the zero-readback claim.

## Recommendations (prioritized)

1. **Resolve the T-106 scope.** Implement the runtime fault injections above, or
   narrow T-106 and the TASKS/BENCHMARKS wording to invalid-input coverage and
   open a separate fault-injection task. Keep the evidence txt caveat.
2. **Add validation support and evidence.** Forward `--validation`, record
   `validation_requested`/`enabled`/`note`, capture validation messages, and run
   all three GPUs with validation.
3. **Strengthen negative cases.** Assert specific errors/status codes, require
   six cases, use generated temp paths, test formats 27/29, add height/zero
   extents, add a valid other-GPU LUID/cross-adapter case, and add keyed-mutex
   timeout/abandoned/release-failure cases.
4. **Clean up lifetime and ABI handling.** Close the shared handle on every
   path, check `ReleaseSync`, handle `WAIT_ABANDONED`, and require exactly ABI 3.
5. **Add provenance and poison.** Record the helper-selected Vulkan GPU; poison
   the shared texture before the helper call; add capture/reference hashes and
   timing to the report.
6. **Fix CLI help and test coverage.** Document the DXGI index/default 0 in
   `--help`; add failure/default/mismatch JSON tests and a JSON round-trip.

## Review scope and limitations

- I did not modify implementation files; this review file is the only repository
  output.
- I did not run the in-game proxy or a game process; T-106 is out-of-game by
  design. The proxy's query/copy/device-loss paths were inspected, not exercised.
- I did not force a keyed-mutex timeout, query failure or device loss; the
  harness has no mechanism to do so.
- The exact positive results are specific to this machine, the 20 Minutes Till
  Dawn draw capture, and the current NVIDIA/AMD drivers. They do not establish
  broader game compatibility or a performance result.
