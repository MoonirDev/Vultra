# Agent 10 follow-up review — T-102 live-helper hardening

## Scope

Independent follow-up of the T-102 fixes in `e43adef` ("Fix sticky live-helper
ABI failure"), `54b77c8` ("Exercise comparison-sampler cleanup in live
harness"), and evidence refresh `e328d1b` ("Refresh T-102 evidence with 9-case
matrix"), at HEAD `e328d1b`. The reviewed build reports:

```
Vultra 0.1.0 (Release, build 2026-12-09T16:03:48Z 54b77c8aa747)
```

Reviewed:

- `src/translate/device_wrapper.hpp` — `LiveRendererState::ready`,
  `EnsureLiveRendererLoaded`, `RenderLiveDraw`, `RenderLiveDrawShared`.
- `src/benchmark/live_shared_harness.cpp` — helper path policy, the comparison
  capture case, and the 9-case matrix.
- `tests/CMakeLists.txt`, `tests/mock_live_render_bad_abi.cpp`,
  `tests/vultra_tests.cpp` — the bad-ABI sticky-failure regression test.
- `ARCHITECTURE.md`, `BENCHMARKS.md`, `CHANGELOG.md`, `DECISIONS.md` (ADR-054),
  `KNOWN_ISSUES.md` (K-050), `PROJECT_STATE.md`, `TASKS.md`, and the refreshed
  `docs/benchmarks/2026-12-09-live-shared-t102.{json,txt}` plus
  `docs/benchmarks/2026-12-09-live-shared-t102-helper.txt`.

The host is the Windows/MSVC Release build with Vulkan SDK 1.4.363; GPU 0 is
the RTX 5060, with the RTX 3050 and AMD iGPU also enumerated. The review covers
one 1920x1080 RGBA8 out-of-game ABI-3 harness draw, not in-game or frame-loop
performance. No source code was modified; temporary reports, captures and logs
were written only under `%TEMP%`.

## Findings by severity

### Critical

None.

### High

None.

### Medium 1 — the comparison-sampler case is rejected before Vulkan
initialization, so it does not exercise a post-allocation cleanup path

The new case copies the capture and sets `sampler_filter=148`. The helper calls
`LoadCapturedDraw` before `RenderCapturedDrawVulkan`
(`shader_probe.cpp:10004`), and `LoadCapturedDraw` rejects any comparison filter
at `shader_probe.cpp:1227-1229`:

```cpp
if ((draw->sampler_filter & 0x80u) != 0) {
    *error = "comparison samplers are not supported";
    return false;
}
```

The internal check in `RenderCapturedDrawVulkan`
(`shader_probe.cpp:3337-3340`) uses the same error string, but it is unreachable
through the public helper API: all render entry points load the capture first
(`shader_probe.cpp:4854`, `:9905`, `:9946`, `:10002`). The harness therefore
passes on the loader's pre-Vulkan rejection, not on the cleanup path it claims
to exercise.

I confirmed this directly with the built helper. A temporary copy of
`%TEMP%\vultra-20mtd-draw1-final` with `sampler_filter=20` replaced by
`sampler_filter=148` was passed to `VultraLiveRenderSharedGpu` with a dummy
handle (safe because the loader rejects before handle use) and a unique
`VULTRA_LIVE_RENDER_LOG` path. The call returned 0 with
`comparison samplers are not supported`, and the helper log was created but
remained **0 lines**: no Vulkan loader, instance or device was created. The
archived 26-line helper log likewise contains four `loader=vulkan-1.dll`
blocks (positive, wrong-LUID, keyed-mutex timeout and cross-adapter cases), not
a fifth block for the comparison case.

Impact: the 9th case is a valid pre-Vulkan negative input test, but it is not
the "second post-allocation cleanup path" claimed by the commit message,
`BENCHMARKS.md:1357-1358`, `TASKS.md:122`, `PROJECT_STATE.md:158`,
`CHANGELOG.md:247-248`, and the JSON case name
`comparison-sampler-cleanup`. The cleanup code itself remains correct and is
still exercised by the positive success path and the timeout/cross-adapter
post-allocation failures, so this is a coverage/evidence defect rather than a
runtime regression.

Fix options:

- Use a failure that the capture loader accepts but `RenderCapturedDrawVulkan`
  rejects after allocation. An unsupported vertex format in `input_layout.txt`
  is one: change the POSITION format to an unsupported value; a direct CPU call
  reproduced `captured vertex format is not supported` from
  `shader_probe.cpp:3754-3757`, which is after shader-module, image and buffer
  creation. The harness could copy the capture, change `input_layout.txt`, and
  expect that error.
- Or add a test-only path that constructs a comparison-sampler
  `CapturedDrawData` and calls the internal replay, bypassing the loader check.
- At minimum, correct the docs/evidence to call the case a pre-Vulkan
  comparison-filter rejection, not cleanup-after-allocation.

### Low 1 — the T-102 benchmark command does not reproduce the archived helper log, and the helper-log sentence is duplicated

`BENCHMARKS.md:1344-1349` documents the T-102 command but omits
`$env:VULTRA_LIVE_RENDER_LOG`; the evidence text includes it
(`docs/benchmarks/2026-12-09-live-shared-t102.txt:10-11`). Reproducing the
BENCHMARKS command will not produce the archived 26-line helper log, so the
"0 ERROR/WARN/VUID" claim is not reproducible from that section. The section
also repeats the same 26-line helper-log sentence twice
(`BENCHMARKS.md:1358-1359` and `:1367-1368`).

Add the log environment variable to the command and remove one of the
duplicate sentences. This is documentation-only, but it matters because the
archived helper log is now part of the evidence.

### Low 2 — the historical T-106 8/8 table is not cross-referenced to the new 9-case matrix

`BENCHMARKS.md:1330-1332` still reports `8/8 rejected` for the T-106 harness,
and the T-106 section lists the original eight cases
(`BENCHMARKS.md:1322-1325`); the T-106 row in `TASKS.md:121` also lists only
those eight inputs. That table is accurate for the dated 2026-12-07 evidence,
but the current harness reports 9/9 after T-102 added the comparison case.
Without a note, a reader can read the T-106 table as the current matrix. Label
it as historical and cross-reference the T-102 9-case result, or add a T-102
row/note. This is the only remaining 8/8 claim in the current documentation;
the T-102 rows are correctly 9/9.

### Low 3 — the comparison capture path is passed to the helper in the native narrow encoding, not UTF-8

The harness builds a wide `comparison_dir` path, then passes
`comparison_dir.string()` to the helper (`live_shared_harness.cpp:564-569`).
The helper converts its `const char*` capture path with
`platform::WideFromUtf8`, and the CLI path is also converted from wide UTF-8
arguments. On Windows, `std::filesystem::path::string()` uses the native narrow
encoding, not UTF-8, so a `%TEMP%` path containing non-ASCII characters can
make the copied capture unreadable and fail the comparison case for the wrong
reason. Use `platform::Utf8FromWide(comparison_dir.wstring())` for the helper
call.

### Low 4 — the comparison temp directory removal result is ignored

`CreateComparisonCapture` removes the destination on every failure path and the
harness removes it after the helper call, but both `remove_all` error codes are
discarded (`live_shared_harness.cpp:225-226`, `:233-234`, `:241-242`,
`:248-249`, `:572-573`). A failed deletion silently leaves a copied capture
under `%TEMP%`. The same applies to the test's temporary bad-ABI directory
(`tests/vultra_tests.cpp:5329`). Capture the error code and report it, or at
least log it. This is a cleanup-hygiene Low, not a correctness failure; the
review run left zero `vultra-live-comparison-*` directories.

### Low 5 — the proxy still treats an overlong `VULTRA_LIVE_RENDERER` as unset, unlike the harness

The harness now fails closed with `VULTRA_LIVE_RENDERER is too long`
(`live_shared_harness.cpp:153-156`). The proxy still enters its default-path
fallback when `GetEnvironmentVariableW` returns `MAX_PATH` or more and can load
`<proxy-dir>\vultra_live_render.dll`
(`device_wrapper.hpp:2894-2913`). This is pre-existing rather than introduced by
`e43adef`, but the module policy is now asymmetric: the same invalid environment
value is an error in the harness and a default-helper fallback in the proxy.
Either fail closed in the proxy or explicitly document that an overlong value is
treated as unset. The default fallback still has the correct basename, so this
is Low.

## Verification

### Tree, build and evidence provenance

- `git status --short` is clean at HEAD `e328d1b`. `git diff 54b77c8..HEAD`
  contains only the refreshed evidence and documentation files; no source,
  shader, test or CMake change followed the reviewed build.
- `%TEMP%\build-t102-final2.log` records a full 62-step Release rebuild; the
  resulting build string is `2026-12-09T16:03:48Z 54b77c8aa747`. The evidence
  JSON timestamp is `2026-12-09T16:04:21Z`, 33 seconds later, and
  `%TEMP%\t102-final2-run.log` contains the same build string and JSON.
  `cmake --build build` reported `ninja: no work to do`.
- The archived JSON matches the captured run output; `build` is
  `54b77c8aa747`, `helper_duration_ms` is `155.2756`, checksums are
  `253801eb904e01153e44ac6396e10102`, mismatched bytes and max delta are 0,
  validation is enabled, and the matrix is 9/9.

### Automated tests

- `.\build\bin\vultra_tests.exe`: **122 tests, 0 failures**, including
  `live_renderer_bad_abi_stays_failed`, `live_renderer_abi_errors` and
  `live_renderer_rejects_malformed_capture`.
- CTest: **1/1 passed** in 1.06 s.
- The bad-ABI test copies `vultra_mock_live_render_bad_abi.dll` (ABI 4) to a
  temporary `vultra_live_render.dll`, calls `EnsureLiveRendererLoaded` twice,
  and checks that both calls fail and `ready` stays false. Against the old
  predicate, the mock's `VultraLiveRender` successfully resolves before the ABI
  check, so the second call would return true and the test's second
  `CHECK(!Ensure...)` would fail; the regression test is meaningful.
- The test keeps the loaded module alive for the two calls, then frees its own
  local module after all calls. Production code still has no `FreeLibrary` for
  the live helper, so the process-lifetime policy is intact.

### Live-shared harness and helper log

Command, with `%TEMP%\vultra-20mtd-draw1-final` on GPU 0:

```powershell
$env:VULTRA_LIVE_RENDERER = (Resolve-Path .\build\bin\vultra_live_render.dll).Path
$env:VULTRA_LIVE_RENDER_LOG = "$env:TEMP\t102-followup\helper.log"
.\build\bin\vultra_bench.exe --translation-live-shared `
  --draw-capture-dir "$env:TEMP\vultra-20mtd-draw1-final" --gpus 0 `
  --validation --json "$env:TEMP\t102-followup\report.json"
```

Result: exit 0, RTX 5060, helper ABI 3, `helper_duration_ms=154.2348`,
helper/CPU checksum exactly `253801eb904e01153e44ac6396e10102`, 0 mismatched
bytes, max delta 0, 9/9 negative/fault cases rejected,
`validation_enabled=true`. The helper log has 26 lines and zero `[ERROR]`,
`[WARN]` or `VUID` lines. The run left zero `vultra-live-comparison-*`
directories, the source manifest still reads `sampler_filter=20`, and the
comparison case reported `comparison samplers are not supported`.

The archived 155.2756 ms result is consistent with the 154.2348 ms rerun and
with the earlier 201.2 ms run; the 323 ms reviewer first-call observation
remains documented in `KNOWN_ISSUES.md:474-477`. This is a synchronous one-draw
diagnostic, not frame-loop performance.

### Harness path-policy checks

The valid absolute path loads and runs. Three failing invocations all returned
exit 2 with `outcome=setup-failed` and the expected error:

- relative `.\build\bin\vultra_live_render.dll` ->
  `VULTRA_LIVE_RENDERER must be an absolute path`;
- absolute `%TEMP%\...\wrong_name.dll` ->
  `VULTRA_LIVE_RENDERER must name vultra_live_render.dll`;
- a path longer than `MAX_PATH` ->
  `VULTRA_LIVE_RENDERER is too long` (not a silent default load).

This closes the original review's harness basename/overlong Low.

### Comparison-case analysis

The direct ABI reproduction described in Medium 1 used a temporary capture copy
and returned status 0 with `comparison samplers are not supported`; the
`VULTRA_LIVE_RENDER_LOG` file was created but had 0 lines. The archived helper
log contains four `loader=vulkan-1.dll` blocks and three `created logical
device` lines (the wrong-LUID case stops after instance enumeration), with no
comparison-case block. The comparison case therefore exercises
`LoadCapturedDraw` at `shader_probe.cpp:1227-1229`, not the `cleanup()` call at
`:3337-3340`.

### Cleanup audit

No new Vulkan cleanup code was added in these commits. The previous audit still
applies: every post-allocation return in `RenderCapturedDrawVulkan` calls the
centralized `cleanup()`, resources are null-checked and released in
dependency-safe order, descriptor sets are freed with their pools, and the
fence/command buffer are freed outside the lambda. The positive harness run and
the `keyed-mutex-timeout` and `cross-adapter-luid` cases continue to exercise
post-allocation cleanup with validation enabled and no ERROR/WARN/VUID output.
The comparison case adds no new cleanup coverage despite its name.

### Documentation consistency

- `ARCHITECTURE.md`, `DECISIONS.md` ADR-054 and `KNOWN_ISSUES.md` K-050 now
  describe the `ready` flag and process-lifetime retention; ADR-054 is still
  unique (54 distinct ADR entries).
- `TASKS.md`, `PROJECT_STATE.md`, `BENCHMARKS.md` and `CHANGELOG.md` record
  155.3 ms, 9/9 cases and 122 tests, matching the archived JSON. T-102 remains
  in Completed and no longer appears in candidates.
- No current document still claims "no allowlist"; only the dated historical
  reviews under `docs/reviews/2026-12-07-*` describe the prior state.
- The T-102 benchmark command/helper-log repetition (Low 1), the historical
  T-106 8/8 table (Low 2), and the comparison-sampler "cleanup after
  allocation" wording (Medium 1, repeated in TASKS/PROJECT_STATE/CHANGELOG/
  BENCHMARKS) are the remaining documentation inconsistencies.

