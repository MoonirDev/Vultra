# Vultra — Benchmarks and Reproducible Measurements

This file records only measurements produced by the checked-in benchmark harness
on named hardware. Do not add estimated or invented numbers.

## Hardware under test

| Item | Value |
|---|---|
| CPU | AMD Ryzen 9 7900X (12C/24T) |
| GPU 0 | NVIDIA GeForce RTX 5060, 8,278,507,520 B device-local, PCI 0000:01:00.0 |
| GPU 1 | NVIDIA GeForce RTX 3050, 8,431,599,616 B device-local, PCI 0000:05:00.0 |
| Driver | NVIDIA 621.47.0.0, Vulkan 1.4.357 |
| OS | Windows 11 Pro 10.0.26300 |
| Toolchain | MSVC 19.52, CMake/Ninja, Vulkan SDK 1.4.363.0 (shader compilation) |
| Build | `Release`, Vultra 0.1.0, 2026-12-06 |

Both GPUs report separate device groups (`group 0 of 2` and `group 1 of 2`).
They are driven through independent `VkDevice`s; no device-group/SLI assumption
is made. Both expose `VK_KHR_external_memory_win32`,
`VK_KHR_external_semaphore_win32`, timeline semaphores and memory budget.

**Link observation:** at idle, `nvidia-smi` reported GPU 1 at PCIe 1.0 x4
(maximum 4.0 x16) while GPU 0 was at 5.0 x8. Per-GPU readback varied
substantially between runs and iterations (e.g. 12–25 ms at 4K). The machine
owner has identified this as an external link/hardware issue to be fixed; it is
not addressed by Vultra code. The numbers below are reported as measured,
including that bottleneck.

## Methodology (implemented MVP)

- **Compute benchmark:** deterministic 32-bit integer procedural image workload.
  A calibration pass estimates each GPU's throughput; rows are split by measured
  weight with a minimum tile height. The full image is computed once on GPU 0 as
  the reference and once distributed across both GPUs. Validation requires an
  equal FNV-1a 64 checksum and a full `memcmp` (byte-exact).
- **Render benchmark:** deterministic offscreen graphics pipeline (vertex +
  fragment shaders, integer output). Each GPU renders its row tile with the same
  draw stream; tiles are read back and composed on the CPU. Validation compares
  the composed frame against the single-GPU reference checksum and counts
  mismatched pixels (tolerance: 0).
- **Timing:** GPU timestamps per device (validity bits handled). `GPU` is the
  median busy time of the slowest participating GPU. `transfer` is the maximum
  per-GPU readback time (the critical path). `wall` includes recording,
  submission, GPU execution, readback and CPU composition for the measured
  iterations. Warm-up iterations are excluded; the summary uses the median.
- **Readback memory:** host-visible, host-cached memory is preferred when
  available (a write-combined default made composition ~70x slower in an earlier
  run; that bug was fixed before these measurements).
- **No pipeline cache:** shaders are compiled from embedded SPIR-V at startup;
  timings are steady-state after warm-up but include no pipeline-cache reuse
  between processes.
- **Workload settings:** the full suites below use the full defaults
  (128 compute passes, 32 render passes, 48 render layers, 5 iterations).
  The `--quick` preset uses 1920x1080, 32 compute / 16 render passes,
  16 layers, 3 iterations; its checksums differ because the workload
  configuration differs. Compare checksums only within a run, not across
  presets. Reports written after the post-review fixes record these values in
  a `workload` object; earlier archived reports rely on this file for their
  configuration (K-018).

## Results

### 4K full suite — 3840x2160, full defaults, 5 measured iterations

Archived report: `docs/benchmarks/2026-12-06-rtx5060-rtx3050-4k.json`

