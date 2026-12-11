# Multiple PS samplers with distinct captured state

Status: experimental, executed on the RTX 5060 plus a fresh live capture.
Build `2026-12-11T00:33:07Z eb006199b778` plus the working-tree changes.

## Change

- The staged D3D11 proxy now writes `sampler_slots.txt` for PS sampler slots
  0-3: `slot`, `filter`, `address_u/v/w`, `max_aniso`, `min_lod`, `max_lod`,
  `comparison`, `border`.
- `LoadCapturedDraw` parses the file into a sampler list (falling back to the
  manifest's slot-0 state when absent), validates each slot (border address,
  comparison, anisotropy, filter mode, LOD range), and rejects duplicate or
  out-of-range slots.
- `RenderCapturedDrawVulkan` creates one `VkSampler` per captured slot and
  binds SPIR-V `sN` to captured sampler slot N. A shader that uses an
  uncaptured sampler register fails closed.

## Executed evidence

Fresh live capture (447-450) with the new proxy: each draw records its PS
sampler slot 0 state, e.g. draw 449 uses clamp addressing
(`address_u/v/w=3`) while 447 uses wrap (1).

Live replays (external backend, validation enabled):

```text
draw_447: game-draw-replayed match=true validation_errors=0
draw_449: game-draw-replayed match=true validation_errors=0  (clamp sampler)
draw_450: game-draw-replayed match=true validation_errors=0
draw_448: unsupported-capture (specialized color-draw fixture, rejected in
          external mode - pre-existing documented limit)
```

Distinct per-slot state on draw 2602 with a non-constant 4x4 slot-1 texture:

```text
slot 1 filter=linear : rendered=0x13b22a2b4b9b0f56
slot 1 filter=nearest: rendered=0x8382d07ff8e8a934
slot 1 missing      : failed, error="the external PS uses sampler s1 which
                      the capture does not provide"
exact control (white slot 1, point samplers): game-draw-replayed
  rendered=reference=0x062c7872e145356d validation_errors=0
```

The two rendered checksums differ only because slot 1's sampler state changed,
proving the distinct slot state is applied. The textured reference is the
captured image, so the pattern-texture runs are differential controls, not
exact matches.

Unit suite: 169 tests, 0 failures.

## Limits

- The live captures only bind one PS sampler slot; distinct multi-slot state is
  validated synthetically.
- Sampler slots above 3 are not captured; comparison samplers, border
  addressing and anisotropic filtering remain unsupported.
- One title/adapter.

## Files

- `live-sampler-slots.txt` - captured sampler state from the fresh run.
- `live-draw_447.json`, `live-draw_449.json`, `live-draw_450.json` - live
  exact replays.
- `slot1-linear.json`, `slot1-nearest.json` - differential per-slot control.
- `missing-slot1.json` - fail-closed case.
- `exact-point-samplers.json` - exact replay with explicit sampler slots.
