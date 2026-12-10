# Vultra — Development Roadmap

Status legend: [x] done, [~] in progress, [ ] not started, [!] blocked.

## Phase 0 — Research and architecture
- [x] Inspect repository and environment (Windows 11, dual NVIDIA GPUs, MSVC/CMake/Vulkan SDK).
- [x] Establish agent coordination (AGENTS.md) and persistent memory documents.
- [x] Document architecture and interfaces (ARCHITECTURE.md).
- [x] Establish licensing requirements (LICENSES.md).
- [x] Identify technical risks (KNOWN_ISSUES.md).
- [x] Create build infrastructure (CMake + Ninja + scripts).
- [x] Research database: `docs/research/MULTIGPU_RESEARCH.md` (Agent 2, 49 refs) and
  `docs/research/TRANSLATION_INTEGRATION.md` (Agent 3, 40 refs).

## Phase 1 — Functional graphics foundation
- [x] GPU enumeration through dynamically loaded Vulkan.
- [x] Vulkan initialization and device capability detection.
- [x] Native Vulkan benchmark harness (compute + render).
- [x] Single-GPU reference rendering with deterministic output.
- [x] GPU timestamp collection (per-device queries, validity bits handled).
- [~] Resource management (dedicated allocations for MVP; pool/suballocator pending).
- [ ] Automated validation-layer verification in CI (layers present; run pending).

## Phase 2 — Multi-GPU proof of concept
- [x] Independent logical devices (one VkDevice per GPU).
- [x] Device-group compatibility investigation (enumerated; separate groups confirmed).
- [x] Weighted row-tile workload distribution across two GPUs.
- [x] Cross-GPU validation against single-GPU reference (byte-exact compute; zero-mismatch render).
- [x] End-to-end comparison recorded with GPU/transfer/compose/wall breakdown.
- [~] Cross-GPU transfers (host staging, shared host memory and D3D12 cross-adapter sharing measured; true peer VRAM unavailable on this hardware).
- [x] Transfer benchmark (same-device external-memory probe, host staging, shared host memory and D3D12 cross-adapter).
- [x] D3D12 cross-adapter feasibility probe (system-memory-backed, T-042).
- [x] CUDA peer-VRAM capability probe (negative: no peer access, PHB/no NVLink, T-045).
- [ ] True peer-VRAM/vendor P2P transfer mechanism (requires different hardware).
- [x] Present a distributed frame to a window through a Vulkan swapchain (T-011).
- [x] Continuous paced presentation loop with swapchain recreation (T-060).

## Phase 3 - Graphics translation
- [x] Translation strategy research (staged DXVK/VKD3D-Proton plan, licensing, activation model).
- [x] Translation/interception milestone plan (T-046).
- [x] Pass-through translation capability probe (T-047, read-only).
- [x] Pass-through D3D11 proxy skeleton with opt-in activation (T-048).
- [x] Windowed D3D11 pass-through clear/readback/present probe (T-050).
- [x] Read-only DXGI adapter enumeration probe (T-051).
- [x] Opt-in D3D11/D3D12/OpenGL feature-level probe (T-052).
- [x] Capture and inventory D3D11 DXBC from eight real games across Unity, GameMaker and Source 2 at `Create*Shader` (T-079/T-083; inventory only).
- [x] Compile one captured synthetic HLSL VS/PS pair to SPIR-V and validate it against the D3D11 reference (T-075/T-077).
- [x] Present that one translated synthetic frame through Vultra's Vulkan presenter (T-080; opt-in, not a game loop).
- [x] Manually translate one captured game DXBC pixel shader to GLSL/SPIR-V and validate it against the DXBC D3D11 reference (T-086; one PS, harness VS).
- [x] Manually translate the matching captured game vertex shader with POSITION/COLOR and identity CB0/CB1, and validate the VS/PS pair exactly (T-088; harness draw, no resources).
- [ ] Licensing decision for shipping translation DLLs (ADR required before any binary is added).
- [ ] Integrate DirectX 11 translation path for non-protected samples.
- [ ] Per-game runtime activation with rollback.
- [x] Immediate-context `Draw`/`DrawIndexed`/instanced/indirect interception with shader/geometry metadata logging (T-090; metadata only).
- [x] Capture real draw state/geometry and replay it through Vulkan (T-091; one 20MTD draw, exact RTV match, negative control; offline only).
- [x] Replace the captured draw in-process and write back to D3D11 (T-092; precomputed Vulkan output, one immediate draw, next-Present within run-to-run variance, wrong-output control).
- [x] Independent review of in-process replacement (T-097).
- [x] Live in-process Vulkan rendering of the captured draw, with CPU readback and D3D11 upload (T-098).
- [x] Independent review of live in-process rendering (T-100).
- [x] Shared D3D11/Vulkan Texture2D import/round-trip probe (T-101; all three GPUs, keyed mutex, byte-exact).
- [x] Shared-texture live upload with checksum gate (T-103; GPU copy to the game RTV, helper still reads back for the checksum).
- [x] GPU-side checksum reduction and 16-byte checksum gate (T-105). T-107a zero-readback post-draw overwrite approved by ADR-060; not implemented.
- [ ] Command instrumentation for VGIR.

