# Agent 10 review — real-game pixel-shader translation

Date: 2026-12-07
Reviewer: Agent 10 (independent)
Scope: `603bda2`/`5cba972`/`de5f35e` (T-086), fixes in `60ec2ec`.
Verdict: **conditional acceptance (experimental)**; High/Medium findings fixed,
follow-up verification requested.

## Verified genuine

- The captured 20 Minutes Till Dawn `shader_3_ps.dxbc` is 244 bytes with FNV-1a64
  `0x391092b7a0b9817f`; `fxc /dumpbin` shows `ps_4_0` and
  `mov o0.xyzw, v1.xyzw`.
- The D3D11 app loads that file and creates the PS from those exact bytes; a
  garbage file fails pipeline creation, and a red-output PS produces a red
  reference, proving the reference responds to the supplied DXBC.
- The Vulkan path uses the checked-in pass-through vertex/fragment translation;
  the fragment output matches the captured PS for this harness scene.
- The comparison is per-pixel/per-channel. The positive run is
  `reference=0x7e74e026bf3a2325`, `rendered=0xca838611e1922325`,
  `max_delta=0`; the red negative control is
  `reference=0x4b04d96d514c2325`, `max_delta=230`, exit 3.
- 61/61 tests, CTest 1/1, quick benchmark, app capture and the synthetic shader
  path all pass.

## Findings and fixes

- **High — Vultra proxy DLLs remained in the 20 Minutes Till Dawn install.**
  Both were removed after hash verification, and all tested game directories
  were checked for the exact proxy hashes. No staged proxy remains. The
  reprocessing documentation now explicitly requires removing them.
- **Medium — relative `--game-ps-dxbc` paths failed** because the child ran from
  the executable directory. The path is now resolved to an absolute path before
  reading and before launching the child. Verified from `%TEMP%` with a relative
  path: success, resolved absolute path in the report.
- **Medium — distinct-color wording was broader than the evidence.** Docs now
  say the color confirms the standalone synthetic app capture is not reused;
  the captured-PS selection is backed by code inspection and the archived red-PS
  negative control.
- **Medium — “no game shader was translated” statements contradicted T-086.**
  COMPATIBILITY, PROJECT_STATE and README now scope that statement to inventory
  mode and point to the separate translated-shader row.
- **Low — `.bgra` temp files leaked.** The raw file is now owned by an RAII
  guard; the read stream is closed before destruction. A successful run leaves
  zero `vultra-game-shader-*.bgra` files; 12 old leaked files were removed.
- **Low — HLSL `linear` interpolation.** GLSL's default `smooth` is the
  perspective-correct equivalent; the fragment shader documents this. The
  harness VS emits a constant color, so the mode is not observable.
- **Low — translated-shader identity absent.** The report now records the VS/PS
  SPIR-V hashes, D3D11 adapter/feature level, Vulkan GPU and render format.
- **Low — setup failures used the wrong outcome/exit code.** Missing/invalid
  input, app launch/exit failures and raw-read/size failures now report
  `outcome=setup-failed` and exit 2; render/reference mismatches remain exit 3.
- **Low — raw-format/row-pitch robustness.** The app requires BGRA8 and
  `RowPitch >= Width*4`, and releases a failed synthetic PS blob.
- **Low — adapter/format now recorded.** The report identifies the RTX 5060 on
  both APIs and `R8G8B8A8_UNORM`.
- **Low — test coverage.** JSON serialization is covered; relative-path,
  setup-failure and negative-control behavior were verified manually and the red
  control is archived.

## Assessment

The translated real-game pixel shader is genuine and exactly validated. The
scope is one pixel shader with a synthetic vertex shader/triangle; no game draw,
vertex shader, resource binding, pipeline state or game frame is translated.
The captured DXBC is not embedded or redistributed. Follow-up verification of
the fixes is required before T-087 is marked accepted.
