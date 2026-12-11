# MRT and non-trivial stencil in the generic external draw path

Status: experimental, executed on the RTX 5060 and split across 4 GPUs (AMD
RX 6500 XT, RTX 5060, AMD Radeon(TM) Graphics, RTX 3050). Build
`2026-12-11T00:33:07Z eb006199b778` plus the working-tree changes.

## Change

- MRT: `CapturedDrawData` carries a `targets` list (1-4 render targets). The
  loader reads `rtv<N>_before.bin`/`rtv<N>_after.bin` and the `rtvN_*`
  metadata, requires matching format/extent, and applies slot 0 blend state to
  every target unless `independent_blend=1` (target 1's recorded state; targets
  2-3 with independent blend fail closed because the capture does not record
  their state). The renderer creates per-target color images, uploads,
  framebuffers, blend attachments and readbacks; each target is compared
  separately and aggregated into the outcome, with slot 0/1 details in the
  `mrt_*` JSON fields.
- Stencil: the loader accepts non-trivial stencil state (validated against the
  Vulkan compare/op enums) and records masks, reference, and front/back
  func/ops. The renderer uploads the captured stencil aspect, sets the full
  pipeline stencil state, reads the stencil aspect back after the draw, and
  compares it with the captured `depth_after` stencil bytes. A mismatch fails
  the replay; JSON reports `stencil_compare_ran`, `stencil_compare_match`,
  `stencil_mismatched_samples` and both checksums.

## Executed evidence

MRT (draw 2602 with a duplicated second target; the PS declares one output, so
target 1 must stay unchanged):

```text
2 targets, independent_blend=0:  game-draw-replayed mrt_match0=true mrt_match1=true val=0
2 targets, independent_blend=1:  game-draw-replayed mrt_match0=true mrt_match1=true val=0
3 targets:                      game-draw-replayed slots=3 mrt_match0=true mrt_match1=true val=0
2 targets split 4 tiles across 4 GPUs: game-draw-replayed val=0
negative (target 1 altered):     failed mismatched=1000 match0=true match1=false
```

Stencil (live draws use ALWAYS/KEEP):

```text
draws 2593, 449, 2602: game-draw-replayed val=0 stencil_compare_ran=true
  stencil_compare_match=true mismatched=0
  reference=rendered=0x396738d99c971725
REPLACE with reference 255, single GPU:
  failed color_match=true stencil_compare_match=false mismatched=5388
  error=replayed stencil does not match the captured stencil
same control split into 4 tiles across 4 GPUs:
  failed stencil_compare_match=false mismatched=5388 (identical count)
```

Live 2593-2602 chain: `frame-sequence-replayed`, 10/10, 0 validation errors.
Unit suite: 169 tests, 0 failures.

## Limits

- The MRT fixture is synthetic (a duplicated target from a live capture); the
  shader has only one output, so slot 1+ pass-through is validated but not a
  second shader output. Independent blend for targets 2-3 is not captured and
  is rejected.
- The stencil write control is a synthetic manifest edit (REPLACE 255); no
  live draw uses non-trivial stencil ops.
- Depth and stencil readback are compared per tile; the checksum fields come
  from the first tile.
- One title range.

## Files

- `mrt-2target.json`, `mrt-2target-independent-blend.json`,
  `mrt-3target.json`, `mrt-2target-tiles4.json`,
  `mrt-2target-negative.json` - MRT reports.
- `stencil-always-keep.json`, `stencil-replace-single.json`,
  `stencil-replace-tiles4.json` - stencil reports.
- `chain-regression.json` - live chain after the change.
