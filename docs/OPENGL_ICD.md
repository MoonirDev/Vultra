# OpenGL path: current state and ICD design options

This file prepares the pending `opengl32` design decision. It records what
exists, what was observed, and the options with a recommendation.

## What exists

- `src/translate/opengl32_proxy.cpp` and `opengl32_proxy.def`: an app-local
  `opengl32.dll` shim. The `.def` re-exports the complete `opengl32` export
  surface as forwarders to `opengl32_real.dll` (a copy of the system DLL staged
  beside it); a few functions (e.g. `glDrawElements`) are implemented in the shim
  and forward to the real module.
- `src/translate/glsl_spirv.cpp`: the GLSL-to-SPIR-V boundary
  (`VULTRA_GLSL_SPIRV_BACKEND`, e.g. `glslc`).
- The validated OpenGL line is the feature probe: it creates an offscreen
  context, draws into an FBO, reads the pixels back and replays them through
  Vulkan exactly. That is probe evidence, not a game path.

### Shim capabilities (2026-12-13, later)

The app-local shim now produces a complete Vultra-format capture by itself and
replays exactly (T-529), in both the x64 and Win32 builds (T-562):

- intercepts `wglGetProcAddress` so applications' resolved entry points pass
  through it (T-526), and `glDrawElementsBaseVertex` (T-609);
- captures the framebuffer before/after (extent from the bound FBO, T-596), all
  mip levels (T-568), texture units 0-7 including 2D, 2D-array, 3D and cube
  maps (T-604), sampler state per unit (T-551), the program's real
  sampler-to-unit assignment (T-599), VS/PS GLSL sources, VB/IB, attribute
  layout by location (T-528), uniform blocks, and blend/depth/stencil/raster
  state;
- the manifest derives index count, start index, base vertex, stride, VB/IB
  bytes, viewport, topology, RTV extent and sampler filter from live state.

Known open discrepancies (all recorded in `TASKS.md`):

- the second draw of the GL test app still mismatches colour while depth and
  stencil match; the T-607 bisect ruled out index format, cube-face selection,
  mip selection and the uniform textures individually, so the next step needs a
  GPU frame debugger (RenderDoc) to inspect the live sampler bindings;
- linear filtering differs by 1 ULP (implementation-defined rounding).

## Observed state (2026-12-13, corrected)

- An earlier run reported `context creation failed` for `vultra_opengl_app.exe`
  with and without the shim. That binary was stale: after rebuilding, the app
  creates a GL context, renders and prints the center pixel
  (`64,102,191,255`), both **without** the shim and **with** the shim staged as
  `opengl32.dll` (plus `opengl32_real.dll`).
- So context creation through the app-local shim works; the OpenGL decision is
  about how much to capture/redirect, not about a broken context.

## Options

| Option | Description | Cost | Risk |
|---|---|---|---|
| A. Fix the shim | Keep the app-local `opengl32.dll` forwarding shim, diagnose the WGL path (pixel format state, module-name expectations of the real DLL), and capture GL calls from it | Small-medium | Fragile: WGL and the ICD handshake assume the real module identity |
| B. Register a real GL ICD | Install a Vulkan-backed ICD and register it for the display adapter (registry) | Large | System change; needs the owner's approval; signing/driver packaging |
| C. Full GL-on-Vulkan client | Implement the GL entry points on Vulkan as a complete `opengl32.dll` replacement (Mesa-style client, no vendor ICD) | Very large | Correctness surface of OpenGL is huge |
| D. Runtime interposition | Hook the real `opengl32.dll` inside the process | Small | Injection-style; excluded by the project guardrails |

## Recommendation

- First reproduce a working GL context (the app fails even without the shim in
  this environment), then retry option A with the probe's offscreen path: it is
  the smallest step that can validate capture from a real GL program.
- Option B is the only route to system-wide GL redirection; it requires the
  owner's explicit approval because it changes system configuration.
- Options C and D are not recommended now (C is far beyond the current scope,
  D conflicts with the project's no-injection guardrail).

## Decision needed

The owner must choose between A (app-local, no system change), B (system-wide,
needs approval) or deferring the OpenGL line.


## Texture-coordinate orientation (decision)

The capture keeps three flips in play: texture rows are flipped on capture,
the framebuffer is stored bottom-up as GL returns it, and the replay viewport
is y-flipped. Together they cancel for sampled-texture content, which is why
the 42-face D3D11 cube set and every GL regression item replay exactly. A raw
interpolated coordinate written to a render target shows the double flip
instead (the MRT second target), which is the known limitation of this
convention.

Decision: keep the validated convention and document the limitation rather
than flip TEXCOORD interpolation. Changing it would require re-validating every
GL capture, and real applications rarely expose raw coordinates as color
outputs. If a game does, the fix is to store the framebuffer top-down and stop
flipping texture rows, and to re-baseline the GL evidence.
