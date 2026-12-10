# T-109 ninth increment: positive ABI 9 live depth replacement

Status: experimental, positive for the tested draw/adapter. The live 3-VB/IB/4-CB
bundle render is compared against the real post-draw RTV on the GPU; the gate
reaches `flag=1` and the existing post-draw fullscreen pass overwrites the RTV.
The default remains the accepted ABI 7 captured replay; the ABI 9 gate is opt-in.

## What changed from the negative gate run

The reference sums were already identical and the helper `flag_result` was
already 1; the earlier proxy log read `flag=0` because it read the flag after
releasing the keyed mutex. The log now reads while the flag mutex is held. A
test-only 16-byte readback of both four-word sums and the helper flag result is
used to prove the compare, without CPU image readback.

## Evidence

Build: `2026-12-10T11:32:24Z b4c2f6b1703b` (clean Release build).

Environment:

```text
VULTRA_LIVE_RENDER=1
VULTRA_LIVE_RENDER_POSTDRAW=1
VULTRA_LIVE_RENDER_POSTDRAW_CAPTURE=1
VULTRA_LIVE_RENDER_LIVE_BEFORE=1
VULTRA_LIVE_RENDER_LIVE_RESOURCES=1
VULTRA_LIVE_RENDER_LIVE_DEPTH_RESOURCES=1
VULTRA_LIVE_RENDER_DEPTH_REFERENCE=1
VULTRA_LIVE_RENDER_LIVE_DEPTH_PREFLIGHT=1
VULTRA_LIVE_RENDER_VALIDATION=1
VULTRA_LIVE_RENDER_EXTERNAL=1
VULTRA_LIVE_RENDERER=<vultra_live_render.dll>
VULTRA_DRAW_REPLACE_DIR=<20MTD draw-2 depth capture>
VULTRA_DRAW_REPLACE_INDEX=1
```

Result: 11 frames captured; the gate ran on 8 depth draws:

```text
postdraw-live-depth-reference=deferred
postdraw-live-depth-reference=applied
postdraw-live-depth-reference=flag=1
postdraw-flag=1
live depth reference pixel_diff mismatched=0 max_delta=0
```

Counts: 8 deferred, 8 applied, 8 reference `flag=1`, 8 `postdraw-flag=1`, 0
`flag=0`, 0 helper/copy failures, 8 helper `flag_result=1`, 8 logged sum pairs,
8 pixel diffs with `mismatched=0 max_delta=0`, 8 `live depth validation
enabled=1 messenger=1` lines, 0 Vulkan errors. The logged helper and reference
sums are identical on every run.

This means: for the 8 reached depth draws on this adapter, the live-bundle
render was **byte-identical** to the real post-draw RTV before the overwrite
(full RGBA pixel diff), the GPU flag was 1, and the existing post-draw pass
overwrote the RTV with the helper color. The diff does not read back the final
RTV after the fullscreen pass; it proves the helper render against the real
pre-overwrite target. `run.json` reports `exit_code=1` with
`capture_end_reason=frame-threshold`: that is the harness terminating the game,
not a helper failure.

## What this does and does not prove

Proves on the tested draw/adapter:

- live IA VB0-2/IB/VS CB0-3 packing and binding (with stride validation);
- the live KMT depth import/path and the cross-frame depth/pack caches;
- the same-frame GPU reference gate produces `flag=1`;
- the post-draw overwrite path runs with `postdraw-flag=1`;
- with the test-only diff enabled, the helper render is byte-identical to the
  real post-draw RTV (`mismatched=0 max_delta=0`) for every reached draw.

Does not prove:

- a readback of the final RTV after the fullscreen postdraw pass; the diff is
  helper-render vs the real pre-overwrite target;
- all frames (8/11 reached the depth draw in this run);
- a positive control (identical reference into both sums) or that the four-sum
  gate alone cannot collide; the pixel diff is test-only;
- AMD/Intel/WARP, a second game, or a GPU handle-leak measurement;
- live PS SRV/BC3 texture handling for other draws: the helper still uses the
  captured texture chain; this draw's texture happened to match the real frame.

## Remaining work

- Add a positive control and decide whether the four-sum gate needs a stronger
  always-on check before promoting the live bundle to the default.
- Test a second supported title (Aperture MSAA/sRGB or another capture).
- Cross-vendor runs and GPU handle-leak measurement.
- The helper still creates a Vulkan instance/device/pipeline per call; the
  D3D11 depth/pack caches are process-lifetime retained.

## Tests

`vultra_tests.exe`: 144 tests, 0 failures. CTest: 3/3. ABI 9 version/export/null
checks and the bad-ABI fixture (10) are updated. `verify-cleanup.ps1`: clean
(staged proxies/processes/temp outputs only; not a GPU handle-leak measurement).
