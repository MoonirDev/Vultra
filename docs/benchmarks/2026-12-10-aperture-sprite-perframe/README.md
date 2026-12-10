# Aperture Desk Job - per-frame sprite replacement

Status: experimental, one title, one draw pattern, one adapter. This increment
adds an opt-in per-frame match for the Aperture sprite path:
`VULTRA_LIVE_RENDER_APERTURE_SPRITE_PERFRAME=1` makes the post-draw replacement
match the within-frame draw ordinal instead of the process-global ordinal. The
default remains the global single-draw match.

## Investigation: why the earlier draw log looked like one frame

A 12-second manual run with `VULTRA_LIVE_RENDER_FRAME_LOG=1` and
`VULTRA_DXBC_CAPTURE_DIR` set produced 8,859 draw-log lines, 80
`postdraw-frame-reset` lines and 8,775 draws. The captured sprite shader pair
(`vs=0x6fcd67ae46a8a71f`, `ps=0x919ce09b6e36b718`) appeared 48 times, once in
each of the 48 frames where that pair appeared (80 frame resets total). The
earlier benchmark log had only 12 draws
because the 10-frame capture threshold stops the game early, not because frame
resets were broken. Present/Present1 frame resets work; the sprite is the first
draw of each frame in the observed loading sequence.

## Change

- `LiveRenderApertureSpritePerFrameEnabled()` parses
  `VULTRA_LIVE_RENDER_APERTURE_SPRITE_PERFRAME` as exact `1`.
- `HookDrawIndexed` uses `frame_ordinal` for the Aperture sprite path when the
  flag is set; the preflight path and the default sprite path keep the global
  ordinal. Every match still goes through `ReplacementMatchesDraw` (arguments,
  viewport, topology, scissor, VS/PS hashes).
- Unit test `aperture_sprite_opt_in_flags_require_exact_one` covers the new
  flag parsing.

## Live run

Build: `Vultra 0.1.0 (Release, build 2026-12-10T19:08:57Z ef111cb27d01-dirty)`.
HEAD at link time was `ef111cb`; the per-frame source changes were committed
immediately after the build, so the dirty id is expected. Source identity is
timing-based.

Command shape:

```powershell
vultra_bench.exe --translation-game-shaders `
  --game-exe "D:\SteamLibrary\steamapps\common\Aperture Desk Job\game\bin\win64\deskjob.exe" `
  --game-args "-windowed -w 1280 -h 720" `
  --json shader-report.json
```

Environment:

```text
VULTRA_LIVE_RENDER=1
VULTRA_LIVE_RENDER_POSTDRAW=1
VULTRA_LIVE_RENDER_APERTURE_SPRITE=1
VULTRA_LIVE_RENDER_APERTURE_SPRITE_PERFRAME=1
VULTRA_LIVE_RENDER_SHARED=0
VULTRA_LIVE_RENDER_VALIDATION=1
VULTRA_LIVE_RENDERER=<game bin>\vultra_live_render.dll
VULTRA_LIVE_RENDER_LOG=<vulkan-log.txt>
VULTRA_DRAW_REPLACE_DIR=%TEMP%\vultra-aperture-idx10-reviewfix
VULTRA_DRAW_REPLACE_INDEX=0
VULTRA_DRAW_CAPTURE=<draw log>
```

The helper was staged next to `deskjob.exe` for the run because Smart App
Control blocks loading the fresh unsigned helper from the repository path into
the game; it was removed after the run.

## Result

- `frames_captured=11`, `capture_errors=0`, `success=true`, frame checksums
  `0xd395e456e4e72325` / `0x3f6f41105ca8d063`.
- Draw log: 8 draws, 6 `aperture-sprite=prepared`, 4 `match=1`, 2 `match=0`,
  4 `replaced`, 4 `post-blit-match=1`, 2 `discarded-mismatch`.
- The sprite draws are global ordinals 2-7, each with `postdraw-frame=0`,
  proving the within-frame match repeats.
- Matched reference/sprite/post checksum:
  `56bf7d97,36a2a9e2,166ed019,983f19f9`.
- The two discarded frames had a different live reference
  (`522d282b,eab9d591,8d65f21c,b15a7d11`) and were not written, so the
  fail-closed gate is exercised per frame.
- All six helper replay lines report
  `control=0 validation_enabled=1 messenger=1 validation_errors=0`.
- Tests: 153 registered. The new `aperture_per_frame_match_truth_table` passes;
  the truth-table build runs 149/153 because Smart App Control blocks four
  freshly linked binaries (`vultra_dxbc_spirv.exe` for two CLI tests,
  `vultra_d3d11_proxy.dll`/staged copy for two proxy tests; CodeIntegrity event
  3077). The pre-truth-table binary passed 152/0 on a rerun. These are
  environment blocks, not assertion failures.

## Limits

- One title, one loading-sequence draw pattern, one adapter (RTX 5060, LUID
  `00000000:000104dd`).
- The helper still creates a Vulkan instance/device/pipeline per replacement;
  six prepares/replays took several seconds (each replay creates two Vulkan
  device sequences) and four were replacements. No caching or frame-rate
  claim.
- The two mismatched frames had a different full live target reference
  (`522d282b,eab9d591,8d65f21c,b15a7d11`); the gate does not isolate which
  sub-region changed. The capture is a static snapshot, so only identical
  frames are replaced.
- The process-global ordinal, deferred contexts, multiple swapchains and
  Present2 are not covered; the known residuals are documented in K-052e.
- Captured-state replay, not general live translation.
- No poison/wrong-sprite control was repeated in per-frame mode; those controls
  remain covered by the single-draw evidence.

## Files

- `draw-perframe.txt` - proxy draw log with the per-frame match sequence.
- `vulkan-log.txt` - helper logs with six validation-enabled replays.
- `investigation-draw-framelog.txt` - 12-second frame-reset investigation log.
- `shader-report.json` - benchmark report with build id and frame capture.
- `bench-output.txt` - benchmark stdout/stderr tail.
- `tests-output.txt` - pre-truth-table 152/0 `vultra_tests.exe` rerun.
- `tests-output-153.txt` - truth-table build (149/153; four SAC-blocked
  binaries).
- `run-environment.txt` - exact command and environment.
- `verification.txt` - extracted lines and hashes.
- `run-summary.json` - machine-readable summary.