| Workload | Mode | GPU busy (ms) | Transfer (ms) | CPU compose (ms) | Wall (ms) | Output rate | Speedup | Validation |
|---|---|---|---:|---:|---:|---:|---:|---|
| Compute | single GPU 0 | 3.30 | 1.42 | — | 4.87 | 205.1 fps | 1.00x | checksum `0xcd5e7c0efa291896` |
| Compute | 2 GPUs | 2.31 | 12.39 | 3.14 | 20.60 | 48.5 fps | 0.24x | same checksum, 0 mismatched bytes |
| Render | single GPU 0 | 24.33 | 1.23 | — | 25.91 | 38.6 fps | 1.00x | checksum `0x0828a6346c80eeca` |
| Render | 2 GPUs | 17.36 | 22.10 | 3.11 | 42.72 | 23.4 fps | 0.61x | same checksum, 0 mismatched pixels |

Partition: compute weights 0.686/0.314 → 1476 + 684 rows; render weights
0.721/0.279 → 1550 + 610 rows.

**Interpretation.** Distribution itself works: the split workload completes its
GPU phase in 2.31 ms instead of 3.30 ms (1.43x) for compute and 17.36 ms instead
of 24.33 ms (1.40x) for render, with byte-exact/pixel-exact output. End-to-end
multi-GPU is nevertheless slower because the composed frame must return through
host memory: the slowest per-GPU readback is 12.39 ms (compute) and 22.10 ms
(render), versus 1.42 ms / 1.23 ms for the single-GPU reference. This is the
current PCIe link limitation, not a validation failure. The CPU-staged path is
the deliberately transparent MVP (ADR-004); external-memory transfer and
presentation are not implemented. No game-performance claim is made.

### 1080p full suite — 1920x1080, full defaults, 5 measured iterations

Archived report: `docs/benchmarks/2026-12-06-rtx5060-rtx3050-1080p.json`

| Workload | Mode | GPU busy (ms) | Transfer (ms) | CPU compose (ms) | Wall (ms) | Output rate | Speedup | Validation |
|---|---|---|---:|---:|---:|---:|---:|---|
| Compute | single GPU 0 | 0.83 | 0.31 | — | 1.27 | 787.8 fps | 1.00x | checksum `0xd8fa6ead4479cde1` |
| Compute | 2 GPUs | 0.60 | 11.61 | 0.60 | 17.32 | 57.7 fps | 0.07x | same checksum, 0 mismatched bytes |
| Render | single GPU 0 | 5.81 | 0.29 | — | 6.52 | 153.4 fps | 1.00x | checksum `0x26a9e409faf60b5e` |
| Render | 2 GPUs | 4.19 | 9.15 | 0.61 | 18.32 | 54.6 fps | 0.36x | same checksum, 0 mismatched pixels |

Partition: compute weights 0.684/0.316 → 733 + 347 rows; render weights
0.719/0.281 → 770 + 310 rows.

GPU-phase speedup is consistent (1.38x/1.39x), but the same readback bottleneck
dominates the smaller workload. This table is the full-default 1080p run, not
the quick preset.

## Post-review verification runs

The review fixes changed validation semantics, render tolerance and the
launcher's pass plumbing. These runs verify the corrected build. They are not a
replacement for the original measurements; the PCIe link variance is visible
across runs and must not be interpreted as a code regression or improvement.

### 4K full suite after review — 3840x2160, 5 iterations

Archived report: `docs/benchmarks/2026-12-06-post-review-4k.json`

The report records `workload.compute_passes=128`, `workload.render_passes=32`,
`workload.render_layers=48`, `multi_gpu_requested=true` and
`distributed_validated=true`.

| Workload | Mode | GPU busy (ms) | Transfer (ms) | CPU compose (ms) | Wall (ms) | Output rate | Speedup | Validation |
|---|---|---|---:|---:|---:|---:|---:|---|
| Compute | single GPU 0 | 3.44 | 1.46 | — | 5.05 | 198.0 fps | 1.00x | checksum `0xcd5e7c0efa291896` |
| Compute | 2 GPUs | 2.47 | 22.66 | 3.25 | 37.10 | 27.0 fps | 0.14x | same checksum, 0 mismatched bytes |
| Render | single GPU 0 | 24.38 | 1.18 | — | 25.77 | 38.8 fps | 1.00x | checksum `0x0828a6346c80eeca` |
| Render | 2 GPUs | 17.04 | 12.52 | 3.28 | 35.92 | 27.8 fps | 0.72x | same checksum, 0 mismatched pixels |

