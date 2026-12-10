# T-109 / T-107b sixth increment: ABI 7 live depth-background wrapper

Status: experimental. The recurring 20MTD depth-background draw is now rendered
by the live helper into shared color/before/flag textures, using the live KMT
depth target, and the post-draw fullscreen pass overwrites the game RTV when the
GPU flag is 1. This is a post-draw replacement, not a skipped draw: the real
D3D11 draw still runs and the overwrite is the replacement step.

## Scope

- Draw: `vs=0x9d5a11256c26965a`, `ps=0xd8e97a3256713781`; 1920x1080,
  single-sample, D32_FLOAT_S8X24 depth, R8G8B8A8_UNORM color.
- Helper ABI 7 `VultraLiveRenderSharedFlaggedLiveDepth`.
- Imports: shared color/before/flag (NT handles + keyed mutex) and the legacy
  D3D11 KMT depth handle (no keyed mutex).
- Reused from the captured draw: BC3 mip chain, three vertex streams, index
  buffer and four VS constant buffers. These arguments are invariant for this
  draw; the live 3-VB/IB/4-CB bundle is not wired in this increment.
- The helper transitions the imported depth from `GENERAL`, copies both aspects
  into the internal attachment image, renders with `GREATER_EQUAL`, no depth
  writes and ONE/INV_SRC_ALPHA blending, then runs the existing GPU
  checksum/flag shader.
- The proxy reads the 1-byte flag, keeps the color/flag textures alive, and the
  existing `ApplyPostDrawReplacement` fullscreen pass copies shared color over
  the RTV only when the flag is 1.

## Evidence

Build: `2026-12-10T09:10:42Z 4885049e91e5` (clean Release build).

Environment (same opt-in shape as the previous depth preflight):

```text
VULTRA_LIVE_RENDER=1
VULTRA_LIVE_RENDER_SHARED=0
VULTRA_LIVE_RENDER_POSTDRAW=1
VULTRA_LIVE_RENDER_LIVE_BEFORE=1
VULTRA_LIVE_RENDER_LIVE_RESOURCES=1
VULTRA_LIVE_RENDER_LIVE_DEPTH_PREFLIGHT=1
VULTRA_LIVE_RENDER_VALIDATION=1
VULTRA_LIVE_RENDER_EXTERNAL=1
VULTRA_LIVE_RENDER_SHADER_DIR=<translated shader dir>
VULTRA_DXBC_SPIRV_BACKEND=<dxbc_compiler.exe>
VULTRA_LIVE_RENDERER=<vultra_live_render.dll>
VULTRA_DRAW_REPLACE_DIR=<20MTD draw-2 depth capture>
VULTRA_DRAW_REPLACE_INDEX=1
VULTRA_DRAW_CAPTURE=<proxy draw log>
VULTRA_LIVE_RENDER_LOG=<helper log>
```

Result: 12 frames captured; the per-frame matcher reached the recurring depth
draw on 9 of them. All 9 logged:

```text
postdraw-live-depth=prepared width=1920 height=1080 format=19
postdraw-live-depth=applied flag=1
postdraw-frame=1 global=<n>
postdraw-applied
```

Counts: 9 prepared, 9 applied, 9 `flag=1`, 9 `postdraw-applied`, 0 observed
helper/depth failures. The helper Vulkan log has 0 validation errors with
validation enabled, an active messenger is required, and `VK_KHR_win32_keyed_mutex`
is checked before the keyed submit. This exercises repeated NT-handle imports of
the shared color/before/flag textures and the KMT depth across frames.
`run.json` has `exit_code=1` with `capture_end_reason=frame-threshold`; that is
the harness terminating the game after the capture threshold, not a helper
failure.

`postdraw-applied` means the post-draw pass ran; the fullscreen shader itself
performs the flag check (`Flag.Load(...).r == 0u -> discard`).

## Negative control

A second clean-build run used `VULTRA_LIVE_RENDER_POSTDRAW_WRONG=1` (flips one
expected checksum word) and `VULTRA_LIVE_RENDER_POSTDRAW_CAPTURE=1`. It reached
7 depth draws: 7 `applied flag=0`, 7 `postdraw-flag=0`, 0 `flag=1`, 0
`postdraw-flag=1`, 0 validation errors. The shader therefore discarded the
overwrite; the gate is not a no-op. Logs: `ingame-depth-wrong.txt`,
`ingame-wrong-vulkan-log.txt`, `run-wrong.json`.

## What the flag does and does not prove

`flag=1` means the GPU checksum of the live-rendered helper color (four 32-bit
reduction sums) matches the captured `rtv_after` checksum; the proxy then
overwrites the game RTV with that color through the already-validated post-draw
pass. It is not a byte-exact-pixel or final-presented-RTV comparison. It does
not:

- provide a visual or frame-capture comparison of the final presented frame;
- prove every frame reaches the depth draw (8/11 did in this run);
- prove the live 3-VB/4-CB bundle path (captured invariant geometry is reused);
- prove content/stencil correctness of the KMT copy (the flag covers the color
  output, not the depth attachment contents);
- provide reverse synchronization for the next D3D11 write or a depth-target
  cache;
- cover AMD/Intel/WARP or another game;
- measure GPU handle leaks.

## Remaining work

- Pack and bind the live 3-VB/IB/4-CB bundle instead of captured data.
- Add a cross-frame depth/shared-resource cache and a handle-lifetime/reverse
  synchronization design.
- Add an automated positive ABI 7 harness test (the current tests cover the
  export, null-argument rejection and layout).
- Validate the post-draw overwrite against a reference frame and other games
  (Aperture MSAA/MSAA resolve, Lethal Company BC3/mips).
- Address the review limits: one adapter/driver, legacy KMT route not strictly
  runtime-validated, no D3D11 debug layer, no GPU handle-leak measurement.

## Tests

`vultra_tests.exe`: 144 tests, 0 failures. CTest: 3/3. The ABI test now expects
version 7, checks the new export and its null-argument rejection; the bad-ABI
fixture returns 8. `verify-cleanup.ps1`: clean (staged proxies/processes/temp
outputs only; not a GPU handle-leak measurement).
