# DXBC-to-SPIR-V backend decision (T-129)

Status: decided. No backend is installed, bundled or redistributed in this
repository. Real-game DXBC translation remains unavailable until an approved
backend executable is supplied.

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

This is a decision to use an external dependency, **not** a claim that it has
been integrated or that real shaders translate today.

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
- No `vkd3d-compiler`, `dxbc-spirv` or `dxbc_compiler` executable is installed
  on this machine. No real-game DXBC has been translated through a real backend.
- The T-086/T-088 hand-translated 20MTD shaders remain the only real-game
  translation evidence and are not a backend integration.

## Next implementation steps

1. Supply an approved `vkd3d-compiler` executable and verify the captured 20MTD
   VS/PS pair through the real wrapper, recording hashes and SPIR-V validation.
2. Add a launcher/CLI backend-status surface that reports found/missing and the
   exact discovery path without claiming translation.
3. If process-per-shader spawning is too slow, move the external backend into a
   persistent translator host with an IPC protocol and cache; keep it out of the
   game process.
4. Only after a licensing/distribution decision, consider vendoring or shipping
   a backend.

## Blocker

Providing the backend binary is an operator/user action. Without it, this
milestone is a documented architecture decision, not working real-game
translation.
