# Overlay: full printable-ASCII font and GPU status line

Status: experimental, executed in the present probe and in the 20 Minutes Till
Dawn process. Build `2026-12-11T00:33:07Z eb006199b778` plus the working-tree
changes.

## Change

- The 16-glyph font was replaced by a full printable-ASCII 5x7 font
  (0x20-0x7E, 95 glyphs) packed into the R8 atlas; text lookup is direct
  (`ch - 0x20`).
- The overlay now reports three lines: `FPS <n>` at 2x, the DXGI adapter name
  at 1x, and `GPUS <n>` (the number of DXGI adapters enumerated through the
  swapchain's factory) at 1x.
- Adapter name and count are collected once per target in `EnsureTarget`
  (`IDXGIDevice::GetAdapter`/`IDXGIAdapter::GetDesc` and
  `IDXGIFactory::EnumAdapters`); non-ASCII characters in the adapter name are
  replaced with `?`.

## Executed evidence

Present probe (256x256):

```text
FPS line (8-22) white: 252
adapter line (30-37) white: 263
gpus line (42-49) white: 80
quiet row (60) white: 0
```

Real game process (1920x1080, dumped before the process was stopped):

```text
FPS line (8-22) white: 276
adapter line (30-37) white: 289
gpus line (42-49) white: 80
```

The reconstructed adapter line reads `NVIDIA GeForce RTX 5060`, and the GPU
line reads `GPUS 3` (three DXGI adapters; Vulkan lists four devices - DXGI's
enumeration differs). The game frame outside the overlay quad is unchanged.

Unit suite: 169 tests, 0 failures.

## Limits

- Text is still one fixed position/scale per line (2x FPS, 1x adapter/GPU
  lines); no layout, wrapping or widget system.
- `GPUS <n>` counts DXGI adapters, which can differ from the Vulkan device
  count (e.g. duplicate or software adapters).
- Dump validation needs an 8-bit backbuffer.
- The overlay runs on the presenting adapter; no multi-GPU aspect.
- One title, short runs.

## Files

- `probe-analysis.txt` - present probe text analysis.
- `game-analysis.txt` - real game text analysis with the reconstructed lines.
- `tests-output.txt` - 169/0 suite.
