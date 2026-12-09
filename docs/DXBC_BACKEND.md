# DXBC-to-SPIR-V backend decision and exercise (T-129/T-130)

Status: decided and partially exercised. No backend is bundled or redistributed
in this repository. The MIT-licensed `dxbc-spirv` secondary backend was built
from source outside the repo and translated the captured 20MTD VS/PS pair
through the checked wrapper (T-130). `vkd3d-compiler` is still unavailable, and
the generated modules have not been replayed through the Vultra render path.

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

This is a decision to use an external dependency, **not** a claim of runtime
integration. T-130 exercises the compiler/wrapper boundary but does not
integrate the result into the render path.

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
- The compiler output declares `PhysicalStorageBufferAddresses`,
  `VulkanMemoryModel`, `RoundingModeRTE` and `DenormFlushToZero`. Vultra's
  current `vk::Device::Create` enables only base features, so a render replay
  needs those features enabled and validated first.
- The T-086/T-088 hand-translated 20MTD shaders remain the only real-game
  pixel-equality evidence; T-130 is a real compiler/wrapper result, not a
  runtime translation result.

## Next implementation steps

1. Enable the required Vulkan memory-model/buffer-device-address features and
   replay the T-130 modules through the existing game-shader probe, comparing
   against the D3D11 reference with `max_delta=0`.
2. Supply an approved `vkd3d-compiler` executable and repeat the T-130 run with
   the primary backend, recording hashes and SPIR-V validation.
3. Add a launcher/CLI backend-status surface that reports found/missing and the
   exact discovery path without claiming translation.
4. If process-per-shader spawning is too slow, move the external backend into a
   persistent translator host with an IPC protocol and cache; keep it out of the
   game process.
5. Only after a licensing/distribution decision, consider vendoring or shipping
   a backend.

## Blocker

Providing or approving the remaining primary (`vkd3d-compiler`) backend binary
is an operator/user action. The secondary `dxbc-spirv` path is exercised, but
runtime replay and primary-backend parity are still open.
