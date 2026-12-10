# Aperture sprite overwrite verification (T-135 review fixes)

Status: experimental, one title, one draw, one adapter. This increment fixes
the independent review findings on the sprite replacement path and adds a
positive overwrite proof plus a deterministic fail-closed control. The live runs
below were executed on the `4d24f50` build, which used
`D3D11_KEEP_UNORDERED_ACCESS_VIEWS`. Round-2 review established that KEEP does
not preserve UAV slots below `NumRTVs`; the final source removes OM rebinding
entirely (see "Round-2 follow-up" below). The final no-rebind path was
subsequently executed live; see
`docs/benchmarks/2026-12-10-aperture-sprite-norebind/`.

## Build and evidence provenance

Embedded build id: `Vultra 0.1.0 (Release, build 2026-12-10T16:55:10Z
273459ebb2fd-dirty)`. The binaries were linked from the working tree that
became commit `4d24f50`; the commit was created after the link, so the embedded
id names the previous commit and is marked dirty.

A clean rebuild of `4d24f50` exists but could not be executed: Smart App
Control is in enforcement mode (`VerifiedAndReputablePolicyState=1`) and
Code Integrity blocked the freshly linked executables and helper DLL with
event 3077, both in the repository and in `%TEMP%`. The run-time working tree
was clean at `4d24f50`; the evidence binaries differ from a clean `4d24f50`
build only in the embedded version string. This limitation is repeated in
`run-summary.json` and `verification.txt`; no clean-`4d24f50` execution claim
is made.

## Result: correct sprite, poisoned target

The live pre-draw checksum matched the replayed sprite. The proxy then cleared
the real 4x MSAA target to magenta, verified that the clear changed the target
checksum, and blitted the sprite. The resolve after the blit matched the sprite
checksum, which is only possible if the blit wrote the target:

```text
aperture-sprite=prepared
aperture-sprite=match=1
  reference=56bf7d97,36a2a9e2,166ed019,983f19f9
  sprite   =56bf7d97,36a2a9e2,166ed019,983f19f9
aperture-sprite=poison=1 changed=1
  checksum =58cb8c61,f8316c25,aa753065,1b69edd2
aperture-sprite=post-blit-match=1 poison=1
  reference=56bf7d97,36a2a9e2,166ed019,983f19f9
  sprite   =56bf7d97,36a2a9e2,166ed019,983f19f9
  post     =56bf7d97,36a2a9e2,166ed019,983f19f9
aperture-sprite=replaced
```

The poison clear is now read back and compared with the sprite checksum. A
clear that leaves the target unchanged logs
`aperture-sprite=discarded-poison-ineffective` and does not blit. The post-blit
resolve goes into a pre-cleared verification texture (reused, not freshly
allocated), so a failed resolve cannot silently preserve the pre-blit content.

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

## Review fixes covered by the executed `4d24f50` build

- `D3D11_KEEP_UNORDERED_ACCESS_VIEWS` was passed on both
  `OMSetRenderTargetsAndUnorderedAccessViews` calls. This preserved UAV slots at
  or above the new RTV count; round 2 established that it does not preserve
  slots below `NumRTVs`, so this mechanism is superseded by the no-rebind
  contract in the next section.
- The blit saves and restores the state it changes: all RTVs (up to
  `D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT`), the DSV, VS/PS/GS/HS/DS shaders
  and class instances, predication, input layout/topology, blend,
  depth-stencil, rasterizer, PS SRV slot 0, and all 16 viewports/scissors.
  Viewport and scissor restore now also handles the zero-viewport case. It does
  not save or restore IA vertex/index buffers, samplers or PS SRV slots above
  slot 0; those are not explicitly bound by the blit, though the runtime may
  unbind views that conflict with a newly bound render target. The final
  no-rebind contract avoids that runtime unbinding entirely.
- The blit calls the proxy's original `Draw` function, so it no longer appears
  as a game draw ordinal. The run log has no blit draw entry after draw 10.
