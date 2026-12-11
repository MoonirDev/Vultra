# Fresh live range and generic multi-mip / multi-slot support

Status: experimental, executed on the 4-GPU machine (AMD RX 6500 XT, RTX
5060, AMD Radeon(TM) Graphics, RTX 3050). Build
`2026-12-11T00:33:07Z eb006199b778` plus the working-tree changes.

## Capture

20 Minutes Till Dawn, staged proxies, 18 s run, range `500-505` (~305 MB) with
frame events, a 17-shader inventory and the draw log. The range interleaves
two targets (resource 6 / rtv 1 and resource 18 / rtv 2), so the validator
reports `valid=false` (`target_groups=2`, `chained_pairs=1`,
`chain_mismatches=3`) - the interleaved draws and copies between them do not
chain. Individual draws are still replayable.

## Changes exposed by the fresh range

Replaying draw 502 (the depth-background shader pair with a 12-mip BC3
texture) through the generic external path exposed three unsupported features,
fixed in order:

1. Specialized fixtures were rejected in external mode before the generic path
   could attempt them. The hand-written dispatch is now gated on
   `!external_backend`; the generic path fails closed with a specific loader
   error if it cannot replay the capture.
2. `vb_slots.txt` slot 2 has `stride=0` (constant data for every vertex).
   Stride 0 is now accepted (with offset 0) and covered by an explicit size
   check instead of the indexed-stride check.
3. Multi-mip textures. `CapturedDrawTexture` carries its mip count,
   `MipChainSize` validates the chain, the loader reads the `chain=` file for
   multi-mip slots, the image is created with all mips, every mip is uploaded,
   and the layout barrier covers them. `texture.bin` (mip 0 only) is validated
   as such.

## Executed evidence

Individual replays with the final build (validation enabled, assigned GPUs):

```text
draw 500 gpu=0: game-draw-replayed match=True mismatched=0 max_delta=0 val=0
draw 501 gpu=1: game-draw-replayed match=True mismatched=0 max_delta=0 val=0
draw 502 gpu=0: failed mismatched=9708 max_delta=1 val=0
draw 503 gpu=3: game-draw-replayed match=True mismatched=0 max_delta=0 val=0
draw 504 gpu=0: game-draw-replayed match=True mismatched=0 max_delta=0 val=0
draw 505 gpu=1: game-draw-replayed match=True mismatched=0 max_delta=0 val=0
```

Draw 502 is now replayed through the generic external path with zero
validation errors, but differs from the captured RTV on 9,708 of 2,073,600
pixels with max delta 1. Forcing point sampling produces the identical
mismatch, so it is not filtering precision. Cross-vendor replay localizes it:

```text
AMD RX 6500 XT  generic external : mismatched=9708 max_delta=1 val=0
AMD RX 6500 XT  hand-written     : mismatched=9708 max_delta=1 val=0
RTX 5060        generic external : mismatched=0    max_delta=0 val=0
RTX 5060        hand-written     : mismatched=0    max_delta=0 val=0
RTX 3050        generic external : mismatched=0    max_delta=0 val=0
RTX 3050        hand-written     : mismatched=0    max_delta=0 val=0
```

Both independent shader implementations (hand-written GLSL and the external
DXBC-to-SPIR-V translation) show the same 1-ULP difference only on the AMD RX
6500 XT, so it is a vendor-specific precision difference for this content, not
a mip-upload or translation defect. The 2593-2602 chain still matches exactly
on the AMD card, so it is content-specific rather than a blanket AMD gap.

Regressions: live 2593-2602 chain 10/10 with 0 validation errors; the
multi-stream/R32 fixture still exact (`0x062c7872e145356d`); BC3 fixture exact;
169 tests, 0 failures.

## Limits

- One title and a 6-draw range; the capture is invalid as a whole sequence.
- The 1-ULP difference on draw 502 is unresolved.
- Multi-mip support is validated on one draw with a 12-mip BC3 texture.

## Files

- `draw-500..505-report.json` - individual replays.
- `draw-502-point-sampler.json` - point-sampling control.
- `draw-502-{handwritten,generic}-{amd,5060,3050}.json` - cross-vendor
  localization (9,708 px / max delta 1 only on the AMD RX 6500 XT).
- `chain-regression.json`, `bc3-regression.json` - regression controls.
