# MRT Capture and Replay — Design (T-121)

Status: synthetic two- to four-target path implemented and exact on RTX 5060,
RTX 3050 and the AMD iGPU. Real-game G-buffer replay is not implemented; a
2026-12-09 capture search found no existing real-game MRT capture (see below).

## Implemented synthetic path

- Slot-aware capture records `rtv_count`, per-slot format/extent/samples/ok and
  `rtv_before/after.bin`, `rtv1_*`, `rtv2_*`, `rtv3_*` plus per-slot probes.
- `VULTRA_DRAW_FULL_MRT=1` or `2` captures exactly two targets; `3` and `4`
  capture exactly that many. A different bound count is refused.
- `vultra_d3d11_app --mrt --mrt-count N` renders N 640x360 RGBA8 targets:
  target0 red, target1 blue, target2 green, target3 white.
- `--translation-mrt-replay[-gate]` creates an N-attachment Vulkan render pass,
  uploads every before image, renders the matching shader, copies every
  attachment back and compares each target independently.
- Evidence: `docs/benchmarks/2026-12-08-mrt-*`; target checksums
  `0x9d121f29b37f2b25` (0), `0x459a5e98ca69cb25` (1),
  `0x24ec3681a1754325` (2) and `0xb3f01229fd7df325` (3), zero mismatches and
  zero validation errors on all three GPUs for 2, 3 and 4 targets.
- The control writes magenta/cyan/yellow/black, so every bound target must
  mismatch. A one-byte change to target2 fails the 3-target gate.
- Not covered: real G-buffer shaders, depth, MSAA, per-slot blending, encoded
  outputs, variable attachment formats or more than four targets.

The remainder of this document is the original design and the real-game
follow-up plan.

## Scope

Capture a draw bound to two, three or four color render targets, replay every
attachment through Vulkan, and compare each captured target byte-for-byte. The
first milestone is a controlled synthetic probe; a real-game G-buffer draw
follows only after the capture and comparison mechanics are exact. A bound
count that differs from the requested count is rejected rather than truncated.

This is one draw and one shader pair, not a general deferred-renderer
translator. A real-game MRT draw will be accepted only if its pixel shader
outputs can be translated and validated.

## Capture schema

The existing slot-0 fields remain unchanged:

```
rtv_format, rtv_width, rtv_height, rtv_samples, rtv_ok
rtv_before.bin, rtv_after.bin, rtv_probe.txt
```

Add:

```
rtv_count=N
rtv1_format, rtv1_width, rtv1_height, rtv1_samples, rtv1_ok
rtv2_format, rtv2_width, rtv2_height, rtv2_samples, rtv2_ok
rtv3_format, rtv3_width, rtv3_height, rtv3_samples, rtv3_ok
rtv1_before.bin, rtv1_after.bin, rtv2_before.bin, rtv2_after.bin, ...
```

for slots 1..N-1. Slot 0 keeps the existing filenames so single-RTV paths
continue to load unchanged. The synthetic path supports 2, 3 or 4 single-sample
RGBA8 targets with identical 640x360 extents; it rejects other formats,
different extents, MSAA and more than four targets. Per-slot blend state is
recorded for slot 1 by the existing fields; the synthetic probe uses blending
disabled and write mask 15 for every target.

## Proxy changes

1. Refactor `CaptureRTV` into a view-level helper that takes an
   `ID3D11RenderTargetView*`, the output path, and a per-slot state struct. The
   current function performs the resolve, staging copy and readback; those steps
   are slot-independent.
2. Add `CaptureRTVSlot(context, slot, path, state)` using
   `OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, views, &dsv)` and
   selecting `views[slot]`. Release every view and the DSV.
3. Add `VULTRA_DRAW_FULL_MRT=2` (or `1` for the legacy meaning) as a capture
   filter requiring exactly two bound render targets, `=3` for three and `=4`
   for four. A mismatch is refused rather than truncated.
4. In the full-draw capture, loop slots for the before pass and again for the
   after pass. Write `rtv_before.bin`/`rtv_after.bin` for slot 0 and
   `rtvN_before.bin`/`rtvN_after.bin` for the others.
5. Extend `manifest.txt` with per-slot fields for slots 1..3. The full-draw
   manifest buffer is sized for four slots.

## Synthetic probe

Extend `vultra_d3d11_app` with an `--mrt --mrt-count N` mode (N=2,3,4):

- Create N 640x360 `R8G8B8A8_UNORM` offscreen textures and RTVs.
- Compile a fullscreen VS and a PS with N outputs:
  - `SV_Target0 = float4(1, 0, 0, 1)` (red)
  - `SV_Target1 = float4(0, 0, 1, 1)` (blue)
  - `SV_Target2 = float4(0, 1, 0, 1)` (green)
  - `SV_Target3 = float4(1, 1, 1, 1)` (white)
