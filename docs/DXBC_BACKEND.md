# DXBC-to-SPIR-V backend decision and replay (T-129/T-130/T-131/T-132/T-133)

Status: decided and exercised through pixel replay for the secondary MIT
backend. No backend is bundled or redistributed in this repository. The
`dxbc-spirv` secondary backend translated and replayed the captured 20MTD VS/PS
pair and the captured full 20MTD draw through Vultra's Vulkan paths
(T-130/T-131/T-132). `vkd3d-compiler` is still unavailable, and these are
isolated harness/one-draw results, not a game frame.

## Decision

Use the existing checked **external-process** DXBC-to-SPIR-V boundary:

1. Primary reference backend: `vkd3d-compiler` from vkd3d-shader, invoked as
   `vkd3d-compiler -b spirv-binary -o <output> <input>`.
2. Secondary CLI backends: `dxbc-spirv` and `dxbc_compiler` with their `--spv`
   forms through the existing wrapper.
3. Discovery: `VULTRA_DXBC_SPIRV_BACKEND` explicitly, then PATH.
4. Validation: timeout, process exit, output size, SPIR-V magic/version/bound/
   schema checks in `src/translate/dxbc_spirv.cpp`.
5. No `LoadLibrary` of a compiler backend in the launcher or game process.

Recorded as ADR-059.

## Why vkd3d-compiler first

- It covers DXBC shader stages and is the most complete low-friction CLI option
  for the existing wrapper.
- It is LGPL-2.1. Keeping it as a separate, user-supplied executable avoids
  static-link licensing obligations and keeps crashes/parsing outside the game.
- It matches the existing process-isolated host approach used for addons
  (T-127/T-128).
- ADR-009 prohibits bundling third-party binaries by default.

This is a decision to use an external dependency, **not** a claim of game
runtime integration. T-130 exercises the compiler/wrapper boundary; T-131
integrates that boundary into the game-shader probe for one captured VS/PS pair
and one synthetic harness scene, not into a game's render path.

## Not chosen

- Vendoring vkd3d-shader source or static linking it: deferred until a licensing
  and distribution review explicitly accepts LGPL obligations and update
  maintenance.
- In-process translation: rejected for untrusted/real-game shader input because a
  parser crash would take down the game process and licensing isolation is
  weaker.
- HLSL-only DXC compilation: does not accept captured DXBC shader bytecode and
  therefore does not solve real-game shader ingestion.

## Current local status

- The wrapper and mock backend tests pass; a configured but missing backend
  fails closed and captured synthetic DXBC reports `unsupported-backend`.
- No `vkd3d-compiler` executable is installed on this machine. There is no
  `winget` package; the vkd3d-proton v3.2 release archive contains only the
  D3D12 DLLs; the WineHQ source build requires `widl`. The primary backend
  therefore remains unexercised.
- T-130 built `doitsujin/dxbc-spirv` at commit
  `2ecf5bc90a18faf8ed54d2e54f5bb973fdfc445f` (MIT) in a temporary directory and
  ran the existing wrapper with `VULTRA_DXBC_SPIRV_BACKEND` against the real
  captured 20MTD VS/PS pair. Both reports are `translated`; the modules are
  SPIR-V 1.6 and `spirv-val --target-env vulkan1.3` exits 0 for both.
- The backend binary is not committed. Evidence:
  `docs/benchmarks/2026-12-09-t130-real-dxbc-backend/`.
- T-131 adds `--game-shader-backend`, an opt-in Vulkan 1.3 instance/device
  (`bufferDeviceAddress` + `vulkanMemoryModel`), cb0/cb1 bindings and the
  external wrapper in the game-shader probe. The captured pair renders exactly
  against the D3D11 reference: `max_delta=0`, `validation_error_count=0`,
  D3D11 `0x7e74e026bf3a2325`, Vulkan `0xca838611e1922325`. Evidence:
  `docs/benchmarks/2026-12-09-t131-external-dxbc-replay/`.
