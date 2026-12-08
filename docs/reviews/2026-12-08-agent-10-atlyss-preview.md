# Agent 10 review — T-117 more-than-four constant-buffer replay

Reviewed implementation `da2e8ea` and evidence `a5bd7ec`/`3ac0a17`. The reviewer
reproduced the replay, controls, gate and the 81-test suite on RTX 5060 and
disassembled the captured DXBC.

## Verdict

**Accepted as experimental for the one-draw scope. No Critical/High code
defects.** The VS genuinely reads six constant buffers (CB0 UV, CB1 fog scale,
CB2 spherical-harmonic ambient, CB3 world/normal, CB4 view-projection, CB5 fog
density); the PS reads CB0-CB2 and t0. The hand translation matches the DXBC
instruction-for-instruction, including the tangent-space swizzle and the
`exp`/`log` mapping. D16 sizing, the stride-0 color expansion and the
negative-height/CCW culling mapping are correct.

## Findings and disposition

**Medium 1 — duplicate ADR numbers.** The new T-116/T-117 decisions reused
ADR-041/042, which already existed. Fixed: the new entries are **ADR-046**
(multi-SRV/stencil capture) and **ADR-047** (more-than-four CB capture).

**Medium 2 — stale coverage claims.** `PROJECT_STATE.md` and
`ARCHITECTURE.md` still listed "constant buffers beyond four VS CBs" as
uncovered. Fixed: both now say six VS CBs are covered by T-117 and keep
non-trivial stencil, MRT, additional PS CBs, instancing/indirect and varied D32
depth as open.

**Medium 3 — rasterizer front-face/bias/scissor not captured.** The proxy now
records `FrontCounterClockwise`, `DepthBias`, `SlopeScaledDepthBias`,
`DepthBiasClamp` and `ScissorEnable` in the manifest. The ATLYSS preview loader
rejects non-default values when those fields are present. The archived T-117
capture predates the fields; it used the D3D defaults and the exact match proves
the CCW mapping for this capture. A future capture will carry and validate the
state explicitly.

**Low 4 — test gaps.** The unit test covers a missing sixth CB; there is still
no pure-unit test for the stride-0 expansion, D16 aspect identity, attribute
remap or the gate exit codes, and the Vulkan replay does not read back depth
(the 2,171-byte depth-write figure comes from the D3D capture). The GPU replay,
controls and gate integration cover these paths operationally. A depth readback
and byte-layout unit test remain follow-ups.

**Low 5 — evidence hygiene.** The CB5/depth-control JSON reports use the generic
replay note; the perturbation is identified by the capture directory and prose.
The docs name both controls explicitly. Adding a structured control field is a
follow-up.

**Low 6 — selector documentation.** `MIN_VS_CBS`/`MIN_PS_CBS` count bound slots,
not consumed buffers; `VULTRA_DRAW_CAPTURE_LIMIT` raises the log cap. Both are
now documented in `BENCHMARKS.md`.

**Low 7 — shader nits.** The fragment comment now says it rotates the sampled
color vector, not a tangent-space normal; the VS CB2 declaration now matches the
DXBC `CB2[46]` range.

## Remaining limitations

This is one hand-written shader pair from one draw, with a D3D-default
rasterizer state. Additional PS CBs beyond three, non-trivial stencil, MRT,
instancing, indirect draws, varied D32 depth and multiple-game coverage remain
open. The AMD iGPU differs by 8 pixels/max 1; exactness is claimed only for the
reviewed RTX 5060/3050 runs.