- The target is resolved and read back after the blit; `replaced` is logged
  only when the post-blit checksum equals the sprite checksum.
- `GetDeviceRemovedReason` is checked after the draw and after the poison and
  post-blit resolves.
- Replay validation is required and logged before the KMT import; both logs
  show `messenger=1 validation_errors=0`.
- The replay and the KMT import select the same adapter LUID and fail closed
  when the LUID is unavailable.
- Non-coherent upload memory is explicitly flushed.
- The reference resolve texture no longer requests sharing.
- The first KMT image barrier now uses `VK_IMAGE_LAYOUT_UNDEFINED` because the
  transfer overwrites the image; the previous `GENERAL` source was inaccurate.
- The executed build's WARP unit test bound a marker SRV, a UAV at slot 1, a
  DSV, a predicate, non-null VS/PS, blend factor/sample mask, stencil reference,
  rasterizer state and two viewports/scissors, ran the blit, and verified the
  state and target color: `149` tests, `0` failures.

## Round-2 follow-up (source, tests, then live runs)

The round-2 review found that KEEP still unbinds UAV slots below `NumRTVs` and
that a 0-RTV + UAV-slot-0 state cannot be restored. The final source removes
both `OMSetRenderTargetsAndUnorderedAccessViews` calls:

- `BlitColorTextureToRtv` first reads the bound RTVs with `OMGetRenderTargets`
  and fails closed unless the requested target is the sole bound RTV. It never
  rebinds OM render targets, DSVs or UAVs; the depth test is disabled with a
  temporary depth-stencil state so the bound DSV cannot reject the fullscreen
  triangle. This preserves every OM UAV binding structurally.
- The post-blit verification sentinel is selected from eight solid colors; its
  CPU checksum must differ from the sprite checksum. `post_match` also requires
  `post_checksum != verify_checksum`, and the helper logs
  `discarded-verify-sentinel-ambiguous` if no distinct sentinel exists. This
  closes the magenta-sprite ambiguity.
- Comment and README precision issues were corrected. The WARP test is pinned
  to `D3D_FEATURE_LEVEL_11_0`, covers the 0-RTV + UAV-slot-0 fail-closed case,
  and covers the zero-viewport/scissor restore. Multiple RTVs and UAV slots
  above 7 are not covered.
- Final suite: `151` tests, `0` failures, including both Aperture WARP tests.
  An earlier run of the same suite failed only
  `cli_rejects_out_of_range_scheduler_gpu`, whose child `vultra_bench.exe` was
  blocked by Smart App Control (Code Integrity event 3077); the final rerun
  passed. The new path was subsequently executed live (build
  `2026-12-10T18:08:07Z 23acff5e58cc-dirty`, source `4743784`); the normal,
  poison and forced-wrong runs are recorded in
  `docs/benchmarks/2026-12-10-aperture-sprite-norebind/`. The captured sprite
  draw in `poison-draw.txt` reports one non-null RTV (`rtv=1`); the successful
  `replaced` outcome confirms the slot-0 sole-RTV check passed.

## Files

- `poison-draw.txt` - positive run with the poisoned target.
- `wrong-sprite-draw.txt` - forced wrong-sprite run.
- `vulkan-poison.txt` / `vulkan-wrong-sprite.txt` - helper logs including the
  replay validation line and adapter selection.
- `shader-report-poison.json` / `shader-report-wrong-sprite.json` - reports
  from the shader-capture probe that launched the game (shader inventory and
  frame capture status). They are capture-tool reports, not replay outputs.
- `bench-poison.txt` / `bench-wrong-sprite.txt` - full benchmark tool output.
- `builder-tests.txt` - unit test result from the same-source build
  (`149` tests, `0` failures).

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
- The evidence binaries are source-identical to commit `4d24f50` but carry a
  `273459e-dirty` embedded id; Smart App Control blocked executing a clean
  `4d24f50` rebuild.
