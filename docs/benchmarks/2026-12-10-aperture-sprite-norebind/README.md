# Aperture Desk Job - no-rebind sprite overwrite live verification

Status: experimental, one title, one draw, one adapter. This directory records
the first live runs of the Aperture sprite path after commit `4743784` removed
all OM render-target/UAV rebinding from `BlitColorTextureToRtv`. The path is
opt-in and fail-closed; it is not general translation.

Independent round-3 review:
`docs/reviews/2026-12-10-agent-10-t135-sprite-blit-r3.md` (accept; Low
findings only). The comment-accuracy (L1), `rtv=1` wording (L2) and raw test
log (L4) findings were corrected after the review, and the new
`aperture_sprite_blit_rejects_non_slot_zero_states` test closes most of L3
(multiple RTVs, sole RTV at slot 1, UAV slot 3). The remaining L3 gaps are
documented below. The comment and test corrections do not change runtime
behavior.

## What changed since the previous evidence

Commit `4743784` replaces the old save/rebind/KEEP approach:

- `BlitColorTextureToRtv` reads the bound RTVs with `OMGetRenderTargets` and
  fails closed unless the requested target is the sole bound RTV.
- It never calls `OMSetRenderTargets` or
  `OMSetRenderTargetsAndUnorderedAccessViews`. OM UAV bindings are therefore
  left structurally untouched; the earlier `D3D11_KEEP_UNORDERED_ACCESS_VIEWS`
  mechanism could not preserve a slot-0 UAV in a 0-RTV state.
- Depth testing is disabled with a temporary depth-stencil state, so an
  arbitrary bound DSV cannot reject the fullscreen triangle.
- The post-blit verification sentinel is selected from eight solid colors and
  must have a CPU checksum different from the sprite checksum; `post_match`
  also requires `post_checksum != verify_checksum`.

The previous live evidence in
`docs/benchmarks/2026-12-10-aperture-sprite-verify/` was produced by the
`4d24f50` build and remains historical evidence for the old KEEP-based
contract. It is superseded by this directory for the current source.

## Build and source

- Report build string:
  `Vultra 0.1.0 (Release, build 2026-12-10T18:08:07Z 23acff5e58cc-dirty)`.
- HEAD at link time was `23acff5`; the source changes under test were
  uncommitted and were committed unchanged as `4743784` immediately after the
  build. The dirty id is therefore expected. Source identity is established by
  build/commit timing, not by a cryptographic source hash.
- The test binary from the same build ran 151 tests with 0 failures
  (SHA-256 `96F39EDADD63FF9706CB180760AC8B9BC52E963B0F77A7AD7B9532EE3852343B`);
  the raw output is committed as `tests-output.txt`. A later test-only
  increment added `aperture_sprite_blit_rejects_non_slot_zero_states`; the
  suite now registers 152 tests. On the fresh build every Aperture test passes
  but 150/152 run because Smart App Control blocks loading the freshly linked
  `vultra_live_render.dll` for `live_renderer_abi_errors` and
  `live_renderer_rejects_malformed_capture` (CodeIntegrity event 3077).
- Helper: `build\bin\vultra_live_render.dll`, staged next to `deskjob.exe` only
  for the runs because Smart App Control blocks loading the fresh unsigned
  helper from the repository path into the game; removed after each run.
- Adapter: NVIDIA GeForce RTX 5060, LUID `00000000:000104dd`, vendor `0x10de`,
  device `0x2d05`, Vulkan 1.4.357.

## Runs

Common command shape:

```powershell
vultra_bench.exe --translation-game-shaders `
  --game-exe "D:\SteamLibrary\steamapps\common\Aperture Desk Job\game\bin\win64\deskjob.exe" `
  --game-args "-windowed -w 1280 -h 720" `
  --json shader-report.json