### Original findings status

- The original Medium (sticky ABI failure) is closed: `ready` is set only after
  the required export/ABI checks and every later call returns it.
- The archived-helper-log Low is substantially fixed: the 26-line log is now
  archived and clean; the BENCHMARKS command/repetition issues remain Low 1.
- The harness basename/overlong Low is closed for the harness; the proxy
  asymmetry remains Low 5.
- The `vultra_tests` dependency Low is closed: `tests/CMakeLists.txt:17-18`
  now depends on `vultra_live_render` and the bad-ABI mock, and the mock is
  present in `build/bin`.
- The cleanup fault-injection Low is **not** closed in substance: the new
  comparison case is rejected before Vulkan (Medium 1), so the matrix still has
  only the positive success, keyed-mutex-timeout and cross-adapter paths
  exercising post-allocation cleanup.

## Decision

The original Medium is **closed**. `ready` is set only after the render export,
ABI version and range checks pass; every later call returns `ready` and cannot
reach a partially resolved function table. The mock ABI-4 regression test is
meaningful and would fail against the old predicate. The harness basename and
overlong checks work, the valid path still runs, and the harness/tests free only
their own modules after all calls. The cleanup implementation remains accepted.

The follow-up is **not fully clean** because of Medium 1: the comparison-sampler
case never reaches Vulkan initialization and therefore does not exercise the
post-allocation cleanup path it claims. The 9/9 count is valid as nine negative
inputs, but the "second post-allocation cleanup path" claim is not supported by
the code, the direct ABI reproduction, or the archived helper log. T-102 remains
**conditionally acceptable as an experimental hardening pass**; the runtime
hardening and module-lifetime fixes are accepted, but the 9/9 cleanup-coverage
narrative must be corrected before it is promoted or cited as a second
post-allocation cleanup path.

Before promotion:

1. Replace the comparison case with a reachable post-allocation failure (an
   unsupported `input_layout.txt` vertex format is a verified candidate) or add
   a test-only comparison-sampler bypass; then refresh the 9/9 evidence and
   correct the commit/docs wording.
2. Add `VULTRA_LIVE_RENDER_LOG` to the `BENCHMARKS.md` command and remove the
   duplicated helper-log sentence.
3. Label the historical T-106 8/8 table or cross-reference the current 9-case
   matrix.
4. Use `platform::Utf8FromWide` for the comparison capture path and check the
   temporary-directory removal results.
5. Align the proxy's overlong `VULTRA_LIVE_RENDERER` handling with the harness,
   or document the fallback explicitly.

Accepted residuals: the filename allowlist is not a signature or publisher
check and remains a trusted local developer opt-in; `LoadLibraryW` uses the
default dependent-DLL search order; the evidence is one out-of-game 1920x1080
RGBA8 draw on one GPU, not in-game or multi-frame performance; query-timeout
and device-loss injection remain out of scope; ABI 3 still reads back 16
checksum bytes (T-107); and the helper is a dynamic-CRT module while the proxy
is static CRT.
