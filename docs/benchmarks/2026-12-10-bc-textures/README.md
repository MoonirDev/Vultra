# BC-compressed textures in the generic external draw path

Status: experimental, executed on the RTX 5060 and split across 4 GPUs (AMD
RX 6500 XT, RTX 5060, AMD Radeon(TM) Graphics, RTX 3050). Build
`2026-12-11T00:33:07Z eb006199b778` plus the working-tree changes.

## Change

- `ToVkFormat` now maps BC1 (71/72), BC2 (74/75), BC3 (77/78), BC4 (80), BC5
  (83) and BC7 (97/98) to the matching Vulkan block-compressed formats.
- `TextureDataSize` computes the tight plane size for uncompressed formats and
  for 4x4 block-compressed formats (8 bytes for BC1/BC4, 16 for the others);
  the generic loader uses it for both `texture.bin` and the texture slots
  instead of a fixed bytes-per-pixel.
- The render-target format gate now requires an explicit color format
  (28/29/87/91) so a BC format cannot be accepted as an RTV.

## Executed evidence

Synthetic BC variants of live draw 2602: slot 1 (a solid white 4x4 RGBA8
texture) is replaced by an exactly-decoding block for the same color, so the
captured reference stays valid.

```text
BC3 (DXGI 77) on RTX 5060:
  outcome=game-draw-replayed success=True match=True max_delta=0 mismatched=0
  validation_errors=0 rendered=0x062c7872e145356d reference=0x062c7872e145356d

BC1 (DXGI 71) on RTX 5060:
  outcome=game-draw-replayed success=True match=True max_delta=0 mismatched=0
  validation_errors=0 rendered=0x062c7872e145356d reference=0x062c7872e145356d

BC3 split into 4 tiles across RX 6500 XT + RTX 5060 + AMD iGPU + RTX 3050:
  outcome=game-draw-replayed success=True match=True max_delta=0 mismatched=0
  validation_errors=0 depth_match=True
  rendered=0x062c7872e145356d reference=0x062c7872e145356d
```

Unit suite: 169 tests, 0 failures.

## Limits

- Only single-mip 2D non-array BC textures are accepted (the generic slot rules
  are unchanged). BC2/BC4/BC5/BC7 are mapped but only BC1 and BC3 were executed.
- The BC fixture is synthetic (derived from a live capture); no live capture
  with a BC texture has been replayed yet.
- MRT and non-trivial stencil state remain unsupported in the generic path.

## Files

- `vultra-2602-bc3.json`, `vultra-2602-bc1.json` - single-GPU exact replays.
- `vultra-2602-bc3-tiles4.json` - 4-GPU split-frame replay.
