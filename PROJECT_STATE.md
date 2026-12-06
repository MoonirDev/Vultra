# Vultra — Current Implementation Status

Last updated: 2026-12-06, first functional milestone after the initial
independent review and its fix pass.

## Summary

The repository started with only `Goal.md`. This milestone now provides a
buildable Windows Vulkan runtime and launcher that:

1. enumerates two physical GPUs through a dynamically loaded Vulkan loader,
2. runs deterministic native Vulkan compute and render benchmarks,
3. distributes each workload across both GPUs with calibrated weighted row
   tiles and independent logical devices,
4. validates the distributed output against a single-GPU reference (byte-exact
   compute, zero-pixel-mismatch render), and
5. reports single vs multi-GPU timing as JSON, with a native launcher UI.

The first milestone in `Goal.md` §26 is therefore functionally met: GPU
detection, a validated distributed workload, and comparison against single-GPU
execution all run on real hardware. Agent 10 reviewed the milestone with
conditional approval for an experimental commit; the High and Medium findings
were fixed and recorded in `docs/reviews/2026-12-06-agent-10-initial-milestone.md`,
but a fresh independent pass over the fixes is still pending. The distributed
path is currently **transfer-bound** on this machine because of the RTX 3050's
observed PCIe link state; measured results are recorded without adjustment in
`BENCHMARKS.md`.

## Verified evidence

| Check | Result | Evidence |
|---|---|---|
| Release build | Pass | MSVC 19.52 `/W4 /WX`, `scripts/build.ps1` |
| Unit tests | 14/14 pass | `vultra_tests.exe`; CTest 1/1 passed |
| GPU enumeration | 2 devices, 2 usable | `docs/benchmarks/2026-12-06-gpu-enumeration.json` |
| Device groups | Separate (`group 0 of 2`, `group 1 of 2`) | Enumeration report |
| Compute distribution, 4K | Byte-exact, 0 mismatches | `docs/benchmarks/2026-12-06-rtx5060-rtx3050-4k.json` |
| Render distribution, 4K | Pixel-exact, 0 mismatches | Same report |
| Single vs multi comparison | Recorded for GPU, transfer, compose, wall | `BENCHMARKS.md` |
| Launcher UI | Launches, detects GPUs, loads report, exits cleanly | `docs/evidence/launcher-dashboard-2026-12-06.png` (manual capture) |
| Launcher benchmark button | Starts child benchmark, reloads report, shows validated results | `docs/evidence/launcher-benchmark-run-2026-12-06.png`; `docs/benchmarks/2026-12-06-launcher-quick.json` |
| Launcher after review | UI run sent 32 compute / 16 render passes; new report loaded; screenshot shows exact 0 px | `docs/evidence/launcher-post-review-2026-12-06.png`; `docs/benchmarks/2026-12-06-launcher-post-review-quick.json` |
| Benchmark isolation | Child process + JSON, timeout, log capture | `src/launcher/benchmark_client.*` |
| Validation-layer run | Layer enabled, no validation errors, outputs still exact | `docs/benchmarks/2026-12-06-validation-quick.json` |
| Independent review | Conditional approval; findings and fixes recorded | `docs/reviews/2026-12-06-agent-10-initial-milestone.md` |
| Post-review 4K run | 128 compute / 32 render passes recorded; both exact | `docs/benchmarks/2026-12-06-post-review-4k.json` |
| Requested-but-skipped distributed run | `distributed-skipped`, exit 3 | `docs/benchmarks/2026-12-06-post-review-one-gpu-skipped.json` |
| Explicit single-GPU run | `single-gpu-only`, exit 0, not claimed as distributed | `docs/benchmarks/2026-12-06-post-review-single-quick.json` |

## What exists now

