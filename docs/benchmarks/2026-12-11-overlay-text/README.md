# Overlay text rendering (glyph atlas) with FPS

Status: experimental, executed in the present probe and in the 20 Minutes Till
Dawn process. Build `2026-12-11T00:33:07Z eb006199b778` plus the working-tree
changes.

## Change

- A 5x7 bitmap font (digits, `F`, `P`, `S`, `G`, `U`, space) is packed into an
  R8 atlas at overlay init; a second VS/PS pair samples it with a point/clamp
  sampler and alpha blending.
- `DrawText` builds per-glyph quads in a dynamic vertex buffer with positions
  in pixels converted to clip space and atlas UVs, then draws them.
- FPS is measured from `QueryPerformanceCounter` deltas between presents with
  exponential smoothing and displayed as `FPS <n>` at (8,8) in 2x scale.
- A blend state (`SRC_ALPHA`/`INV_SRC_ALPHA`) is used for the text draw; all
  touched state (including PS SRV/sampler) is restored.

## Executed evidence

Present probe (256x256; green quad plus text):

```text
text region colors: [(25, 229, 51, 255), (64, 128, 191, 255), (255, 255, 255, 255)]
white text pixels: 252
quad background: (25, 229, 51, 255)
outside quad:    (64, 128, 191, 255)
```

Real game process (1920x1080, 216 dumped rows before the process was stopped):

```text
text region: white 304 green 872 other 0
inside quad (100,100):  (25, 229, 51, 255)
outside quad (600,100): (39, 32, 48, 255)   <- game frame untouched
```

Unit suite: 169 tests, 0 failures.

During development the first text shader pair produced invisible text: the PS
TEXCOORD was assigned register v0 while the VS wrote it to o1. Declaring
`SV_Position` as the first PS parameter moved TEXCOORD to v1, matching the VS
output; the glyph pixels then appeared (verified with fxc assembly and the
backbuffer dump).

## Limits

- The font covers only digits and `FPSGU`, so the overlay shows the FPS counter
  (and can show `GPU` labels) but no arbitrary text; GPU adapter status is not
  shown yet.
- Text is fixed 2x scale at a fixed position, one line.
- Dump validation needs an 8-bit backbuffer.
- The overlay runs on the adapter that presents the swapchain; no multi-GPU
  aspect.
- One title, short runs.

## Files

- `probe-overlay.log`, `probe-text-analysis.txt` - present probe.
- `game-overlay-head.log`, `game-text-analysis.txt` - real game run.
- `tests-output.txt` - 169/0 suite.
