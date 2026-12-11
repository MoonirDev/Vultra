# Split-frame multi-GPU draw replay

Status: experimental, executed on 4 GPUs: AMD RX 6500 XT, NVIDIA RTX 5060,
AMD Radeon(TM) Graphics (iGPU) and NVIDIA RTX 3050. The RTX 3050 PCIe link has
been repaired by the owner. Build `2026-12-11T00:33:07Z eb006199b778` plus the
working-tree changes.

## Change

- `RenderCapturedDrawVulkan` takes `tile_index`/`tile_count`. With more than
  one tile it scissors the draw to its row band while keeping the full-size
  images and full viewport, so coordinate mapping is unchanged; the depth
  comparison is restricted to the tile's rows.
- `RunCapturedDrawReplay` takes `tile_count` and `tile_gpus`. It renders each
  band on `tile_gpus[tile % count]`, composes the bands into the full image,
  sums validation errors, and then runs the normal exact comparison against
  the captured `rtv_after`.
- CLI: `--draw-replay-tiles <n>` (1..64); multiple `--gpus` indices are
  accepted for draw replay when tiling.

## Executed evidence

Draw 2602 (visible, VS CB0-CB3, two samplers, A8 + RGBA8 textures, TEXCOORD1),
validation enabled:

| tiles | GPUs | result | checksum |
|---|---|---|---|
| 1 | RTX 5060 | exact | `0x062c7872e145356d` |
| 2 | RX 6500 XT + RTX 5060 | exact | `0x062c7872e145356d` |
| 3 | RX 6500 XT + RTX 5060 + AMD iGPU | exact | `0x062c7872e145356d` |
| 4 | RX 6500 XT + RTX 5060 + AMD iGPU + RTX 3050 | exact | `0x062c7872e145356d` |

All runs report `max_delta=0`, `mismatched_pixels=0`,
`validation_error_count=0`, `depth_match=true`.

Draw 449 (1920x1080 live capture): 1 tile on the RTX 5060 and 3 tiles on
RX 6500 XT + RTX 5060 + RTX 3050 both compose exactly
(`0x09c2effd458a1525`, `depth_match=true`, 0 validation errors).

Negative control: draw 2602 with `depth_write=1` split into 3 tiles reports the
same 5,388 mismatched depth samples (max delta 0.9003) as the single-GPU run
and fails with "replayed depth does not match the captured depth", so the
per-tile depth rows cover every written sample.

Also this session:

- Cross-vendor distributed render benchmark (RX 6500 XT + RTX 5060 + RTX
  3050): `status=validated`, distributed checksum `0xc0bf72ab99d4366b` equal to
  the single-GPU reference, 0 mismatched pixels (0.52x speedup; transfer and
  composition bound at 1080p).
- Cross-vendor captured-draw chain (`--gpus 0,1,3`): 10/10 draws exact
  alternating AMD RX 6500 XT, RTX 5060 and RTX 3050, final match, 0 validation
  errors.

Unit suite: 169 tests, 0 failures.

## Limits

- Tiles are submitted sequentially; the replay creates a Vulkan instance and
  device per tile, so this is correctness-first distribution, not a speedup.
  Each tile re-uploads the full before image and texture set.
- Depth comparison in tiled mode is per tile; the depth checksum fields come
  from the first tile.
- Draws wider than the captured viewport or using multiple viewports are not
  covered. One title range for the draw captures.
- The AMD iGPU shares system memory; its "device-local" heap is host memory.

## Files

- `draw-2602-tiles{1,2,3,4}.json` - split-frame reports.
- `draw-2602-depth-write-tiles3.json` - negative depth control.
- `draw-449-tiles{1,3}.json` - 1920x1080 live capture split.
- `cross-vendor-chain-report.json` - 3-GPU captured chain.
- `cross-vendor-render-benchmark.json` - distributed render benchmark.