Partition: compute weights 0.686/0.314 → 1476 + 684 rows; render weights
0.703/0.297 → 1512 + 648 rows. The GPU phase is still faster with two GPUs
(compute 3.44 → 2.47 ms, render 24.38 → 17.04 ms), but the readback critical
path varied upward in this run (22.66 ms compute, 12.52 ms render). The earlier
4K run recorded 0.24x/0.61x; this run recorded 0.14x/0.72x. Both are honest
samples of the same link problem.

### Quick suite after review — 1920x1080, 3 iterations

Archived report: `docs/benchmarks/2026-12-06-post-review-quick.json`

| Workload | Mode | GPU busy (ms) | Transfer (ms) | CPU compose (ms) | Wall (ms) | Output rate | Speedup | Validation |
|---|---|---|---:|---:|---:|---:|---:|---|
| Compute | single GPU 0 | 0.22 | 0.32 | — | 0.75 | 1340.1 fps | 1.00x | checksum `0x81c061fa84190959` |
| Compute | 2 GPUs | 0.16 | 11.45 | 0.66 | 20.83 | 48.0 fps | 0.04x | same checksum, 0 mismatched bytes |
| Render | single GPU 0 | 1.01 | 0.29 | — | 1.43 | 697.0 fps | 1.00x | checksum `0xc0bf72ab99d4366b` |
| Render | 2 GPUs | 0.74 | 0.36 | 0.57 | 1.86 | 538.1 fps | 0.77x | same checksum, 0 mismatched pixels |

The `workload` object confirms 32 compute passes, 16 render passes and 16
layers. This is the corrected launcher-style quick workload, not the old
128-render-pass full-suite path.

### Launcher UI quick run after review

Evidence: `docs/evidence/launcher-post-review-2026-12-06.png` and archived
report `docs/benchmarks/2026-12-06-launcher-post-review-quick.json`.

The Dashboard button was clicked on a running build of the reviewed launcher.
The launcher log records the child process and the report path; the UI then
loaded the new report without restart. The report's `workload` object confirms
the launcher sent 32 compute passes and 16 render passes, proving the corrected
pass plumbing is used by the UI path, not only by the CLI.

| Workload | Mode | GPU busy (ms) | Transfer (ms) | CPU compose (ms) | Wall (ms) | Output rate | Speedup | Validation |
|---|---|---|---:|---:|---:|---:|---:|---|
| Compute | single GPU 0 | 0.22 | 0.31 | — | 0.65 | 1527.0 fps | 1.00x | checksum `0x81c061fa84190959` |
| Compute | 2 GPUs | 0.16 | 0.41 | 0.53 | 5.98 | 167.1 fps | 0.11x | same checksum, 0 mismatched bytes |
| Render | single GPU 0 | 1.01 | 0.29 | — | 1.50 | 668.8 fps | 1.00x | checksum `0xc0bf72ab99d4366b` |
| Render | 2 GPUs | 0.75 | 0.36 | 0.44 | 1.68 | 596.4 fps | 0.89x | same checksum, 0 mismatched pixels |

This run shows the link variance clearly: the same quick compute workload took
20.83 ms end-to-end in the CLI run above and 5.98 ms here, because the readback
sample changed from 11.45 ms to 0.41 ms. Validation remained exact in both.

### Validation-semantics evidence

- `docs/benchmarks/2026-12-06-post-review-single-quick.json`:
  `--single-only` render run, `status=single-gpu-only`, exit code 0,
  `distributed_validated=false`. A single-GPU run that was explicitly requested
  is valid without claiming distributed validation.
- `docs/benchmarks/2026-12-06-post-review-one-gpu-skipped.json`:
  `--gpus 0` with multi-GPU still requested. The report says
  `status=distributed-skipped`, `success=false`,
  `distributed_validated=false` and the process exits 3. This is the regression
  case for review finding R-001.

