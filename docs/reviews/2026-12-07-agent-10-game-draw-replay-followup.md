# T-091 review follow-up — implementing agent

Date: 2026-12-07
Review: `docs/reviews/2026-12-07-agent-10-game-draw-replay.md` (independent Agent 10)
Scope: immediate-context 20MTD draw replay; deferred capture remains out of scope
Status: findings addressed; re-verification below. This is not a second
independent review.

## H1 — shared originals across immediate/deferred vtables

Resolved by removing deferred-context and device `CreateDeferredContext*` hook
installation. `InstallDrawHooks` now returns immediately for any context whose
`GetType()` is not `D3D11_DEVICE_CONTEXT_IMMEDIATE`; `WrapDevice` no longer
installs device hooks; `VultraDevice::CreateDeferredContext` forwards without
instrumentation; and the draw hooks no longer branch into the deferred capture
path. The deferred staging code remains only as an explicitly commented,
uninstalled prototype for T-095. T-095 must add per-vtable/per-context original
tables and a probe that exercises both context types before re-enabling it.

Fresh post-review capture log (`%TEMP%\vultra-20mtd-postreview.log`) contains:

```
install immediate
install immediate
draw-hooks-repatched
index=0 ...
index=1 ...
```

No `install deferred` or command-list lines. The accepted 20MTD capture is
unaffected.

## M1 — staged proxy cleanup

Added `scripts/verify-cleanup.ps1`, a read-only check that hashes the built
proxies, scans the configured game directories for matching staged
`d3d11.dll`/`dxgi.dll`, checks for leftover game/Vultra processes, checks
`git ls-files '*.dxbc'`, and checks `%TEMP%\*.bgra`. The fresh post-review
capture was cleaned immediately after the process exited and the script
reported:

```
cleanup-check=ok
  staged-proxies=0
  game-processes=0
  tracked-dxbc=0
  temp-bgra=0
```

`BENCHMARKS.md` and the T-091 evidence text now record this verification.

## M2 — deferred full-capture path

Demoted to an uninstalled staging prototype. The code comments in
`device_wrapper.hpp` state that it does not capture constant buffers or full
blend state, cannot produce a replayable capture today, and is blocked on
per-vtable originals. K-047/K-048, ADR-039 and T-095 were updated; no deferred
capture is claimed.

## Low findings

- **L1:** The evidence `.txt` now mirrors the uniform-texture/alpha-1.0 limits,
  says depth-tested/depth-writing draws and depth attachments are out of scope,
  and notes that scissor is assumed full-target.
- **L2:** `control_detected` is now true only for the magenta-PS control.
  Texture/UBO runs set `perturbation_detected`/`ubo_perturbation_detected` and
  `negative_control_detected=true`. The four refreshed reports reflect this.
- **L3:** The parser rejects culling (`cull != NONE`), border-address samplers,
  comparison/anisotropic filters, unsupported filter modes, finite LOD ranges,
  and non-slot-0/per-vertex attributes. Captured min/max LOD are applied to the
  Vulkan sampler. Scissor remains documented as full-target.
- **L4:** Added `captured_draw_replay_rejects_unsupported_state`, a unit test
  that writes a manifest with `topology=1` and expects
  `outcome=unsupported-capture` with a triangle-list error. Test count is 65.
- **L5:** Added an explicit
  `COLOR_ATTACHMENT_OUTPUT -> TRANSFER` memory barrier before the readback copy.
- **L6:** K-048 documents that shader hashes are captured only through the base
  `ID3D11Device` `Create*Shader` methods; `ID3D11Device1/2/3` creation records
  hash 0 and is rejected.

## Re-verification

Release build: success (`/W4 /WX`). Unit tests: 65/65. CTest: 1/1.

Fresh capture replay with validation:

| Run | Outcome | Rendered checksum | max_delta | Mismatched |
|---|---|---|---|---|
| main | `game-draw-replayed` | `0xd3bee66eb0f86325` | 0 | 0 |
| magenta PS | `control-detected` | `0x943d4ba54321c325` | 223 | 2,073,600 |
| texture perturb | `perturbation-detected` | `0x7da76a5755f46b25` | 31 | 2,073,600 |
| UBO perturb | `ubo-perturbation-detected` | `0x7c4a05e1206ae325` | 255 | 1,036,800 |

`control_detected` is false for the texture and UBO runs; their specific
perturbation flags and `negative_control_detected` are true. Validation is
enabled and reports no errors.

## Remaining boundary

This remains an offline replay of one immediate-context draw. Deferred capture
is not implemented; in-process replacement, D3D11 writeback and a game frame
presented through Vultra are T-092. The uniform white texture and effective
alpha 1.0 mean filtering, blend factors/equation and Y orientation are bound but
not independently observable; the texture/UBO controls prove those captured
resources are actually used.
