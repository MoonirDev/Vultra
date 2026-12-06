# Independent review — opt-in feature-level probe

- Date: 2026-12-06
- Reviewer role: Agent 10 (Security / Compatibility / Review)
- Reviewed commits: `42d5a88` (probe), `6539dac` (report)
- Verdict: **Conditional accept.** The probe is opt-in, safe in scope and its
  success path reproduces: D3D11 11_1, D3D12 12_2, OpenGL 4.6.0 NVIDIA 621.47,
  `all_created=true`, `cleanup_ok=true`. Two Medium reporting defects and
  documentation/test residuals required fixes; they are recorded below.
  Follow-up verification is T-057.

## Verified

- D3D11: System32 load via `GetSystemDirectoryW` + `LoadLibraryExW`,
  `GetProcAddress`, hardware→WARP fallback, partial-object release, feature
  levels 11_1→9_1, device/context release.
- D3D12: dynamic `D3D12CreateDevice`, `__uuidof(ID3D12Device)`,
  `D3D12_FEATURE_DATA_FEATURE_LEVELS`/`CheckFeatureSupport`, 12_2 reported,
  device release.
- OpenGL: hidden window, pixel format, `wglCreateContext`/`wglMakeCurrent`/
  `glGetString`/`wglDeleteContext`, DC/window/module cleanup.
- Safety: no draw/clear/present/swapchain/hook/injection/process APIs; only the
  opt-in CLI mode calls `RunFeatureProbe`.
- CLI: mode exclusivity, exit codes, `--json`, report prefix, runs before the
  Vulkan loader.
- Report: archived/fresh match except timestamp; build
  `2026-12-06T22:17:46Z 42d5a88314c9`; no false translation/rendering claim.
- 39/39 tests and CTest 1/1 at review; `/W4 /WX`; serialization-only test.

## Findings and disposition

| ID | Severity | Finding | Disposition |
|----|----------|---------|-------------|
| M1 | Medium | A failed D3D12 `CheckFeatureSupport` could still yield `success=true`/exit 0 with `max_feature_level=unknown`. | **Fixed.** Added `feature_levels_reported`; `all_created`/`success` require it. Nested errors and `cleanup_error` now aggregate into the top-level error. |
| M2 | Medium | OpenGL `wglDeleteContext`/unbind failures were not reflected in `cleanup_ok`. | **Fixed.** Unbind, delete, DC release, window destroy, class unregister and module free all feed `cleanup_ok`; `cleanup_error` is populated and aggregated. |
| L1 | Low | Failure-path D3D11 level defaulted to 9_1 and load/entry failures left HRESULT 0. | **Fixed.** Feature level is 0/unknown unless the device was created; load/entry failures set `ERROR_MOD_NOT_FOUND`/`ERROR_PROC_NOT_FOUND`; hardware HRESULT and `warp_fallback` are recorded separately. |
| L2 | Low | `cleanup_error` was serialized but never populated; early module-free failures were unchecked. | **Fixed.** Cleanup errors are populated and included in the top-level error; early paths check `FreeLibrary`. |
| L3 | Low | Stale docs (feature levels “deferred/T-052”), ADR-025 placement, CLI help/comment. | **Fixed.** PROJECT_STATE/KNOWN_ISSUES/HANDOFF updated; the T-050 paragraph is back under ADR-024; CLI help and comments mention feature-level failures and deliberate device creation. |
| L4 | Low | Tests covered only the success shape. | **Fixed.** Added a failure/cleanup/unknown test and a 12_2 mapping check (40 tests). |
| L5 | Low | Duplicate `FeatureLevelName`; OpenGL class not unregistered; D3D12 has no WARP fallback. | **Fixed/documented.** Shared helper now includes 12_x; the OpenGL class is unregistered and checked. D3D12 WARP absence remains documented in K-035. |

## Remaining gaps

- Per-GPU feature levels are not implemented; the probe reports the default
  adapter.
- No rendering, swapchain, shader extraction, translation or game compatibility
  is implemented or claimed.
- D3D12 has no WARP fallback; headless systems may fail the probe.

## Follow-up

T-057 verified the M1/M2 and Low fixes:

- `feature_levels_reported` gates `all_created`/`success`; a failed D3D12 query
  yields `outcome="failed"` and exit 3. Nested/cleanup errors aggregate.
- OpenGL unbind/delete/DC/window/class/module cleanup feeds `cleanup_ok`;
  `cleanup_error` is populated and included in the top-level error.
- Failure paths set meaningful HRESULTs and unknown levels; hardware
  HRESULT/WARP fallback are recorded.
- Docs no longer defer feature levels; ADR-025 follows the T-050 paragraph under
  ADR-024; CLI help/comment updated.
- 40/40 tests, CTest 1/1, `/W4 /WX`; failure/cleanup/unknown and 12_2 tests.
- Report build `2026-12-06T22:30:35Z edbc2336c3e3`; fresh run matches except
  timestamp; `cleanup_ok=true`, `cleanup_error=""`.

Two Low residuals were raised and addressed: early OpenGL `CreateWindowExW`/
`GetDC` failure paths now unregister the class and include it in `cleanup_ok`,
and K-035 now states that D3D12 has no WARP fallback.

**Verdict: T-056 fixes verified; accepted as an opt-in feature-level probe.**
No Critical, High or Medium findings remain.
