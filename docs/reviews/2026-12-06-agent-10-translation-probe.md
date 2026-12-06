# Independent review — translation capability probe

- Date: 2026-12-06
- Reviewer role: Agent 10 (Security / Compatibility / Review)
- Reviewed commits: `9d2c675` (probe), `0fa5e76` (report/docs)
- Verdict: **Conditional acceptance as a read-only capability probe.** No
  Critical or High safety defects. Two Medium and several Low findings were
  raised; fixes are recorded below. A follow-up verification is tracked as
  T-053.

## Verified

- Fresh probe run reproduced the archived report field-for-field except the
  timestamp. Build `2026-12-06T21:18:21Z 9d2c675ab11d`.
- 27/27 tests and CTest 1/1 at the reviewed commit; `/W4 /WX` build passed.
- The probe is read-only: it loads fixed DLL names from the system directory,
  reads version resources, resolves exports, and creates no D3D/OpenGL device,
  hook, injection or system change.
- `GetSystemDirectoryW`, `LoadLibraryW`/`FreeLibrary`, `GetFileVersionInfo*`,
  `VerQueryValueW` and UTF-8 conversion paths are correct for the reviewed
  scope. A system-directory failure returns `success=false`, writes failure
  JSON and exits 2.
- CLI mode exclusivity, `--json`, report prefix and exit codes are correct at
  the reviewed commit, except for the Vulkan coupling listed below.
- Docs consistently described the probe as read-only, not as translation.

## Findings and disposition

| ID | Severity | Finding | Disposition |
|----|----------|---------|-------------|
| M1 | Medium | `--translation-probe` ran after Vulkan loader/instance/GPU enumeration, so a broken Vulkan stack returned exit 2 before the probe. | **Fixed in `4622c66`.** Translation modes now dispatch before Vulkan initialization. Verified with a deliberately broken ICD: `--translation-probe` exits 0, while `--benchmark` fails with `vkCreateInstance` exit 2. |
| M2 | Medium | The milestone plan claimed adapter enumeration and feature-level support that the probe does not implement. | **Fixed.** Phase A now reports DLL availability, versions and entry points only; adapter enumeration is T-051 and feature-level probing is T-052. `TASKS.md`, `PROJECT_STATE.md` and `KNOWN_ISSUES.md` state the deferral. |
| L3 | Low | `version` was the fixed `VS_FIXEDFILEINFO` version, not the string `FileVersion`; docs implied otherwise. | **Fixed.** The report schema is now 2 and records both `version` (string `FileVersion`, including any Windows build suffix) and `fixed_version`. Docs and the archived report were updated. |
| L4 | Low | Probe loads used `LoadLibraryW` with a full path but default dependency search. | **Fixed.** Probe loads now use `LoadLibraryExW(..., LOAD_LIBRARY_SEARCH_SYSTEM32)`. |
| L5 | Low | `info_size`/`dwSignature` were not checked, and the second `WideCharToMultiByte` return was ignored. | **Fixed.** The fixed-info block requires `sizeof(VS_FIXEDFILEINFO)` and `VS_FFI_SIGNATURE`; the conversion checks the written length. |
| L6 | Low | The test covered only happy-path JSON shape. | **Fixed.** Added a multi-API test with an unavailable API and false entry point, a failure-shape test, and a direct `RunTranslationProbe()` test. 32 tests total. |
| L7 | Low | `success` semantics were undocumented. | **Fixed.** `success` is documented as probe completion; the report adds `success_note` and `all_available`, and the header explains both. |
| L8 | Low | No linked independent review record. | **Fixed.** This record is linked from `TASKS.md` and `PROJECT_STATE.md`. |

## Remaining gaps

- DXGI adapter enumeration is not implemented (T-051).
- D3D11/D3D12/OpenGL feature-level probing requires device/context creation and
  is a separate opt-in probe (T-052).
- Proxy/interception is T-048/T-050, reviewed separately (T-049).
- Shader extraction, third-party translation DLLs and game execution remain
  unimplemented and are not claimed.

## Follow-up

T-053 verified the fixes at `e7067c4`/`fcd32f5`:

- M1 confirmed: translation modes dispatch before Vulkan initialization; with a
  nonexistent ICD, `--translation-probe` exits 0 while `--benchmark` fails at
  `vkCreateInstance` with exit 2.
- M2 confirmed: Phase A scope, T-051/T-052 deferrals and the K-034 notes are
  consistent.
- L3-L8 confirmed: schema-2 version fields, `LOAD_LIBRARY_SEARCH_SYSTEM32`,
  fixed-info/signature and conversion checks, multi-API/failure/direct tests,
  `success_note`/`all_available`, and the linked review record.
- Build/report: archived report is pinned to `2026-12-06T21:34:35Z
  e7067c440f01`; later commits (T-051) do not change the probe. A fresh run
  matches the report except `build`/`timestamp`.

New Low notes (non-blocking):

1. The archived report is explicitly pinned to `e7067c4`; the live binary later
   advanced with T-051. This is documented rather than silently regenerated.
2. `all_available` covers DLL availability only, not entry-point availability.
   This is now documented in the header, K-034 and `PROJECT_STATE.md`; inspect
   each `entry_points[].available` for export resolution.

**Verdict: T-047 fixes verified; T-053 closed.** No Critical, High or Medium
findings remain.
