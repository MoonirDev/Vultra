# MRT Capture and Replay — Design (T-121)

Status: synthetic two-target path implemented and exact on RTX 5060, RTX 3050
and the AMD iGPU. Real-game G-buffer replay is not implemented. A 2026-12-09
capture search found no existing real-game MRT capture; see below.

## Implemented synthetic path

- Slot-aware capture: `rtv_count`, `rtv1_format/width/height/samples/ok`,
  `rtv1_before/after.bin`, `rtv1_probe.txt`, slot-1 blend fields and the
  `VULTRA_DRAW_FULL_MRT` filter.
- `vultra_d3d11_app --mrt` renders two 640x360 RGBA8 targets: red target0 and
  blue target1. Pure 0/1 constants are exact across vendors.
- `--translation-mrt-replay[-gate]` creates a two-attachment Vulkan render
  pass, uploads both before images, renders the matching `mrt_probe.vert/frag`
  and compares each target independently.
- Evidence: `docs/benchmarks/2026-12-08-mrt-*`; checksums
  `0x9d121f29b37f2b25` (target0) and `0x459a5e98ca69cb25` (target1), zero
  mismatches and zero validation errors on all three GPUs.
- Not covered: real G-buffer shaders, depth, MSAA, per-slot blending, encoded
  outputs, variable attachment formats.

The remainder of this document is the original design and the real-game
follow-up plan.

## Scope

Capture a draw bound to exactly two color render targets, replay both through
Vulkan, and compare each captured target byte-for-byte. The first milestone is a
controlled synthetic probe; a real-game G-buffer draw follows only after the
capture and comparison mechanics are exact. A 3+ target draw is rejected rather
than truncated.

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
rtv1_before.bin, rtv1_after.bin
```

for slot 1; the first implementation captures exactly two slots. Slot 0 keeps
the existing filenames so the single-RTV paths continue to load unchanged. The
manifest also records slot-1 blend state because D3D11 blend state is indexed
per render target:

```
blend1, write_mask1, src_blend1, dest_blend1, blend_op1, ...
```

The first implementation supports two single-sample RGBA8 targets and rejects
other formats, extents that differ from slot 0, and MSAA. A later step can
resolve each MSAA target independently.

## Proxy changes

1. Refactor `CaptureRTV` into a view-level helper that takes an
   `ID3D11RenderTargetView*`, the output path, and a per-slot state struct. The
   current function performs the resolve, staging copy and readback; those steps
   are slot-independent.
2. Add `CaptureRTVSlot(context, slot, path, state)` using
   `OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, views, &dsv)` and
   selecting `views[slot]`. Release every view and the DSV.
3. Add `VULTRA_DRAW_FULL_MRT=1` as a capture filter requiring exactly two bound
   render targets. A three-target probe is not captured.
4. In the full-draw capture, loop slots for the before pass and again for the
   after pass. Write `rtv_before.bin`/`rtv_after.bin` for slot 0 and
   `rtvN_before.bin`/`rtvN_after.bin` for the others.
5. Extend `manifest.txt` with the per-slot fields. The full-draw manifest
   buffer was increased to 4096 bytes and its format/argument count audited.

## Synthetic probe

Extend `vultra_d3d11_app` with an `--mrt` mode:

- Create two 640x360 `R8G8B8A8_UNORM` offscreen textures and RTVs.
- Compile a fullscreen VS and a PS with two outputs:
  - `SV_Target0 = float4(1, 0, 0, 1)` (red)
  - `SV_Target1 = float4(0, 0, 1, 1)` (blue)
- Clear both targets to black, set the viewport, bind both RTVs, draw three
  vertices, and copy both targets to staging for app-side reference checksums.
  Pure 0/1 constants are exactly representable in UNORM8 on every vendor.
- Present the slot-0 target or exit without presenting; the proxy capture is
  the deliverable.

Capture through the staged proxy with `VULTRA_DRAW_FULL_MRT=1`, then assert that
both `rtv*_before.bin`/`rtv*_after.bin` pairs exist, have the expected extent,
and that each after image differs from its before image.

## Replay path

Add `RunCapturedMrtReplay` and `--translation-mrt-replay[-gate]`:

- Load both slot states and before/after vectors; require identical extents and
  single-sample RGBA8 formats for the first version.
- Create two `VkImage`s and views, one render pass with two color attachments,
  and one framebuffer. Upload each before image; render one fullscreen triangle
  with a dedicated `mrt_probe.vert/frag` pair that reproduces the synthetic PS.
- Apply slot-0 blend state and write mask; slot 1 mirrors slot 0 when
  `IndependentBlendEnable` is false. The synthetic probe uses blending disabled
  and write mask 15.
- Copy each color attachment to its own readback buffer and compare against the
  captured after image. Report per-slot mismatch counts, max deltas and
  checksums.
- The gate requires both targets exact, both before/after changed, and zero
  validation errors. The control shader writes magenta to target0 and cyan to
  target1, so both targets must mismatch.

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
  filter still requires exactly two targets; a 3+ target G-buffer is refused
  rather than truncated.

Derived evidence:
`docs/benchmarks/2026-12-09-real-mrt-capture-search.json`.

After a qualifying capture exists:

1. Find a game draw with exactly two color RTVs and a simple pixel shader (for
   example a deferred G-buffer pass with position/normal outputs). Extend the
   capture filter before attempting a 3+ target draw.
2. Capture with `VULTRA_DRAW_FULL_MRT=1` and hand-translate the PS outputs.
3. Validate each target independently. If one target is an encoded format or
   depends on state that is not captured, stop and document the gap rather than
   claiming MRT coverage.

Blocked: real-game MRT capture/replay requires either a user-provided
qualifying capture or approval to extend the path to 3+ targets and
hand-translate the game shader. No real-game MRT result is claimed.

## Risks

- Per-RTV blend and write-mask state is easy to miss.
- sRGB vs linear formats can differ per attachment.
- MSAA resolve is per target and may need separate resolved textures.
- Shader output indices (`SV_TargetN`) must map to the captured slot order.
- Real-game G-buffer shaders are usually complex; the synthetic probe is the
  correctness gate before attempting one.

## Acceptance criteria

1. Synthetic MRT capture produces two independent before/after pairs.
2. Vulkan replay matches both captured after images byte-for-byte on RTX 5060,
   RTX 3050 and the AMD iGPU.
3. Controls change both targets and the gate fails on a one-byte alteration.
4. Zero validation errors; the gate exits 0 only for an exact two-target match.
5. Documentation states the synthetic scope and lists the remaining real-game
   work.
6. Exactly two bound targets are captured; a three-target draw is refused
   rather than silently truncated to two.

Review: `docs/reviews/2026-12-08-agent-10-mrt-replay.md` accepted the synthetic
scope as experimental. The before-image barrier now includes color-attachment
read access, the filter requires exactly two targets, and the loader pins
scissor/sample-mask/rasterizer state and distinct targets.