## Phase 4 — Rendering intermediate representation
- [ ] VGIR schema and serialization.
- [ ] Rendering command analysis and dependency tracking.
- [ ] Render dependency graph construction.
- [ ] Safe parallel execution identification.

## Phase 5 — Shader compiler
- [ ] Shader ingestion (SPIR-V embedded; DXBC/DXIL/GLSL/HLSL pipeline).
- [x] Prototype HLSL→SPIR-V compilation with required `spirv-val` for one synthetic VS/PS pair (T-075); game DXBC ingestion remains unimplemented.
- [x] Hand-translate one captured game DXBC PS and its matching VS and validate them against the original DXBC reference (T-086/T-088); automatic DXBC ingestion/decompilation remains unimplemented.
- [ ] SPIR-V optimization integration (SPIRV-Tools available in SDK).
- [ ] Shader cache and pipeline cache.
- [ ] Optimized vs reference correctness comparison.

## Phase 6 — Adaptive scheduler
- [x] Calibration-based device weighting (MVP, compute throughput).
- [x] Partition planning with minimum tile size and validation.
- [x] Cost model including transfer/sync overhead (T-016; model and CLI only,
  benchmark/runtime wiring is T-016a).
- [x] Hysteresis/cooldown-based adaptive mode selection (model-level, T-016).
- [~] Render-benchmark integration is opt-in and experimental (T-016a);
  compute/runtime enforcement and composition calibration are T-016b.
- [ ] Automatic single-GPU fallback in the runtime.

## Phase 7 — Advanced multi-GPU rendering
- [ ] AFR with temporal compatibility detection.
- [x] SFR horizontal tile split (benchmark workload).
- [ ] Render-pass distribution.
- [ ] Asymmetric rendering.
- [ ] Hybrid automatic mode.

## Phase 8 — Unified launcher
- [x] Native lightweight UI (Win32 + Direct2D, dark theme; EXPERIMENTAL label).
- [x] GPU view with capability/memory/PCIe/group information.
- [x] Benchmark runner with JSON reports, validation and speedup display.
- [x] Per-game profile schema, manual add/remove via file picker, launch unmodified.
- [x] Steam library discovery and profile import (T-014); GOG/Epic
  discovery, storefront launch URIs and UI automation remain T-014a.
- [ ] Runtime version management and rollback UI.

## Phase 9 — Advanced compatibility
- [ ] D3D12/OpenGL expansion.
- [ ] Modern rendering technique handling (TAA/upscaling/ray tracing).
- [ ] Game-specific compatibility profile database.

## Phase 10 — SDK and ecosystem
- [ ] Addon ABI, manifests, permission model.
- [ ] Example addons.
- [ ] MoonSR interoperability protocol.

## Phase 11 — Release engineering
- [x] Independent review of the benchmark/launcher milestone (five passes;
  conditional experimental acceptance).
- [x] Bridge transfer probe reviewed separately: T-036 rejected invalid
  cross-device `OPAQUE_WIN32` usage; T-038 conditionally accepted the corrected
  same-device probe.
- [x] Host-staged baseline accepted as experimental after report-discovery,
  provenance and documentation fixes (T-041).
- [x] Shared-host-memory baseline accepted as experimental after the T-043
  follow-up.
- [x] D3D12 cross-adapter feasibility probe accepted as experimental after the
  T-044 follow-up.
- [x] CUDA peer-VRAM capability probe accepted as a negative capability result
  (T-045); true peer VRAM requires different hardware.
- [ ] Regression suite and extended stability tests.
- [ ] Installer/portable build.
- [ ] User documentation and compatibility report.
- [ ] Published reproducible benchmarks (raw reports exist; publication format pending).

## Phase 12 — Continuous improvement
- [ ] Iterate on largest verified bottleneck with measurements and reviews.

## Immediate next milestones
1. Merge the read-only Bridge capability probe and implement the Win32
   handle export/import transfer experiment (T-010/T-034). **Done.**
2. Implement the Vultra Bridge transfer benchmark (external memory probe,
   host staging, shared host memory, D3D12 cross-adapter, CUDA peer-VRAM
   capability, T-010/T-037/T-040/T-042/T-045). **Done; true peer VRAM is
   unavailable on this hardware.**
3. Wire the T-016 cost model into the benchmark planner and runtime (T-016a)
   so slow links receive less work automatically.
4. Present a distributed frame to a window (T-011).
5. Build the opt-in pass-through D3D11 proxy skeleton (T-048), then decide the
   translation-DLL distribution policy (ADR) before writing the Phase 3 path.
