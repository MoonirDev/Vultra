# Agent 10 review — real-game VS+PS translation

Date: 2026-12-07
Reviewer: Agent 10 (independent)
Scope: `06018da` VS+PS translation, evidence `4ac4bfc`; fixes in `1fd2bad`.
Verdict: **conditional acceptance (experimental)**; Medium evidence/documentation
issues fixed, follow-up verification requested.

## Verified

- Captured `shader_2_vs.dxbc` is `vs_4_0`, POSITION/COLOR, CB0[4], CB1[21];
  `game_matrix.vert` matches the assembly, including
  `cb1[17..20]` at the correct UBO offsets.
- Captured `shader_3_ps.dxbc` is the pass-through PS.
- The D3D11 app uses the exact DXBC bytes, POSITION/COLOR, 28-byte stride,
  identity CB0 (64 bytes) and CB1 (336 bytes) bound to b0/b1.
- The Vulkan UBO is 400 bytes: `cb0` at 0, `cb1` at 64, identity rows written at
  float indices `16 + (17+row)*4 + row`; SPIR-V reflection and `spirv-val` pass.
- Positive run: `max_delta=0`, reference `0x7e74e026bf3a2325`, rendered
  `0xca838611e1922325`, VS hash `0x9a2a922d7dd90590`, PS hash
  `0x391092b7a0b9817f`, validation enabled.
- Halved-triangle VS control: reference `0xd6bc8e2e1de61525`, rendered
  `0xca838611e1922325`, `max_delta=76`, exit 3, proving the supplied VS is used.
- PS-only and synthetic paths still pass; 61/61 tests at review time, quick
  benchmark and app capture pass.

## Findings and fixes

- **M1 — report note/label stale.** The note still said “synthetic vertex
  shader,” and any supplied VS was labelled `captured-vs`, including the
  negative control. Fixed: `translated_vs` is `supplied-vs` (or `harness-vs`),
  and the note branches on VS/PS vs PS-only, explicitly says a supplied VS may
  be a control identified by its hash.
- **M2 — PROJECT_STATE said only a PS was translated.** Updated current-state
  rows and narrative to the one VS/PS pair with identity matrices and harness
  draw.
- **M3 — COMPATIBILITY Games paragraph said only one PS.** Updated to the
  captured VS/PS pair and noted the external, non-embedded DXBC.
- **L1 — CLI help/banner said pixel shader.** Updated to VS/PS and “real-game
  shader translation.”
- **L2 — README inventory bullet said one pixel shader.** Updated to matching
  VS/PS pair.
- **L3 — TASKS T-088 omitted scope.** Added harness draw/no resources/pipeline
  state/external DXBC and K-046 reference.
- **L5 — negative-control sources were not reproducible.** Added
  `tests/shaders/game_vs_negative.hlsl`, `game_ps_red.hlsl` and fxc commands.
- **L6 — no unit test for the 400-byte identity layout.** Added
  `game_matrix_identity_uniform` (62 tests) with cb1 offset assertions.
- **L7 — checksum convention unexplained.** BENCHMARKS now states the reference
  hashes BGRA and the rendered image hashes RGBA.
- **L4 — unconditional D3DCompile dependency.** Remains; captured-DXBC runs do
  not compile HLSL, but the compiler DLL is present on the test machine. This is
  a Low cleanup item, not a correctness issue.

## Assessment

The captured VS is genuinely used, the matrix/UBO layout is correct, and the
VS+PS pair matches exactly. Scope remains one pair with identity matrices and a
harness draw; resources, pipeline state, game draw/frame and automatic DXBC
translation are not implemented. Follow-up verification of the evidence/docs
fixes is required before T-089 is accepted.
