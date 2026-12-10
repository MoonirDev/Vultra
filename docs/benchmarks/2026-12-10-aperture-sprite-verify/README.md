# Aperture sprite overwrite verification (T-135 review fixes)

Status: experimental, one title, one draw, one adapter. This increment fixes
the independent review findings on the sprite replacement path and adds a
positive overwrite proof plus a deterministic fail-closed control.

Build: `Vultra 0.1.0 (Release, build 2026-12-10T16:20:33Z 403bec4a53d4)`,
clean tree at commit `403bec4`.

## Result: correct sprite, poisoned target

The live pre-draw checksum matched the replayed sprite. The proxy then cleared
the real 4x MSAA target to magenta and blitted the sprite. The resolve after
the blit matched the sprite checksum, which is only possible if the blit wrote
the target:

```text
aperture-sprite=prepared
aperture-sprite=match=1
  reference=56bf7d97,36a2a9e2,166ed019,983f19f9
  sprite   =56bf7d97,36a2a9e2,166ed019,983f19f9
aperture-sprite=poison=1
aperture-sprite=post-blit-match=1 poison=1
  reference=56bf7d97,36a2a9e2,166ed019,983f19f9
  sprite   =56bf7d97,36a2a9e2,166ed019,983f19f9
  post     =56bf7d97,36a2a9e2,166ed019,983f19f9
aperture-sprite=replaced
```

## Result: forced wrong sprite, discarded

A deterministic control swaps the sprite pixel shader for a magenta control
shader. The helper checksum differs from the live reference; the proxy logs
`discarded-mismatch` and does not touch the target:

```text
aperture-sprite=prepared
aperture-sprite=match=0
  reference=56bf7d97,36a2a9e2,166ed019,983f19f9
  sprite   =fd545fdc,61a79b6b,620cfb60,67efc50d
aperture-sprite=discarded-mismatch
```

Both runs used the same reference frame checksum, so the positive and negative
cases are a direct A/B pair.

## Review fixes covered

- The blit saves and restores all RTVs, the DSV, VS/PS/GS/HS/DS shaders and
  class instances, predication, input layout/topology, blend, depth-stencil,
  rasterizer, PS SRV slot 0, and all 16 viewports/scissors. OM UAVs are left
  untouched by passing `NumUAVs=0`.
- The blit calls the proxy's original `Draw` function, so it no longer appears
  as a game draw ordinal. The run log has no `index=11 type=Draw count=3`.
- The target is resolved and read back after the blit; `replaced` is logged
  only when the post-blit checksum equals the sprite checksum.
- `GetDeviceRemovedReason` is checked after the draw.
- Replay validation is required and logged before the KMT import; both logs
  show `messenger=1 validation_errors=0`.
- The replay and the KMT import select the same adapter LUID and fail closed
  when the LUID is unavailable.
- Non-coherent upload memory is explicitly flushed.
- The reference resolve texture no longer requests sharing.
- A WARP unit test binds a marker SRV and two viewports/scissors, runs the
  blit, and verifies the state is restored and the target contains the source
  color: `149` tests, `0` failures.

## Files

- `poison-draw.txt` - positive run with the poisoned target.
- `wrong-sprite-draw.txt` - forced wrong-sprite run.
- `vulkan-poison.txt` / `vulkan-wrong-sprite.txt` - helper logs including the
  replay validation line.
- `shader-report-poison.json` / `shader-report-wrong-sprite.json` - bench
  reports with the clean build id.
- `builder-tests.txt` - unit test result.

## Limits

- One title, one draw, one adapter (NVIDIA RTX 5060). No AMD/Intel/WARP game
  coverage, no second title, no general D3D11 translation.
- The helper replays captured Aperture state (before-image, BC1 chain, PS CB0),
  not a general live translation.
- The poison flag is a diagnostic proof. It clears the real target before the
  blit, so it must only be used in a controlled capture run. The normal path
  still verifies the post-blit resolve, but without poison that check proves
  consistency, not causality.
- The post-blit readback adds a full resolve and readback per replacement; this
  is acceptable for the experimental proof but not a production hot path.
- The sprite path is opt-in: `VULTRA_LIVE_RENDER_APERTURE_SPRITE=1`.
