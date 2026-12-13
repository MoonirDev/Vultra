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
