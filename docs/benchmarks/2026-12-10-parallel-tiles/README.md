# Parallel split-frame tiles and fresh-range pipeline state

Status: experimental, executed on 4 GPUs (AMD RX 6500 XT, NVIDIA RTX 5060,
AMD Radeon(TM) Graphics, NVIDIA RTX 3050). Build
`2026-12-11T00:33:07Z eb006199b778` plus the working-tree changes.

## Change

- `RunCapturedDrawReplay` takes `tile_parallel` (default true). When tiling,
  each row band is rendered on its GPU with `std::async`, then the bands are
  joined, composed and compared in tile order.
- `--draw-replay-tiles-sequential` forces the previous sequential behavior for
  comparison.
- The last-GPU diagnostic string is not written from parallel tiles (it is
  only a diagnostic; avoiding the data race is required).

## Executed evidence

Same exact results in both modes, with a modest wall-time improvement:

```text
draw 2602 (1600x900), 4 tiles: parallel 0.79 s, sequential 0.89 s, 1.13x
draw 449 (1920x1080), 3 tiles: parallel 0.70 s, sequential 0.78 s, 1.11x
draw 449 (1920x1080), 4 tiles: parallel 0.79 s, sequential 0.94 s, 1.19x
both draws: match=True depth=True val=0 rendered == reference
```

The limited speedup is expected: every tile still creates its own Vulkan
instance/device, compiles its pipeline and uploads the full before image,
textures and constant buffers, so setup dominates the small draw.

## Fresh live range pipeline state

The fresh 443-455 capture was scanned for the requested state:

- Render targets: one RTV per draw (`rtv_count=1`); the 1000-draw log has no
  draw with more than one bound RTV, so there is no MRT draw to replay.
- Textures: all `DXGI_FORMAT_R8G8B8A8_UNORM` (28); no BC textures.
- Index buffer: all `R16_UINT` (57).
- Stencil: enabled for draws 449-455 but `ALWAYS`/`KEEP` no-ops.
- Depth: tested with writes disabled in every draw.

So this title exposes no new pipeline state, and the exact per-draw comparison
reported no unsupported feature to fix. The generic path's fail-closed gates
for MRT, BC textures and non-trivial stencil remain untested against live data.

Unit suite: 169 tests, 0 failures.

## Limits

- Parallel tiles overlap setup and rendering across devices but are still one
  draw per tile with full per-tile uploads; no shared resources or peer copies.
- Timing is single-run wall time and includes process startup.
- The state scan is one title/range.

## Files

- `timing-and-state.txt` - timings and the pipeline-state scan.
- `draw-2602-tiles4-{parallel,sequential}.json`
- `draw-449-tiles4-{parallel,sequential}.json`