## GPU enumeration evidence

Archived report: `docs/benchmarks/2026-12-06-gpu-enumeration.json`

Both devices enumerate with graphics + compute + transfer queues, 64-bit
timestamps, dynamic rendering, descriptor indexing, timeline semaphores, memory
budget and Win32 external-memory/semaphore support. GPU 0 exposes 16 graphics
queues; GPU 1 exposes 16 as well, in separate device groups.

## Validation-layer smoke run

Command: `vultra_bench.exe --benchmark all --quick --validation`

Archived report: `docs/benchmarks/2026-12-06-validation-quick.json`

The report records `validation_requested: true`,
`validation_note: "validation layer enabled"` and `summary.all_valid: true`.
Both workloads still validate exactly (0 mismatches), and no validation messages
or errors were observed. This is a manual smoke run, not yet a CI gate
(`KNOWN_ISSUES.md` K-016).

## Launcher-initiated quick run (UI end-to-end, pre-review)

Evidence: `docs/evidence/launcher-benchmark-run-2026-12-06.png` (window capture)
and archived report `docs/benchmarks/2026-12-06-launcher-quick.json`.

The Dashboard "Run quick benchmark" button was exercised on a running launcher.
The launcher log records the launcher spawning `vultra_bench.exe` with the
`benchmark-*.json` output path; on completion the launcher loaded the report and
displayed the results without a restart. This proves the UI-triggered child
process path; it uses the same harness as the CLI runs above.

| Workload | Mode | GPU busy (ms) | Transfer (ms) | CPU compose (ms) | Wall (ms) | Output rate | Speedup | Validation |
|---|---|---|---|---:|---:|---:|---:|---|
| Compute | single GPU 0 | 0.22 | 0.31 | — | 0.64 | 1556.4 fps | 1.00x | checksum `0x81c061fa84190959` |
| Compute | 2 GPUs | 0.16 | 11.33 | 0.73 | 17.77 | 56.3 fps | 0.04x | same checksum, 0 mismatched bytes |
| Render | single GPU 0 | 1.01 | 0.29 | — | 1.48 | 676.1 fps | 1.00x | checksum `0xc0bf72ab99d4366b` |
| Render | 2 GPUs | 0.77 | 0.37 | 0.54 | 1.85 | 539.8 fps | 0.80x | same checksum, 0 mismatched pixels |

The compute readback samples were 11.49, 0.41 and 11.33 ms; the median reported
is 11.33 ms. That spread matches the unstable PCIe link described above and is
not treated as a code result. The GPU phases were still faster with two GPUs
(compute 0.22 → 0.16 ms, render 1.01 → 0.77 ms). No game-performance claim is
made from this run.

## How to reproduce

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\build.ps1 -Configuration Release
.\build\bin\vultra_tests.exe
.\build\bin\vultra_bench.exe --list-gpus
.\build\bin\vultra_bench.exe --benchmark all --width 1920 --height 1080 --iterations 5
.\build\bin\vultra_bench.exe --benchmark all --width 3840 --height 2160 --iterations 5
.\build\bin\Vultra.exe
```

Benchmark reports are written under `%LOCALAPPDATA%\Vultra\benchmarks\` when
`--json` is not supplied. Reports archived here are unmodified copies of those
files; they include host name, GPU UUIDs, driver versions and per-iteration
samples.

`ctest` is bundled with Visual Studio's CMake and may not be on `PATH`; use
`"C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe" --test-dir .\build --output-on-failure -C Release`.

## Not measured yet

- External-memory / peer-to-peer transfer (Vultra Bridge, T-010).
- Presenting a distributed frame to a window (T-011).
- Transfer-aware scheduling (T-016); weights currently model compute throughput only.
- Any game, translation layer, cross-vendor GPU, 3+ GPU, eGPU, or hybrid laptop configuration.
- Power, clocks, temperature and fan data.
