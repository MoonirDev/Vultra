# Agent 10 review — T-102 live-helper lifetime and Vulkan error cleanup

## Scope

Independent review of source commit `0769229` ("Harden live helper cleanup and
lifetime") and evidence refresh `bc298e5` ("Refresh T-102 evidence on clean
build"), at HEAD `bc298e5`. The reviewed build reports:

```
Vultra 0.1.0 (Release, build 2026-12-09T15:40:23Z 076922933a30)
```

Reviewed:

- `src/translate/shader_probe.cpp` — `RenderCapturedDrawVulkan` resource
  declarations, the centralized `cleanup` lambda, and every post-allocation
  return in the shared-texture/GPU-checksum replay path.
- `src/translate/device_wrapper.hpp` — `LiveRendererState`,
  `EnsureLiveRendererLoaded`, `RenderLiveDraw` and `RenderLiveDrawShared`.
- `src/benchmark/live_shared_harness.{hpp,cpp}` — `helper_duration_ms`.
- `tests/vultra_tests.cpp` — the malformed-manifest test and the existing ABI-3
  export test.
- `ARCHITECTURE.md`, `BENCHMARKS.md`, `CHANGELOG.md`, `DECISIONS.md` (ADR-054),
  `KNOWN_ISSUES.md` (K-050), `PROJECT_STATE.md`, `TASKS.md`, and
  `docs/benchmarks/2026-12-09-live-shared-t102.{json,txt}`.

This is one 1920x1080 RGBA8 draw through the out-of-game ABI-3 harness on an
RTX 5060. The review host is the Windows/MSVC Release build with Vulkan SDK
1.4.363; GPU 0 is the RTX 5060 (the RTX 3050 and AMD iGPU are also enumerated).
No in-game replacement, multi-frame, or frame-loop performance claim is under
review. No source code was modified; temporary reports and logs were written
only under `%TEMP%`.

## Findings by severity

### Critical

None.

### High

None.

### Medium 1 — an ABI-rejected helper is not actually sticky and can be called on the fallback path

`EnsureLiveRendererLoaded` short-circuits every call after the first attempt
with:

```cpp
if (live.attempted) return live.render != nullptr;   // device_wrapper.hpp:2890
```

`live.render` is resolved at `device_wrapper.hpp:2939`, before the version
export and ABI-range checks at `:2946-2957`. If the DLL exports
`VultraLiveRender` but is missing `VultraLiveRenderAbiVersion`, or reports
version 0 or greater than 3, the first call correctly sets an error and returns
false, but `live.render` remains non-null. The next
`EnsureLiveRendererLoaded` returns **true**.

This is reachable in one draw. `ReplaceCurrentRenderTarget` tries the shared
path first (`:3318-3333`), then the CPU live path in the same draw
(`:3337-3339`). `RenderLiveDraw` calls `EnsureLiveRendererLoaded` again and then
calls the export (`:2982-2988`). A helper whose ABI was just rejected can
therefore be invoked with the ABI-1 signature after the proxy logged
`live-render-abi-mismatch`; on a second draw the CPU path is reachable even
without `VULTRA_LIVE_RENDER_SHARED`.

This contradicts the documented policy in ADR-054, `ARCHITECTURE.md:364-366`,
`KNOWN_ISSUES.md:471-473` and the T-102 changelog text that initialization
failure is sticky and unsupported ABI is rejected. The predicate predates
`0769229`, but T-102 claims to harden this exact lifetime policy and the log
marker `live-render-module-retained` is only emitted on the success path. A
retained failed module is therefore not reported as retained.

Impact: a deliberately misversioned or incomplete helper DLL can be called with
an incompatible signature after the proxy has explicitly rejected it, which
can crash the game. The helper path remains a trusted local developer opt-in,
so this is Medium rather than High.

Fix: add a `bool ready` field to `LiveRendererState`, return `live.ready` when
`live.attempted` is true, and set it only after the full export/ABI validation.
Alternatively clear `live.render`, `live.version` and `live.abi_version` on
every failure after they are resolved. Add a regression test using a fake
helper DLL that exports `VultraLiveRender` with a missing or unsupported version
export, or extract the state machine into a unit-testable policy helper.

### Low 1 — the archived evidence does not substantiate the "0 VUID/ERROR lines" claim

The evidence text says "Validation errors: 0 VUID/ERROR lines in the benchmark
log" (`docs/benchmarks/2026-12-09-live-shared-t102.txt:22`) and `BENCHMARKS.md`
repeats "The log contained no VUID/validation errors"
(`BENCHMARKS.md:1357-1358`). The archived benchmark log for that run
(`%LOCALAPPDATA%\Vultra\logs\benchmark-20261209-094048.log`) is 104 bytes and
contains only two build lines.

Helper validation messages are deliberately written to the helper's own log,
not the benchmark log: `VULTRA_LIVE_RENDER_LOG=<path>` is the documented
destination (`BENCHMARKS.md:1302-1304`, `KNOWN_ISSUES.md:509-511`), and the
evidenced command does not set it. `RenderCapturedDrawVulkan` records
`validation_enabled` but not `validation_error_count`
(`shader_probe.cpp:3137-3139`), and the harness JSON only serializes
`validation_enabled` (`live_shared_harness.cpp:609-611`), so the report cannot
assert zero errors programmatically.

I reproduced the run with `VULTRA_LIVE_RENDER_LOG` set: the 26-line helper log
contained zero `[ERROR]`, `[WARN]` or `VUID` lines, with validation enabled, so
the underlying result is clean. The archived artifacts simply do not prove it.
Archive the helper log with the evidence or add a validation-error count to the
harness report/ABI, and adjust the wording to name the helper log.

### Low 2 — the harness enforces only the absolute-path half of the module policy

The proxy requires an absolute path whose basename is exactly
`vultra_live_render.dll` (`device_wrapper.hpp:2917-2932`). The harness checks
only that `VULTRA_LIVE_RENDERER` is absolute (`live_shared_harness.cpp:152-160`)
and then loads whatever DLL the path names (`:179`). It also treats an
environment value at or beyond `MAX_PATH` as unset and silently loads the
executable-directory helper (`:161-178`) instead of reporting the invalid
value.

The harness is a standalone developer tool and unloads its own module after all
calls (`:145-147`), so this is not the in-process lifetime risk. It is still an
avoidable policy asymmetry with the proxy. Reuse the basename check or document
the harness exception explicitly, and return an error for an overlong
environment value.

### Low 3 — the new DLL test is not a build dependency of `vultra_tests`

`tests/CMakeLists.txt:11` lists the D3D11/DXGI/D3DCompiler proxies and the mock
backend, but not `vultra_live_render`. Both `live_renderer_abi_errors`
(`tests/vultra_tests.cpp:5227`) and the new
`live_renderer_rejects_malformed_capture` (`:5302`) load
`vultra_live_render.dll` from the test executable directory. A full build and
CTest pass, but a target-only `vultra_tests` build can run CTest without the
DLL present and fail both tests. This predates T-102 for the ABI test; T-102
adds a second dependent test. Add `vultra_live_render` to `add_dependencies`.

### Low 4 — cleanup fault injection covers two post-allocation paths, not all of them

The centralized cleanup is correct by inspection (see Verification). The
harness's `keyed-mutex-timeout` case exercises cleanup after a failed submit,
when every replay resource has been created, and `cross-adapter-luid` exercises
cleanup after shared-image creation and handle-properties failure. The sampler,
framebuffer, layout, pipeline and checksum-allocation failure returns are not
forced by a test. This is an accepted residual for an experimental path; a
test-only allocation-failure hook would make the central cleanup claim
mechanically verifiable.

## Verification

### Tree, build and evidence provenance

- `git status --short` is clean at HEAD `bc298e5`. `git diff 0769229..bc298e5`
  touches only `docs/benchmarks/2026-12-09-live-shared-t102.{json,txt}` and the
  documentation files; no runtime source, shader, test or CMake change occurred
  after the reviewed build.
- `%TEMP%\build-t102-clean.log` records a full 62-step Release rebuild;
  the resulting build string is `2026-12-09T15:40:23Z 076922933a30`, followed by
  the unit-test run. The evidence JSON timestamp is `15:40:54Z`, 31 seconds
  after the build, and the archived run output (`%TEMP%\t102-run.log`) contains
  the same build string and JSON. The build string has no `-dirty` suffix, and
  the CMake build ID appends `-dirty` for a non-clean tree.
- `git show --stat 0769229` matches the claimed file set; `bc298e5` is an
  evidence/documentation-only refresh.

### Automated tests

- `.\build\bin\vultra_tests.exe`: **121 tests, 0 failures**, including
  `live_renderer_abi_errors`, `live_renderer_rejects_malformed_capture` and the
  `live_shared_harness_report` serialization case for `helper_duration_ms`.
- CTest: **1/1 passed** in 0.97 s.
- Both DLL tests load the built helper from the test executable directory. The
  malformed test creates a temporary capture containing only
  `draw_index=1\n`; `LoadCapturedDraw` rejects it at the manifest-field check
  (`shader_probe.cpp:1138-1155`) before any Vulkan or GPU work. The valid-ABI
  test calls the exports with null/missing-capture inputs and checks the ABI 3
  version. Neither requires a GPU or an external capture, only the built DLL.

### Live-shared harness

Command, with `%TEMP%\vultra-20mtd-draw1-final` on GPU 0:

```powershell
$env:VULTRA_LIVE_RENDERER = (Resolve-Path .\build\bin\vultra_live_render.dll).Path
$env:VULTRA_LIVE_RENDER_LOG = "$env:TEMP\t102-review\helper.log"
.\build\bin\vultra_bench.exe --translation-live-shared `
  --draw-capture-dir "$env:TEMP\vultra-20mtd-draw1-final" --gpus 0 `
  --validation --json "$env:TEMP\t102-review\report.json"
```

Result: exit 0, RTX 5060, helper ABI 3, `helper_duration_ms=151.751`,
helper/CPU checksum exactly `253801eb904e01153e44ac6396e10102`, 0 mismatched
bytes, max delta 0, 8/8 negative/fault cases rejected, `validation_enabled=true`.
The helper log has 26 lines and zero `[ERROR]`, `[WARN]` or `VUID` lines. This
reproduces the archived 155.1043 ms result and is consistent with the 201.2 ms
earlier run and the 323 ms reviewer first-call observation documented in
`KNOWN_ISSUES.md:474-477`; it is a synchronous one-draw diagnostic cost, not
frame-loop performance.

The archived JSON matches the run output and contains build
`076922933a30`, validation enabled, exact checksums, 0 mismatched bytes, 8/8
negative cases and `helper_duration_ms=155.1043`. `docs/benchmarks/...txt`
explicitly says the call is not frame-loop performance. The only evidence gap
is the validation-log provenance in Low 1.

### Cleanup audit

I walked every post-allocation return in `RenderCapturedDrawVulkan`
(`shader_probe.cpp:3167-3253` and the returns at `:3277`, `:3323`, `:3339`,
`:3364`, `:3391`, `:3408`, `:3418`, `:3432`, `:3446`, `:3457`, `:3481`,
`:3486`, `:3491`, `:3519`, `:3540`, `:3550`, `:3561`, `:3573`, `:3590`,
`:3595`, `:3615`, `:3630`, `:3641`, `:3656`, `:3666`, `:3724`, `:3736`,
`:3756`, `:3826`, `:3837`, `:4039`, `:4051`, `:4074`). Every one after a
resource creation calls `cleanup()` exactly once.

- Shader modules (`vs`, `ps`, `checksum_shader`), images (`color_image`,
  `texture_image`, `shared_image`), buffers (`color_upload`, `texture_upload`,
  `readback`, vertex/index/UBO buffers and all checksum buffers), sampler,
  layouts, pipeline layouts, descriptor pools, pipelines, render pass,
  framebuffer and shared memory are all covered.
- `checksum_set` is not explicitly freed, but it is allocated from
  `checksum_pool`, and `vkDestroyDescriptorPool` implicitly frees all sets
  allocated from the pool; this is correct and not a leak.
- Destroy order is dependency-safe: pipelines before pipeline layouts, pipeline
  layouts before descriptor-set layouts, framebuffer before render pass, image
  before imported memory, views before images in `Device::DestroyImage`, and
  shader modules last. `Device::DestroyBuffer` unmaps before destroying.
- The zero-initialized `BufferAllocation`/`ImageAllocation` values are safe to
  pass to `Device::Destroy*`; those helpers null-check each handle
  (`device.cpp:202-218`, `:296-312`). `CreateBuffer`/`CreateImage2D` clean up
  their own partial allocations on failure (`device.cpp:155-199`,
  `:241-293`).
- The fence and command buffer are created after the pipeline and are freed
  outside `cleanup()` on every path that creates them (submit failure, fence
  failure, success); `cleanup()` does not double-free them.
- The success path also goes through `cleanup()` after the checksum/pixel copy,
  so the same teardown is exercised by the passing harness run.

No double-free, use-after-free or null-handle destroy was found in the cleanup
path.

### Module lifetime audit

- `device_wrapper.hpp` never calls `FreeLibrary` for the live helper. The
  module is retained in the `LiveRendererState` static after load, including
  failure paths. This matches the stated process-lifetime policy.
- The harness `LiveHelper` and the tests free their own module only after all
  exported-function calls complete; no pointer is used after the release.
- The absolute-path and basename allowlist, ABI 3 check and sticky-attempt flag
  are present. The one defect is the sticky-failure predicate in Medium 1.

### Documentation consistency

- T-102 is in the Completed table and removed from candidates (`TASKS.md`),
  with the evidence path `docs/benchmarks/2026-12-09-live-shared-t102.*`.
- ADR-054 is unique; `DECISIONS.md` has 54 distinct ADR entries.
- No current document still claims "no allowlist"; `KNOWN_ISSUES.md` K-050,
  `ARCHITECTURE.md`, `BENCHMARKS.md`, `CHANGELOG.md` and `PROJECT_STATE.md`
  describe the filename allowlist and retained module. Historical review files
  under `docs/reviews/2026-12-07-*` still describe the prior state, which is
  appropriate for those dated reviews.
- `PROJECT_STATE.md` and `CHANGELOG.md` record 121 tests; the T-102 evidence
  paths exist. The archived 155.1 ms value and the 201.2 ms earlier run are in
  the T-102 text; the 323 ms reviewer first call is retained in
  `KNOWN_ISSUES.md` and the earlier live-render benchmark section.
- The docs' "initialization failure is sticky" statement is not implemented for
  ABI failures; this is Medium 1, not a separate documentation finding.

## Decision

The cleanup half of T-102 is **accepted**: no Critical/High findings and no
cleanup correctness defect were found. Every replay resource has a single,
dependency-safe release path, and two post-allocation negative cases plus the
positive harness run exercise that path with validation enabled and no
VUID/ERROR output.

The task as a whole is **not clean**: Medium 1 means an ABI-rejected helper can
still be invoked on the fallback path, so the ADR-054/K-050 "sticky failure"
claim is false as implemented. T-102 should not be marked fully accepted or
promoted as-is. It is conditionally acceptable as an experimental hardening
pass only after Medium 1 is fixed and retested; the cleanup changes themselves
do not need to wait.

Before promotion:

1. Fix Medium 1 with a `ready` flag (or equivalent state reset) and add a
   regression test for a helper with a missing/unsupported ABI version.
2. Archive the helper validation log with the evidence, or add a
   `validation_error_count` to the harness report/ABI, so the zero-VUID claim is
   reproducible from the repository.
3. Apply or explicitly document the basename allowlist in the harness, and
   reject rather than silently ignore an overlong `VULTRA_LIVE_RENDERER` value.
4. Add `vultra_live_render` to the `vultra_tests` build dependencies.
5. Optionally add fault injection for the remaining post-allocation cleanup
   returns.

Accepted residuals: the filename allowlist is not a signature or publisher
check and remains a trusted local developer opt-in; the helper is loaded with
`LoadLibraryW` under the default DLL search order, so dependent-library search
is not pinned by the allowlist; the evidence is one out-of-game 1920x1080 RGBA8
draw on one GPU, not in-game or multi-frame performance; ABI 3 still reads back
16 checksum bytes (T-107); and the helper is a dynamic-CRT module while the proxy
is static CRT.