```

Common environment:

```text
VULTRA_LIVE_RENDER=1
VULTRA_LIVE_RENDER_POSTDRAW=1
VULTRA_LIVE_RENDER_APERTURE_SPRITE=1
VULTRA_LIVE_RENDER_SHARED=0
VULTRA_LIVE_RENDER_VALIDATION=1
VULTRA_LIVE_RENDERER=<game bin>\vultra_live_render.dll
VULTRA_LIVE_RENDER_LOG=<vulkan-log.txt>
VULTRA_DRAW_REPLACE_DIR=%TEMP%\vultra-aperture-idx10-reviewfix
VULTRA_DRAW_REPLACE_INDEX=10
VULTRA_DRAW_CAPTURE=<draw log>
```

| Run | Extra flag | Result |
|---|---|---|
| Normal | none | `match=1`, `post-blit-match=1 poison=0`, `replaced` |
| Poison | `VULTRA_LIVE_RENDER_APERTURE_SPRITE_POISON=1` | `poison=1 changed=1`, `post-blit-match=1`, `replaced` |
| Wrong sprite | `VULTRA_LIVE_RENDER_APERTURE_SPRITE_WRONG=1` | `match=0`, `discarded-mismatch` |

All three helper logs report
`control=0/1 validation_enabled=1 messenger=1 validation_errors=0`.
All three benchmark reports have `capture_errors=0`, `format=29`,
`width=1280`, `height=720`, `success=true`, and the same frame checksums
`0xd395e456e4e72325` / `0x3f6f41105ca8d063`; 10, 11 and 11 frames were
captured for the poison, wrong and normal runs respectively.

## Observed checksums

- Reference, sprite and post-blit target:
  `56bf7d97,36a2a9e2,166ed019,983f19f9`.
- Poisoned target after clear:
  `58cb8c61,f8316c25,aa753065,1b69edd2` (`changed=1`).
- Forced wrong sprite:
  `fd545fdc,61a79b6b,620cfb60,67efc50d` (`match=0`).

The poisoned run proves the blit overwrote the target: the clear changed the
checksum, then the post-blit resolve returned the sprite checksum. The wrong
control proves the gate discards a mismatched sprite instead of writing it.

## Draw log

The captured sprite draw is `index=10` and logs one non-null RTV (`rtv=1`).
The `rtv` field is a count, not a slot index; the successful `replaced` outcome
confirms the blit's slot-0 sole-RTV check passed. The next entry is `index=11`;
the blit itself is not a game draw ordinal. Each run has exactly one
`aperture-sprite=prepared` and one terminal `replaced` or
`discarded-mismatch`.

## What this evidence does not show

- It does not bind a live OM UAV at the sprite draw, so it does not directly
  observe UAV preservation in the game. The WARP tests
  `aperture_sprite_blit_requires_sole_bound_target` (0 RTV + UAV slot 0) and
  `aperture_sprite_blit_rejects_non_slot_zero_states` (multiple RTVs, sole RTV
  at slot 1, UAV slot 3 preserved) cover the structural cases; the no-rebind
  code path makes preservation structural.
- It does not cover multiple RTVs at the target draw; the new code fails closed
  if the target is not the sole RTV. The WARP test covers that fail-closed path.
- OM UAV slots 2 and 4-7, an issued predicate and the poison/post sequence as a
  unit test remain uncovered.
- It is one title, one draw, one adapter and a captured-state replay, not
  general live translation.
- The poison flag is diagnostic and clears the real target.
- No cross-vendor (AMD/Intel/WARP game) coverage and no cross-frame repeated
  replacement are claimed.

## Files

- `vulkan-log-normal.txt`, `vulkan-log-poison.txt`, `vulkan-log-wrong.txt` -
  helper logs, including the validation-enabled replay line.
- `draw-normal.txt`, `draw-poison.txt`, `draw-wrong.txt` - proxy draw logs.
- `shader-report-normal.json`, `shader-report-poison.json`,
  `shader-report-wrong.json` - benchmark reports with build id and capture
  checks.
- `run-environment.txt` - exact commands and environment.
- `verification.txt` - extracted verification lines and file hashes.
- `tests-output.txt` - raw `vultra_tests.exe` output for the 151/0 live-run
  build.
- `tests-output-postreview.txt` - raw output for the 152-test post-review build
  (150 pass; two live-renderer tests blocked by Smart App Control).
- `run-summary.json` - machine-readable summary.
