# External-backend frame-sequence replay (T-145)

Status: experimental. The sequence API/CLI plumbing and failure paths executed;
no successful external replay yet because the external DXBC backend is
unavailable in this environment.

## Change

- `RunCapturedFrameSequence` accepts `shader_dir`/`external_backend` and passes
  them to every per-draw `RunCapturedDrawReplay`.
- The sequence CLI reuses `--draw-replay-external-backend
  --draw-replay-shader-dir`; missing shader dirs are rejected before replay.
- JSON carries `external_backend`, `shader_dir` and per-draw `translator`.
- The per-draw `translator` is propagated through the specialized hand-written
  depth/aperture/color replay paths as well.
- The opt-in test covers external mode with a missing shader dir and, when
  `VULTRA_FRAME_SEQUENCE_SHADER_DIR` is set, either an unavailable-backend
  failure or the textured-Unity-only rejection.

## Executed evidence

Full suite: 165 tests, 0 failures on build
`2026-12-11T00:14:23Z 6e34c202122c-dirty`. The configured-backend CLI case
ran on the clean `2026-12-11T00:33:07Z eb006199b778` build.

CLI without a shader dir (exit 2):

```text
--draw-replay-external-backend requires --draw-replay-shader-dir <dir>
```

CLI with the 806-810 shader inventory and no configured backend (exit 3):

```text
Frame sequence replay failed: draw 1 did not produce a replay image:
external vertex shader translation failed (unsupported-backend)
```

CLI with `VULTRA_DXBC_SPIRV_BACKEND=%TEMP%\dxbc-spirv-src\build\tools\dxbc_compiler.exe`
(exit 3):

```text
Frame sequence replay failed: draw 2 did not produce a replay image:
external draw replay currently supports the textured Unity draw only
```

With the built `dxbc_compiler.exe` configured, draw 1's external translation
succeeds and draw 2 is rejected by the textured-Unity-only limitation. Without
the backend configured, draw 1 fails `unsupported-backend`. Both reports have
`external_backend=true`; the configured case has draw 1's translator
`external-backend`.

## Limits

- External translation works for draw 1 only when a DXBC-to-SPIR-V backend is
  configured; no successful full-chain external replay exists.
- External mode currently supports the textured Unity draw only; depth,
  Aperture, color and other hash pairs are rejected before translation.
- The 2593-2602 capture succeeded (T-146) but the generic replay rejects it at
  the depth-testing gate; that target also needs per-draw external
  generalization and depth support.
- One title/adapter; no Vulkan validation run for this increment.

## Files

- `tests-output.txt` - full 165-test run.
- `cli-missing.txt` - missing-shader-dir rejection.
- `cli-mixed.txt` - external attempt with the inventory.
- `sequence-report.json` - report with the external fields.
- `run-summary.json`, `verification.txt` - provenance and hashes.
