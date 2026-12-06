# Vultra — Agent Responsibilities and Development Rules

This document defines the multi-agent workflow for Vultra. The repository is the
authoritative source of project state. Every agent must read the relevant docs
before starting work and update them after completing work.

## Agent roles

| # | Role | Ownership |
|---|------|-----------|
| 1 | Lead Architect / Coordinator | Architecture, interfaces, task assignment, integration, roadmap |
| 2 | Graphics Research | Multi-GPU/GVulkan research database (`docs/research/`) |
| 3 | Graphics Translation | D3D/OpenGL -> Vulkan integration, interception, fallbacks |
| 4 | Shader Compiler | Shader ingestion, SPIR-V optimization, caches |
| 5 | Multi-GPU Rendering | Device management, AFR/SFR/RPD/AMGR/HDR modes |
| 6 | Scheduler / Optimization | Cost models, partitioning, pacing, adaptive tuning |
| 7 | Memory / Interconnect | Vultra Bridge transfers, VRAM budgets, compression |
| 8 | Launcher / UI | Library, profiles, runtime management, interface |
| 9 | Benchmarking / QA | Deterministic benchmarks, correctness, regression tests |
| 10 | Security / Compatibility / Review | Independent review, API compliance, licensing |
| 11 | Build / Packaging / Docs | CMake, CI, installers, documentation |

The primary model (DeepSeek V4.1 Flash) acts as Agent 1 and coordinator. Specialized
work is delegated to subagents through the coding environment's task-delegation
facility. If a role cannot be staffed natively, it is executed as a sequential
specialized development pass and that limitation is recorded in `PROJECT_STATE.md`.

## Coordination rules

- Run independent agents concurrently; never fabricate subagent execution or results.
- Give each agent a narrowly scoped task and point it at the exact files it owns.
- One owner per file at a time. Research agents write only under `docs/research/`.
- Every critical graphics subsystem requires independent review before it is
  considered accepted. An agent may not approve its own implementation alone.
- Agents report: changed files, implementation details, tests run, known
  limitations, unresolved issues.
- Integration conflicts are resolved before dependent work continues.
- Never describe experimental, simulated or untested functionality as finished.
  Unimplemented features must be visibly marked in the launcher and docs.

## Development rules

- Language: C++20 for the performance-critical runtime (MSVC / Windows first).
- Graphics backend: Vulkan (dynamic loader; no hard dependency on a system-wide
  Vulkan installation).
- Build: CMake + Ninja. Shaders compiled with `glslc` from the Vulkan SDK.
- Tests: unit tests (`vultra_tests`), GPU integration benchmarks (`vultra_bench`),
  and independent validation against reference outputs.
- Correctness before performance. Every optimization needs a fallback and a
  measurable correctness check.
- No DRM/anti-cheat bypass, no silent system modification, no unsigned kernel
  drivers. Protected games launch unmodified in normal mode.
- Keep the rendering hot path free of blocking operations and per-frame
  allocations; document non-trivial synchronization decisions.
- Commit coherent, independently reviewable changes with honest messages.

## Definition of done for a subsystem

1. Design documented (ARCHITECTURE.md / DECISIONS.md).
2. Implementation compiled with warnings-as-errors where practical.
3. Automated tests pass.
4. Correctness validated (checksum/reference comparison where applicable).
5. Performance measured and recorded (BENCHMARKS.md) or explicitly marked untested.
6. Independent review completed (review notes linked in TASKS.md).
7. Documentation and CHANGELOG updated.
