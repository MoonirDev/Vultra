# Agent 10 review: T-133 live in-process external shaders

Date: 2026-12-09
Reviewer: Agent 10 (independent review subagent)
Scope: commits `f9be74f` and `bf275c0`, then uncommitted review fixes
Verdict: **conditional accept** for the one-draw experimental scope; no Critical
findings. A follow-up review of the fixes is requested.

## Findings and dispositions

### M1 — device-scope rationale (disputed by evidence, docs corrected)

The reviewer argued that `vulkanMemoryModelDeviceScope` is unnecessary because
the GPU-checksum compute shader uses plain `atomicAdd` and its SPIR-V declares
only `OpCapability Shader`.

Direct disassembly of `build/generated/image_checksum.comp.spv` shows four
`OpAtomicIAdd` instructions with scope operand `%uint_1` (Device) targeting the
result storage buffer. The external path enables `vulkanMemoryModel` for the
translated VS/PS, so VUID-RuntimeSpirv-vulkanMemoryModel-06265 applies: with
`vulkanMemoryModel` enabled and `vulkanMemoryModelDeviceScope` disabled, Device
memory scope must not be used. The feature is therefore required by the current
design, not optional. The earlier docs incorrectly said the atomics were on
Workgroup storage; that wording is corrected in the README, CHANGELOG,
BENCHMARKS and DXBC_BACKEND records.

### M2 — external mode was not enforced at the boundary (fixed)

The harness defaulted `translator` from the requested flag and treated missing
exports as clean; the proxy skipped the draw on helper success without requiring
positive external evidence.

Fixes:

- The harness now uses `ExternalLiveEvidenceMatches`; in external mode it
  requires the translator export, a non-empty `external-backend` value, and the
  validation-error export before `external_verified`/`validation_clean` can be
  true. Missing or empty evidence fails closed.
- The proxy logs `live-render-shared-external=verified` only when the translator
  export returns `external-backend` and the validation export is present when
  validation was requested. Otherwise it logs `external-unverified`, marks the
  helper failed, and does not skip the draw.
- Environment-variable writes are checked and the non-external branch clears the
  external shader directory.

### M3 — fail-closed/fallback coverage (fixed)

Added unit tests for the boundary predicate (missing export, null/empty
translator, `hand-written`, `external-backend`), the missing-shader-dir setup
failure, and the new DLL exports. Added an in-game missing-shader-dir control:
`live-render-shared-external-unverified`, `validation=unavailable`,
`status=failed`, zero `replace-skip`; the original D3D11 draw ran. The full
external success path remains evidenced by the 20MTD run and the ABI harness.

## Low findings

| ID | Finding | Disposition |
|---|---|---|
| L1 | Harness validation error misattributed to negative cases | Fixed: explicit validation/external error branches |
| L2 | Proxy logged `validation-errors=0` when validation was disabled | Fixed: logs `disabled` unless validation was enabled |
| L3 | Stale helper duration in docs | Fixed: refreshed ~210 ms from the current run |
| L4 | Vulkan-log wording implied it contained validation errors | Fixed: validation count attributed to the proxy log |
| L5 | In-game log lacked timestamp/PID/build | Documented as a limit; build is recorded in the capture JSON |
| L6 | CLI help omitted external live-shared form | Fixed in usage/help text |
| L7 | Harness environment leakage/unchecked writes | Fixed: writes checked, non-external branch clears shader dir |
| L8 | Returned validation count could miss NRVO | Fixed: live gating reads the atomic snapshot; `RenderSpirv` paths keep the struct field |
| L9 | Hard-coded Unity hash gate / broad PS remap | Documented as a current assumption; not generalized |

## Evidence

- `docs/benchmarks/2026-12-09-t133-live-external-draw/`
- `build/generated/image_checksum.comp.spv` disassembly (Device scope `%uint_1`)
- VUID-RuntimeSpirv-vulkanMemoryModel-06265 from the Vulkan SDK
  `validusage.json`

## Remaining limits

One captured draw/snapshot, one 1920x1080 RGBA8 target, shared-texture path with
a 16-byte GPU-checksum readback (T-107), secondary `dxbc-spirv` only,
`vkd3d-compiler` unavailable, denorm fix-up not exact float-control semantics,
and no general game compatibility. The hard-coded Unity hash gate still limits
which captures reach the external live path.
