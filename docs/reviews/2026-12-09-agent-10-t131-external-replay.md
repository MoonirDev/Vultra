# Independent review - T-131 external-backend replay

Date: 2026-12-09
Reviewer: independent Agent 10 review pass
Scope: commit `c455385` and the T-131 evidence. Follow-up hardening was applied
and locally tested after the review; the verdict below applies to the reviewed
scope.

## Verdict

Accept for the documented experimental scope: the MIT `dxbc-spirv` secondary
backend, one captured 20MTD VS/PS pair, one synthetic 256x256 harness scene.
No Critical or High issues were found. The review independently reproduced
`max_delta=0`, `validation_error_count=0`, the same checksums and the same
DXBC/SPIR-V hashes. `spirv-val` passed both original and stripped modules, and
`vulkaninfo` confirmed NVIDIA's `shaderDenormFlushToZeroFloat32=false`.

Two Medium findings and several Low findings were raised. This note records
their resolution; the review remains limited to the stated scope.

## Findings and resolution

| ID | Finding | Resolution |
|---|---|---|
| M1 | Validation was not a success gate, and the error count could stay stale on early returns. | Added `ValidationCountGuard` so every `RenderSpirv` return refreshes the count. Added `validation_clean` (requested validation must be enabled with zero errors) and included it in `GameShaderProbeResult::success` and JSON. The replay still passes. |
| M2 | The external path hard-codes dxbc-spirv's `main` entry points, bindings 0/1 and 64/336-byte cb0/cb1. | Documented in `docs/DXBC_BACKEND.md`, the probe header and the CLI help. A different backend or interface needs entry-point/binding reflection before this path can be generalized; vkd3d-compiler remains unexercised. |
| L1 | An unmapped staging readback could be reported as an extent mismatch. | `RenderSpirv` now sets `render_ok=false` and preserves `"staging buffer was not mapped"`; the probe no longer overwrites it with the extent-mismatch text. |
| L2 | Only the 32-bit denorm mode is sanitized; 16/64-bit modes would remain. | Documented as a limitation. The captured pair is 32-bit only; a non-32-bit flush remains an open generalization item. |
| L3 | Suggestion to check `VkResult` from the device feature/property queries. | Not applicable: `vkGetPhysicalDeviceFeatures2` and `vkGetPhysicalDeviceProperties2` return `void` in Vulkan. A comment now records that unsupported values remain zero. |
| L4 | Stale header comments said only the pixel shader was captured. | Updated `shader_probe.hpp` to describe the hand-written and external paths and the 64/336 split. |
| L5 | `BENCHMARKS.md` referenced `run.log`; checksum ordering and validation summary were unclear. | Fixed to `run-log.txt`; added the BGRA/RGBA checksum-order note and the `validation_clean` field to the evidence. |
| L6 | Missing no-op/truncated/capability-only/non-magic rewrite tests. | Extended `spirv_strip_denorm_flush_32` and the JSON report test. |
| L7 | Backend identity is recorded from the VS translation only. | Documented: both stages use the same resolved backend in this probe. |

## Remaining limits

- The primary ADR-059 backend `vkd3d-compiler` is still unavailable and
  unexercised.
- The external path assumes dxbc-spirv output shape; entry-point/binding
  reflection is not implemented.
- The denorm fix-up is a compatibility path, not exact float-control semantics.
- One captured pair and one synthetic triangle, not a real game draw or in-game
  replacement.