- Clear all targets to black, set the viewport, bind all RTVs, draw three
  vertices, and copy each target to staging for app-side reference checksums.
  Pure 0/1 constants are exactly representable in UNORM8 on every vendor.
- The 2-target mode keeps the original two-output shader and hash so existing
  evidence remains valid; 3/4-target modes use the multi-output shader.

Capture through the staged proxy with `VULTRA_DRAW_FULL_MRT=1`, then assert that
both `rtv*_before.bin`/`rtv*_after.bin` pairs exist, have the expected extent,
and that each after image differs from its before image.

## Replay path

Add `RunCapturedMrtReplay` and `--translation-mrt-replay[-gate]`:

- Load all slot states and before/after vectors; require identical 640x360
  single-sample RGBA8 formats for 2, 3 or 4 slots.
- Create N `VkImage`s and views, one render pass with N color attachments, and
  one framebuffer. Upload each before image; render one fullscreen triangle
  with the matching export/fragment shader pair (`mrt_probe` for two targets,
  `mrt_probe_multi` for three/four).
- Apply slot-0 blend state and write mask; the synthetic probe uses blending
  disabled and write mask 15 for every target.
- Copy each color attachment to its own readback buffer and compare against the
  captured after image. Report per-slot mismatch counts, max deltas, checksums
  and a `mrt_slots` JSON array; the legacy `mrt_*0/1` fields remain.
- The gate requires every target exact, every before/after changed, zero
  validation errors and a non-control replay. The control shader writes
  magenta/cyan/yellow/black, so every bound target must mismatch.

Known residual: the constant fullscreen probe overwrites every pixel, so the
before-image `loadOp=LOAD` path and UV orientation are not observable in the
evidence. The barrier is code-verified; a partial-coverage probe is future
work.

## Real-game follow-up

A 2026-12-09 capture search found no existing real-game MRT draw:

- Searched `%TEMP%`, the user profile and the D:/G:/E: roots for
  `rtv1_after.bin` or `rtv_count=2`; only the synthetic `vultra-mrt-*` captures
  were found.
- Subnautica logged 577 draws over 25 seconds, all with one bound color target
  (`rtv=1`). Dying Light exited 53 under direct launch. Aperture Desk Job with
  `-dx11` and Generation Zero stayed alive but produced no D3D11 draw log,
  window or capture.
- The `VULTRA_DRAW_CAPTURE` log now includes `rtv=N` (bound color targets) so a
  game session can be screened before attempting an MRT capture. The MRT
  filter still requires the requested 2/3/4 target count; a mismatched
  G-buffer count is refused rather than truncated.

Derived evidence:
`docs/benchmarks/2026-12-09-real-mrt-capture-search.json`.

After a qualifying capture exists:

1. Find a game draw with two to four color RTVs and a simple pixel shader (for
   example a deferred G-buffer pass with position/normal outputs).
2. Capture with the matching `VULTRA_DRAW_FULL_MRT` count and hand-translate
   the PS outputs.
3. Validate each target independently. If one target is an encoded format or
   depends on state that is not captured, stop and document the gap rather than
   claiming MRT coverage.

Blocked: real-game MRT capture/replay requires either a user-provided
qualifying capture or approval to hand-translate the game shader. No real-game MRT result is claimed.

## Risks

- Per-RTV blend and write-mask state is easy to miss.
- sRGB vs linear formats can differ per attachment.
- MSAA resolve is per target and may need separate resolved textures.
- Shader output indices (`SV_TargetN`) must map to the captured slot order.
- Real-game G-buffer shaders are usually complex; the synthetic probe is the
  correctness gate before attempting one.

## Acceptance criteria

1. Synthetic MRT capture produces independent before/after pairs for 2, 3 and
   4 targets.
2. Vulkan replay matches every captured after image byte-for-byte on RTX 5060,
   RTX 3050 and the AMD iGPU.
3. Controls change every target and the gate fails on a one-byte alteration.
4. Zero validation errors; the gate exits 0 only for an exact N-target match.
5. Documentation states the synthetic scope and lists the remaining real-game
   work.
6. The capture filter requires the requested target count; a mismatched count is
   refused rather than silently truncated.

Review: `docs/reviews/2026-12-08-agent-10-mrt-replay.md` accepted the synthetic
scope as experimental. The before-image barrier now includes color-attachment
read access, the filter requires the requested 2/3/4 target count, and the loader pins
scissor/sample-mask/rasterizer state and distinct targets.
