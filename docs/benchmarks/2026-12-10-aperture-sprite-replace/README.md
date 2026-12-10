# Aperture live sprite render and MSAA RTV replacement (T-135 increment 3)

Status: experimental, one title, one draw, one adapter. This is the original
increment-3 evidence, built from source `cb04161` with a dirty build id.

> **Superseded for overwrite verification:** the follow-up
> `docs/benchmarks/2026-12-10-aperture-sprite-verify/` fixes the blit state
> restoration and adds a post-blit resolve, a poisoned-target proof and a
> forced wrong-sprite control on clean build `403bec4`. This file remains the
> historical record of the first successful match/blit.

Build: `2026-12-10T15:13:04Z e05c0d8f2880-dirty` (source committed as
`cb04161`). The dirty build is the code under test; a clean rebuild was later
blocked by Smart App Control.

## Result

```text
aperture-sprite=prepared
aperture-sprite=match=1
  reference=56bf7d97,36a2a9e2,166ed019,983f19f9
  sprite   =56bf7d97,36a2a9e2,166ed019,983f19f9
aperture-sprite=replaced
```

Vulkan validation was requested; the log contains 0 `ERROR`/VUID lines.

A second live run produced a real mismatch and correctly discarded it:

```text
aperture-sprite=prepared
aperture-sprite=match=0
  reference=522d282b,eab9d591,8d65f21c,b15a7d11
  sprite   =56bf7d97,36a2a9e2,166ed019,983f19f9
aperture-sprite=discarded-mismatch
```

This shows the captured before-image does not always match the live frame;
replacement is fail-closed. A live-before patch exists in the external patch
`%TEMP%\vultra-t135-livebefore-postblit.patch` but could not be built/run because
Smart App Control blocked every freshly rebuilt `vultra_bench.exe`.

## What happens

1. At draw-10 prepare, the proxy creates a single-sample 1280x720 shared KMT
   sRGB texture for the sprite output and keeps the real 4x MSAA RTV.
2. After the real draw, the proxy resolves the real RTV into a second legacy KMT
   texture and reads it back through D3D11.
3. ABI 10 `VultraLiveRenderApertureSpriteToKmt` replays the captured sprite
   (captured before-image + BC1 sRGB sampling + PS CB0 + source-alpha blend),
   uploads the rendered pixels into the sprite KMT texture through Vulkan, and
   returns the rendered checksum.
4. The proxy reads the sprite KMT texture back through D3D11. If the sprite
   checksum differs from the live reference, it logs
   `aperture-sprite=discarded-mismatch` and leaves the real draw intact.
5. On a match, a fullscreen D3D11 pass writes the sprite texture into the real
   4x MSAA RTV and logs `replaced`. This original run did not read the target
   back after the blit; the follow-up does.

## Files

- `sprite-draw.txt` - raw proxy log with prepared/match/replaced.
- `negative-control.txt` - live mismatch with discard (no overwrite).
- `vulkan-log.txt` - helper Vulkan instance/device log.
- `shader-report.json` - shader-capture report for the run.
- `run-summary.json` - build, adapter, checksums and limits.

## Limits

- This original run did not read the final RTV back after the blit; `replaced`
  means the fullscreen pass submitted successfully. The follow-up closes this
  gap with a post-blit resolve and a poisoned-target proof.
- The helper uses the captured before-image/BC1/CB0, not a general live
  translation of Aperture state.
- One draw/title/adapter. No AMD/Intel/WARP coverage, no second title, no
  general D3D11 translation.
- The dirty build id reflects the Smart App Control block on fresh binaries;
  the source is committed at `cb04161`.
- The post-blit diagnostic experiment was reverted because the rebuilt binary
  could not run under Smart App Control.

## Next step

See `docs/benchmarks/2026-12-10-aperture-sprite-verify/` for the review fixes,
post-blit overwrite proof and fail-closed control.
