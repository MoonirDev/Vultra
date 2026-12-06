# Vultra — Changelog

## [0.1.0] — First functional milestone — 2026-12-06

### Added
- Repository bootstrap from an empty directory; `Goal.md` retained as the directive.
- Persistent project documentation: AGENTS, PROJECT_STATE, ARCHITECTURE, ROADMAP,
  TASKS, DECISIONS, RESEARCH, KNOWN_ISSUES, BENCHMARKS, COMPATIBILITY, CHANGELOG,
  LICENSES, HANDOFF, plus README and archived benchmark evidence.
- CMake + Ninja build targeting Windows x64 with MSVC 19.52 and warnings-as-errors.
- Dynamic Vulkan loader with environment bootstrap for systems without a
  registered loader; explicit loader/ICD diagnostics; no system changes.
- GPU enumeration with vendor/device IDs, API/driver versions, memory heaps,
  queue families, device-group membership, UUID, PCI bus and feature support.
- Multi-GPU benchmark harness (`vultra_bench`):
  - deterministic integer compute workload with byte-exact single vs multi-GPU
    validation and FNV-1a 64 checksums;
  - offscreen render workload distributed by weighted horizontal tiles with
    zero-tolerance pixel mismatch reporting;
  - one logical device per GPU, per-device timestamps, calibration-weighted
    scheduling, host-cached readback, CPU composition and JSON reports;
  - CLI: `--list-gpus`, `--benchmark`, `--json`, `--gpus`, `--quick`,
    `--validation`, `--compute-passes`, `--render-passes` (and the legacy
    `--passes` alias) plus workload sizing options.
- Scheduler partition planner with minimum tile rows, deterministic remainder
  assignment, validation and unit tests.
- Win32 + Direct2D launcher with Dashboard, Benchmark, Game library, Settings and
  About pages; GPU cards, latest-report summary, activity log and child-process
  benchmark execution. Explicitly labeled EXPERIMENTAL.
- Manual game library: file picker adds an executable profile; launch is
  unmodified, with no injection, hooking or translation.
- Per-user JSON configuration and profile storage under `%LOCALAPPDATA%\Vultra`.
- Unit tests for JSON, checksum, scheduler, config/profiles, platform helpers,
  report shape and version metadata (14 cases).
- Manual validation-layer smoke run (layer enabled, no validation errors,
  exact outputs) archived in `docs/benchmarks/`.
- Launcher Dashboard button exercised end-to-end: spawned the benchmark child,
  reloaded its report without restart and displayed validated results; evidence
  captured in `docs/evidence/`.
- Archived raw benchmark reports under `docs/benchmarks/`.

### Review follow-up (same experimental milestone)
- Independent Agent 10 review recorded in
  `docs/reviews/2026-12-06-agent-10-initial-milestone.md`; conditional approval
  for an experimental commit. A fresh independent pass is still pending.
- Requested multi-GPU runs that do not execute the distributed path now report
  `distributed-skipped` / `success=false` and exit 3 instead of claiming
  validation. Explicit single-GPU runs remain `single-gpu-only` and valid.
- Render validation now requires exactly zero mismatched pixels; the 0.01%
  tolerance was removed to match the documented policy.
- Separate `--compute-passes` and `--render-passes`; the launcher full suite no
  longer sends the compute pass count to the render workload.
- Reports now record build, workload (resolution, iterations, passes, layers,
  seed) and distributed-validation state. Malformed `--gpus` input is rejected.
- Conservative queue-family usability check; kill-on-close job for benchmark
  children; profile filename sanitization; JSON integer range checks; DPI-scaled
  minimum window size; pipe/error-handle fixes; added regression tests.
- Verified the corrected launcher path end-to-end: the UI-spawned quick run
  recorded 32 compute / 16 render passes, loaded the new report without restart
  and displayed exact validation
  (`docs/evidence/launcher-post-review-2026-12-06.png`).

### Measured result (RTX 5060 + RTX 3050, 4K, 5 iterations)
- Compute and render distributed outputs validate exactly (0 mismatches).
- Distributed GPU phase is ~1.43x/1.40x faster than single-GPU (2.31 vs 3.30 ms;
  17.36 vs 24.33 ms).
- End-to-end is slower (0.24x compute, 0.61x render) because the secondary GPU's
  current PCIe link makes readback dominant (12.39/22.10 ms vs 1.42/1.23 ms).
  This is recorded as a hardware/link limitation, not presented as a win.
- A post-review 4K rerun recorded 0.14x/0.72x with larger compute readback
  variance; the GPU phase remained faster (1.39x/1.43x). Both samples are
  archived; neither is extrapolated into a performance claim.

### Known limitations
See `KNOWN_ISSUES.md`. This is a development milestone, not a production runtime.
Translation layers, VGIR, external-memory transfers, distributed presentation
and the overlay are not implemented. No game has been run through Vultra.