- T-132 adds `--draw-replay-external-backend` and a hash-matched shader
  inventory. The captured 20MTD draw 1 translates both DXBC stages, remaps the
  PS sampler/image descriptors to set 1, binds the declared 48/64/336-byte VS
  views at
  set 0, and replays the 1920x1080 draw exactly against the captured RTV:
  `max_delta=0`, `mismatched_pixels=0`, `validation_error_count=0`, both
  checksums `0xd3bee66eb0f86325`. Evidence:
  `docs/benchmarks/2026-12-09-t132-external-draw-replay/`.
- T-133 wires the same external shader path into the live in-process
  `vultra_live_render.dll` shared-texture replacement. The actual 20MTD process
  logged `live-render-shared-status=ok`, GPU checksum
  `253801eb904e01153e44ac6396e10102`, `validation-errors=0`,
  `translator=external-backend` and `denorm-fallback=1`; the ABI harness full
  readback matched `rtv_after.bin` with 0 mismatched bytes. The opt-in device
  path also enables `vulkanMemoryModelDeviceScope` for the GPU-checksum compute
  shader's Device-scope `OpAtomicIAdd` on the result storage buffer
  (VUID-RuntimeSpirv-vulkanMemoryModel-06265). External mode fails closed at
  the proxy and harness boundaries: the helper must be ABI 3 with translator and
  validation exports at load, and the backend/fix-up evidence is rechecked after
  both the shared and pixel renders. A stale ABI 3 DLL or missing shader
  inventory logs the corresponding rejection, leaves the original draw in place
  and does not use a hand-written fallback. Evidence:
  `docs/benchmarks/2026-12-09-t133-live-external-draw/`.
- NVIDIA does not advertise `shaderDenormFlushToZeroFloat32` (or preserve).
  `StripDenormFlushToZero32` removes the unsupported 32-bit execution mode and
  capability and reports `denorm_flush_fallback=true`. The harness has no
  denormal inputs, but this is a semantic compatibility path, not exact
  float-control translation.
- T-086/T-088 remain the hand-translated evidence. T-131 provides
  external-backend pixel equality for the same pair; T-132 adds one real
  captured draw; T-133 runs that draw through the live in-process DLL. This is
  still not a full game frame or general compatibility.

## Current external-path assumptions

`--game-shader-backend` assumes dxbc-spirv's `main` entry points and cb0/cb1
buffers of 64/336 bytes. `--draw-replay-external-backend` assumes `main` entry
points, VS cb0/cb1/cb2 declared views of 48/64/336 bytes at set 0 (captured
files 48/176/368), and a PS
sampler/image pair that can be moved from set 0 to set 1. The live path uses
`VULTRA_LIVE_RENDER_EXTERNAL`/`VULTRA_LIVE_RENDER_SHADER_DIR` and the same
assumptions. A different backend,
entry point, binding assignment or UBO layout needs reflection/mapping before
these paths can be generalized. The primary `vkd3d-compiler` output shape is
therefore untested.

## Next implementation steps

1. Supply an approved `vkd3d-compiler` executable and repeat the T-130/T-131
   translation and replay with the primary backend, recording hashes, SPIR-V
   validation and pixel equality.
2. Define a denormal policy: prefer a backend/device that supports
   `DenormFlushToZero`, or expose the Vultra fix-up as an explicit compatibility
   mode with correctness tests for denormal inputs.
3. Add a launcher/CLI backend-status surface that reports found/missing and the
   exact discovery path without claiming translation.
4. If process-per-shader spawning is too slow, move the external backend into a
   persistent translator host with an IPC protocol and cache; keep it out of the
   game process.
5. Only after a licensing/distribution decision, consider vendoring or shipping
   a backend.

## Blocker

Providing or approving the remaining primary (`vkd3d-compiler`) backend binary
is an operator/user action. The secondary `dxbc-spirv` path is translated and
replayed pixel-exactly, but primary-backend parity and game-draw integration
remain open.
