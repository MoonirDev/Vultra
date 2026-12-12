# D3D9 translation

Status: experimental. This documents the D3D9 line as it exists: a staged proxy
that captures one draw into the Vultra capture format, a subset bytecode
translator, and replay through the existing Vulkan comparison path. It is a
first increment toward general D3D9 translation, not a D3D9 driver.

## Pieces

- **Staged proxy** (`src/translate/d3d9_proxy.cpp`, `vultra_d3d9_proxy.dll`):
  forwards `Direct3DCreate9`/`Direct3DCreate9Ex` to the real `d3d9.dll` and
  patches the shared vtables in place (the runtime swaps the object's vtable
  pointer, so per-object copies do not survive). It intercepts
  `IDirect3D9::CreateDevice` and 14 `IDirect3DDevice9` methods (shader create/
  set, stream/indices/declaration/FVF, draws, `Clear`, `Begin`/`EndScene`,
  `Present`).
- **Capture**: opt-in with `VULTRA_D3D9_CAPTURE_DIR`; `VULTRA_D3D9_CAPTURE_INDEX`
  selects the 1-based draw. It writes the Vultra capture format for the
  selected draw - `manifest.txt` (`api=d3d9`, draw/blend/depth/raster/sampler
  state, `d3d9_rtv_format`), `input_layout.txt` from the vertex declaration,
  VB/IB read back from the bound buffers, PS textures for slots 0-3 with mip
  chains, VS c0-c15 and PS c0-c3 constant groups, BGRA-to-RGBA RTV before/after
  and the shader inventory (`shaders/`).
- **Subset translator** (`src/translate/d3d9_shader.cpp`): parses
  `vs_2_0`/`ps_2_0` and accepts `vs_3_0`/`ps_3_0` version tokens, then emits
  SPIR-V 1.0. Supported: `mov`, `add`, `mul`, `mad`, `dp3`, `dp4`, `min`, `max`,
  `frc`, `rcp`, `rsq`, `exp`, `log`, `pow`, `nrm`, `abs`, `crs`, `lrp`, `slt`,
  `sge`, `cmp`, `dp2add`, `lit`, `dst`, `sgn`, `mova`, `sincos`, `expp`, `logp`,
  `dsx`, `dsy`, the matrix macros `m4x4`/`m4x3`/`m3x4`/`m3x3`/`m3x2`, `texld`,
  `texldl`, `texldd`, `texldb`/`texldp` style modifiers (BIAS/DZ/DW), `texkill`,
  `if`/`ifc`/`else`/`endif`, `setp` and predicated instructions,
  `rep`/`endrep`, `loop`/`endloop`, `break`/`breakc`/`breakp`,
  `call`/`callnz`/`label`/`ret`, `def`/`defb`, `dcl` (skipped) and relative
  constant addressing `c[a0.x + N]` (constants mirrored into a private array).
  Samplers bind at set 1 binding `4+N` and textures at `8+N`; `vPos` maps to
  `BuiltIn FragCoord`. Anything else fails closed.
- **Replay**: `vultra_bench --translation-draw-replay --draw-capture-dir <dir>`
  loads the capture in the generic path, translates the shaders, binds the
  canonical descriptors and compares the rendered image, depth and stencil
  with the captured values.

## Comparison policy

Strict by default. Two opt-in tolerances exist for documented rasterizer
differences:

- `--draw-replay-edge-tolerance`: accepts a pixel only when the reference still
  holds the captured before value and the replay changed it on a rendered-color
  edge (fill-rule tie).
- `--draw-replay-interpolation-tolerance`: accepts a pixel only when both
  colors are adjacent in the other image (sub-texel interpolation tie).

The strict fields are always reported and an accepted run is labelled
`game-draw-replayed-tolerated`.

## Evidence summary

- Proxy capture replays through the subset translator with 0 validation
  errors and 32 tolerated pixels (16 fill-rule, 16 interpolation).
- Every dumped subset module (probe VS/PS, extended ALU, texld, call/label,
  explicit LOD) passes `spirv-val` for Vulkan 1.1.
- The tolerance control with one interior pixel altered is rejected.

## Limits

- No D3D9 game has been captured through the proxy; the test app
  (`vultra_d3d9_app`) is the only D3D9 application exercised. This machine's
  game is D3D11.
- The translator is a subset: no comparison samplers, cube/volume images,
  `sincos`, `expp`/`logp`, predicates, `loop`/`endloop` or dynamic labels.
  Calls between labels must be backward references.
- Textures are limited to `A8R8G8B8`/`X8R8G8B8`; the SRV range is assumed to be
  the whole mip chain; only one render target is captured.
- The textured replay is not exact: 32 pixels need the documented tolerances.
- One adapter family; the D3D9 proxy is a capture/inspection tool, not a
  system-wide D3D9 replacement.
