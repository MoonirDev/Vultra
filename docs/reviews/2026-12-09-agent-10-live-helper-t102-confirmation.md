# Agent 10 confirmation review — T-102 live-helper hardening

## Scope

Final confirmation of the T-102 fixes in `9097d24` ("Use reachable
post-allocation cleanup case"), `edde517` ("Record T-102 follow-up review") and
evidence refresh `9682237` ("Refresh T-102 evidence on reachable cleanup case"),
at HEAD `9682237`. The reviewed build reports:

```
Vultra 0.1.0 (Release, build 2026-12-09T16:22:26Z edde51789dcc)
```

Reviewed:

- `src/benchmark/live_shared_harness.cpp` — the
  `unsupported-vertex-format-cleanup` capture case, UTF-8 temp path and temp
  cleanup handling.
- `src/translate/device_wrapper.hpp` — the overlong `VULTRA_LIVE_RENDERER`
  branch and the existing `ready`/retention policy.
- `tests/vultra_tests.cpp` — the bad-ABI and overlong-path regression checks.
- `ARCHITECTURE.md`, `BENCHMARKS.md`, `CHANGELOG.md`, `DECISIONS.md` (ADR-054),
  `KNOWN_ISSUES.md` (K-050), `PROJECT_STATE.md`, `TASKS.md`, and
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

### Medium

None.

### Low 1 — temp-cleanup error handling is still partial on failure paths

The harness now checks the removal result after the new vertex-format case and
marks the run failed (`live_shared_harness.cpp:577-581`), which closes the main
part of the previous cleanup Low. Two smaller paths still discard the error:

- `CreateUnsupportedVertexFormatCapture` removes the destination on each setup
  failure but ignores `cleanup_ec`
  (`live_shared_harness.cpp:225-226`, `:233-234`, `:241-242`, `:249-250`).
- The bad-ABI test still calls `std::filesystem::remove_all(directory, ec)`
  without checking `ec` (`tests/vultra_tests.cpp:5339`).

If a deletion fails, the harness reports the setup failure but can leave a
copied capture or test directory under `%TEMP%`. This is cleanup hygiene, not
a runtime correctness issue; the review run left zero
`vultra-live-vertex-format-*` directories and zero `vultra-live-bad-abi-*`
directories. Check or log the removal result in those paths before promotion.

No other new Critical/High/Medium/Low findings were identified.

## Verification

### Tree, build and evidence provenance

- `git status --short` is clean at HEAD `9682237`. `git diff 9097d24..HEAD`
  contains only the review record, refreshed evidence and documentation; no
  source, shader, test or CMake change followed the reviewed build.
  `cmake --build build` reported `ninja: no work to do`.
- `%TEMP%\build-t102-final3.log` records a full 62-step Release rebuild; the
  resulting build string is `2026-12-09T16:22:26Z edde51789dcc`. The evidence
  timestamp is `2026-12-09T16:22:58Z`, 32 seconds later, and
  `%TEMP%\t102-final3-run.log` contains the same build string and JSON.
  `build` is `edde51789dcc`, which contains the `9097d24` source changes plus
  the review record only.
- The archived JSON matches the captured run output: 161.148 ms, exact
  helper/CPU checksum `253801eb904e01153e44ac6396e10102`, 0 mismatched bytes,
  max delta 0, validation enabled, and 9/9 negative cases including
  `unsupported-vertex-format-cleanup`.

### Automated tests

- `.\build\bin\vultra_tests.exe`: **122 tests, 0 failures**, including
  `live_renderer_bad_abi_stays_failed`, `live_renderer_abi_errors` and
  `live_renderer_rejects_malformed_capture`.
- CTest: **1/1 passed** in 0.98 s.
- The bad-ABI test still checks that an ABI-4 helper is rejected on both calls
  and that `ready` stays false. It now also sets a `2 * MAX_PATH` value and
  checks that `EnsureLiveRendererLoaded` fails with `too long`; the branch
  returns before path fallback or `LoadLibraryW`. The old fallback behavior
  would have loaded the helper next to the test executable and returned true
  (or produced a different error), so the test is meaningful.
- The test frees its own local module after the ABI checks; production code
  still has no `FreeLibrary` for the live helper, and the process-lifetime
  retention policy is unchanged.

### Unsupported-vertex-format case

The capture copy changes `semantic=POSITION semantic_index=0 format=6` to
`format=99` in `input_layout.txt`. `LoadCapturedDraw` parses the layout into
`CapturedDrawData::attributes` without validating the format
(`shader_probe.cpp:1255-1291`), so the capture is accepted. The helper then
enters `RenderCapturedDrawVulkan` and reaches the vertex-format check at
`shader_probe.cpp:3750-3757` from the shared-GPU entry point
(`RenderCapturedDrawToSharedGpuChecksum` at `:10028`).

The check fails after the path has created shader modules, images, buffers,
sampler, checksum resources, shared-texture import, UBO/texture layouts,
pipeline layout, descriptor pool/sets, render pass and framebuffer. The failure
branch calls `cleanup()` at `shader_probe.cpp:3756`; the graphics pipeline has
not been created yet. This is a genuine post-allocation cleanup path.

The harness run produced a 33-line helper log with five `loader=vulkan-1.dll`
blocks and four `created logical device` lines. In harness order the blocks are
positive, wrong-LUID (instance only), unsupported-vertex-format, keyed-mutex
timeout and cross-adapter. The third full-device block is the new case, so it
was not rejected during capture parsing. The log contains zero `[ERROR]`,
`[WARN]` or `VUID` lines, and the next helper calls (timeout and cross-adapter)
created fresh devices successfully.

### Live-shared harness

Command, with `%TEMP%\vultra-20mtd-draw1-final` on GPU 0:

```powershell
$env:VULTRA_LIVE_RENDERER = (Resolve-Path .\build\bin\vultra_live_render.dll).Path
$env:VULTRA_LIVE_RENDER_LOG = "$env:TEMP\t102-confirm\helper.log"
.\build\bin\vultra_bench.exe --translation-live-shared `
  --draw-capture-dir "$env:TEMP\vultra-20mtd-draw1-final" --gpus 0 `
  --validation --json "$env:TEMP\t102-confirm\report.json"
```

Result: exit 0, RTX 5060, helper ABI 3, `helper_duration_ms=155.7255`,
helper/CPU checksum exactly `253801eb904e01153e44ac6396e10102`, 0 mismatched
bytes, max delta 0, 9/9 negative/fault cases rejected,
`validation_enabled=true`. The helper log has exactly 33 lines, five loader
blocks, four logical devices and zero `[ERROR]`, `[WARN]` or `VUID` lines. The
run left zero `vultra-live-vertex-format-*` directories, and the source capture
manifest remains unchanged.

The archived 161.148 ms result is consistent with the 155.7255 ms confirmation
run and the earlier 201.2 ms observation; the 323 ms reviewer first call remains
documented in `KNOWN_ISSUES.md:479`. This is a synchronous one-draw diagnostic,
not frame-loop performance.

### Proxy overlong path

`EnsureLiveRendererLoaded` now checks `length >= MAX_PATH` and returns
`VULTRA_LIVE_RENDERER is too long` before the default-path fallback or
`LoadLibraryW` (`device_wrapper.hpp:2894-2899`). The fallback is now only for
`length == 0` (`:2900`). The regression assertion sets a 512-character value,
requires `EnsureLiveRendererLoaded` to fail and checks the `too long` error
(`tests/vultra_tests.cpp:5329-5338`). Code inspection confirms no module or
ready flag is touched on this branch.

### Cleanup and module lifetime

The cleanup implementation is unchanged from the previously accepted audit.
The new vertex-format failure calls the same centralized `cleanup()`, which
releases shader modules, images, buffers, sampler, checksum resources, shared
image/memory, layouts, pools, render pass and framebuffer in dependency-safe
order; the graphics pipeline is not created. The validation-enabled run had no
VUID/ERROR output, and subsequent helper calls succeeded.

The production module is still retained for process lifetime; `ready` remains
false after a bad ABI and true only after required ABI/export validation. The
harness and tests free only their own modules after all exported calls.

### Documentation consistency

- `BENCHMARKS.md` now includes `VULTRA_LIVE_RENDER_LOG` in the T-102 command and
  no longer repeats the helper-log sentence. The historical T-106 8/8 table is
  explicitly labelled as the pre-T-102 matrix and cross-referenced to the 9/9
  T-102 extension (`BENCHMARKS.md:1334-1336`).
- `TASKS.md`, `PROJECT_STATE.md`, `BENCHMARKS.md`, `CHANGELOG.md` and
  `ARCHITECTURE.md` consistently report 161.1 ms, 9/9 cases and 122 tests.
  `KNOWN_ISSUES.md` records the 161-201 ms harness spread and the 323 ms reviewer
  first call.
- `DECISIONS.md` ADR-054 and `KNOWN_ISSUES.md` K-050 document the overlong
  fail-closed behavior and the `ready` flag. ADR-054 is still unique (54
  distinct ADR entries).
- No current document claims "no allowlist" or a comparison-sampler cleanup
  path; those statements remain only in dated historical reviews. The T-102
  evidence paths and the 33-line helper log exist.

### Follow-up findings status

- BENCHMARKS command/duplicate sentence: fixed; the log environment variable is
  present and the repeated helper-log sentence is gone.
- T-106 8/8 table: labeled historical and cross-referenced to the 9/9 T-102
  extension.
- UTF-8 temp path: fixed with `platform::Utf8FromWide`.
- Temp cleanup: the harness success-path removal is checked; failure-path
  removal errors remain Low 1.
- Proxy overlong path: fixed with an early fail-closed branch and a regression
  assertion.

## Decision

The original Medium and the follow-up Medium are **closed**. The new
unsupported-vertex-format case reaches a genuine post-allocation failure and
calls the centralized cleanup; the proxy overlong branch fails before fallback
or load and is covered by the regression test. The harness and test matrix pass
with validation and a clean 33-line helper log. The documentation issues from
the follow-up are fixed.

**T-102 is accepted as an experimental hardening pass.** There are no
Critical/High/Medium findings. One Low cleanup-hygiene residual remains:
failure-path temp-directory removal errors are not checked in
`CreateUnsupportedVertexFormatCapture` or the bad-ABI test. It does not affect
runtime behavior or the evidence result, and the reviewed run left no temp
directories behind.

Before promoting out of experimental status:

1. Check or log the remaining temp-directory removal errors (Low 1).
2. Retain the existing experimental boundaries: the filename allowlist is not
   a signature or publisher check; `LoadLibraryW` uses the default dependent-DLL
   search order; the evidence is one out-of-game 1920x1080 RGBA8 draw on one
   GPU, not in-game or multi-frame performance; query-timeout and device-loss
   injection remain out of scope; ABI 3 still reads back 16 checksum bytes
   (T-107); and the helper is a dynamic-CRT module while the proxy is static
   CRT.
