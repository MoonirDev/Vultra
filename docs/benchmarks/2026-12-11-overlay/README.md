# Minimal in-game D3D11 overlay through the staged proxy

Status: experimental, executed in the 20 Minutes Till Dawn process and in the
present probes. Build `2026-12-11T00:33:07Z eb006199b778` plus the working-tree
changes.

## Change

- New `src/translate/overlay.hpp` (`VultraOverlay`), used by the DXGI
  swapchain wrapper in the presenting process.
- Off by default. `VULTRA_OVERLAY=1` draws a small green quad in the top-left
  corner of the swapchain backbuffer immediately before `Present`/`Present1`
  (both are hooked). `VULTRA_OVERLAY_DUMP=<path>` writes the post-overlay
  backbuffer as raw RGBA rows, and `VULTRA_OVERLAY_LOG=<path>` appends status
  lines.
- The overlay lazily creates its own VS/PS (HLSL compiled at runtime from the
  system `d3dcompiler_47.dll`, nothing bundled), input layout and vertex
  buffer; it saves and restores the D3D11 state it touches (render targets,
  blend, depth-stencil, input layout, topology, vertex buffer, VS/PS,
  rasterizer state and viewport). `ResizeBuffers` releases the cached RTV.

## Executed evidence

Present probe (`vultra_bench --translation-present`, 256x256, backbuffer
cleared to (64,128,191)):

```text
overlay=ready
overlay-draw width=256 height=256 format=87
overlay-dump=ok
top-left 60x60   [(25, 229, 51, 255)]     <- overlay green
top-right 60x60  [(64, 128, 191, 255)]    <- cleared game color
bottom-left      [(64, 128, 191, 255)]
center           [(64, 128, 191, 255)]
boundary: (63,63) green, (64,64) cleared
```

Present1 probe with a resize to 320x240:

```text
(10,10) inside quad: (25, 229, 51, 255)
(79,59) inside boundary: (25, 229, 51, 255)
(80,60) outside: (64, 128, 191, 255)
(160,120) center: (64, 128, 191, 255)
```

Real game (`MinutesTillDawn.exe`, 1920x1080, format 28) with the staged
proxies:

```text
overlay=ready
overlay-draw width=1920 height=1080 format=28
overlay-dump=ok
(10,10)  (25, 229, 51, 255)   <- overlay
(100,20) (25, 229, 51, 255)   <- overlay
(500,40) (39, 32, 48, 255)    <- game frame (outside the 480x270 quad)
(1000,10) (39, 32, 48, 255)   <- game frame
```

The quad covers the top-left quarter (NDC -1..-0.5 on both axes), i.e. 480x270
at 1080p, and the game's own frame is untouched elsewhere. Unit suite: 169
tests, 0 failures.

## Limits

- The overlay is a solid quad only; there is no text, image, or widget
  rendering yet.
- It draws once per Present into backbuffer 0 and assumes the game presents
  after its frame is complete; flip-model buffer rotation is handled by
  fetching buffer 0 each Present.
- Only 8-bit BGRA/RGBA backbuffers can be dumped for validation (the draw
  itself accepts other formats).
- The overlay runs on whichever adapter presents the swapchain; there is no
  multi-GPU part to an overlay on one swapchain.
- One title; no long-run stability measurement.

## Files

- `probe-overlay.log`, `probe-analysis.txt` - 256x256 present probe.
- `present1-overlay.log`, `present1-analysis.txt` - Present1 + resize.
- `game-overlay-head.log`, `game-analysis.txt` - real game run.
- `tests-output.txt` - 169/0 suite.