| Component | State | Notes |
|---|---|---|
| Persistent project docs | Complete for this milestone | Root documents + research + reviews + archived reports |
| CMake/Ninja build | Working | MSVC, warnings-as-errors, Vulkan SDK shader tools |
| Dynamic Vulkan bootstrap | Working | Loader/ICD discovery, explicit diagnostics |
| GPU enumeration | Working | Vendor/device/memory/queues/groups/PCI/UUID/features |
| Compute benchmark | Working | Integer-deterministic, FNV-1a + `memcmp` validation |
| Render benchmark | Working | Offscreen graphics pipeline, SFR row tiles, zero-pixel tolerance |
| Multi-GPU execution | Working (MVP) | One logical device per GPU, calibrated weights; skipped requested-distributed runs are not marked validated |
| Scheduler | Working (MVP) | Calibrated compute weights, min tile rows, largest remainder |
| CPU readback/composition | Working | Host-cached staging; compose included in wall time |
| Launcher UI | Working (MVP) | Win32 + Direct2D; Dashboard/Benchmark/Library/Settings/About |
| Game library | Manual only | File picker adds an `.exe`; launches it unmodified |
| JSON/config/paths/logging | Working | Unit-tested; per-user data under `%LOCALAPPDATA%\Vultra` |
| Unit tests | Working | 14 cases; CTest integration; still thin around CLI parsing |
| Translation layers | Research only | No `src/translate`, no DLL replacement, no game tested |
| Vultra Bridge | Not implemented | External-memory transfer is future work |
| VGIR/compiler/overlay/SDK | Not implemented | Not surfaced as working features |

## Development environment

- Windows 11 Pro 10.0.26300, AMD Ryzen 9 7900X.
- NVIDIA RTX 5060 (PCI 0000:01:00.0) + RTX 3050 (PCI 0000:05:00.0), driver
  621.47.0.0, Vulkan 1.4.357; separate device groups.
- Visual Studio 18 Community (MSVC 19.52), Windows SDK 10.0.26100.
- CMake/Ninja bundled with Visual Studio; Vulkan SDK 1.4.363.0.
- No system-registered Vulkan loader. Vultra locates the loader and ICD shipped
  in the NVIDIA DriverStore for its own process only; no system changes.

## Multi-agent execution notes

- Agent 2 (graphics research) completed
  `docs/research/MULTIGPU_RESEARCH.md` (425 lines, 49 references).
- Agent 3 (translation research) completed
  `docs/research/TRANSLATION_INTEGRATION.md` (400 lines, 40 references).
- Agent 1 implemented the runtime, benchmarks, scheduler, launcher and tests.
- Agent 10 completed an independent review of the milestone and returned
  conditional approval for an experimental commit. Its findings are summarized
  in `docs/reviews/2026-12-06-agent-10-initial-milestone.md`; fixes are tracked in
  `TASKS.md` and `KNOWN_ISSUES.md`.
- The fixes have not received a fresh independent review. No self-approval is
  claimed and the milestone is not described as fully reviewed.
- No subagent result is claimed unless the subagent actually returned it.

## Honest limitations

- Multi-GPU end-to-end performance is slower than single-GPU on this machine:
  the secondary GPU's current PCIe link makes readback dominant. Recorded 4K
  wall-clock speedups are 0.24x/0.61x in the original run and 0.14x/0.72x in
  the post-review rerun, with a 1.38x-1.43x faster GPU phase. The post-review
  launcher quick run recorded 0.11x/0.89x, again showing link variance. The
  owner reports an external link/hardware fix is pending.
- The transfer path is CPU-staged (ADR-004), not the planned Vultra Bridge
  external-memory path. No peer-to-peer transfer has been tested.
- No distributed frame has been presented to a window or swapchain.
- No game has been run through Vultra. The launcher adds profiles and launches
  executables unmodified; there is no injection, hooking or translation.
- Cross-vendor, 3+ GPU, eGPU, hybrid and identical-SLI configurations are untested.
- The launcher has no automated UI test; verification is manual screenshots and
  log inspection. The Dashboard quick-benchmark button was exercised end-to-end
  (child started, report reloaded, 0 mismatches). Only the latest
  `benchmark-*.json` report is auto-loaded. The corrected full-suite pass
  plumbing is verified by a CLI 4K run, not yet by an automated launcher test.
- The scheduler models compute throughput only. Transfer-aware weighting is
  backlog item T-016.
- The compute workload is synthetic; it is not a game-performance predictor.
