# Vultra — Benchmarks and Reproducible Measurements

This file records only measurements produced by the checked-in benchmark harness
on named hardware. Do not add estimated or invented numbers.

## Hardware under test

| Item | Value |
|---|---|
| CPU | AMD Ryzen 9 7900X (12C/24T) |
| GPU | NVIDIA GeForce RTX 5060, 8,278,507,520 B device-local, PCI 0000:01:00.0 |
| GPU | NVIDIA GeForce RTX 3050, 8,431,599,616 B device-local, PCI 0000:05:00.0 |
| GPU | AMD Radeon(TM) Graphics (integrated), 10.5 GiB device-local, no PCI/UUID, driver 2.0.353, Vulkan 1.4.315 |
| Driver | NVIDIA 621.47.0.0, Vulkan 1.4.357; AMD 2.0.353, Vulkan 1.4.315 |
| OS | Windows 11 Pro 10.0.26300 |
| Toolchain | MSVC 19.52, CMake/Ninja, Vulkan SDK 1.4.363.0 (shader compilation) |
| Build | `Release`, Vultra 0.1.0, 2026-12-06 |

The two NVIDIA GPUs report separate device groups; the AMD integrated GPU is a
third independent device group. They are driven through independent `VkDevice`s;
no device-group/SLI assumption is made. All three expose
`VK_KHR_external_memory_win32`, `VK_KHR_external_semaphore_win32`, timeline
semaphores and memory budget.

The 4K and 1080p tables below were captured in the earlier two-GPU
configuration. A separate three-GPU cross-vendor quick run is recorded later;
it validates exactly but is not a 4K/full-suite measurement.

**Link observation:** at idle, `nvidia-smi` reported the RTX 3050 at PCIe 1.0 x4
(maximum 4.0 x16) while the RTX 5060 was at 5.0 x8. Per-GPU readback varied
substantially between runs and iterations (e.g. 12–25 ms at 4K). The machine
owner has identified this as an external link/hardware issue to be fixed; it is
not addressed by Vultra code. The numbers below are reported as measured,
including that bottleneck.

## Methodology (implemented MVP)

- **Compute benchmark:** deterministic 32-bit integer procedural image workload.
  A calibration pass estimates each GPU's throughput; rows are split by measured
  weight with a minimum tile height. Selected GPUs are sorted by PCI
  bus/device/function so enumeration-order changes do not move the reference.
  The full image is computed once on the first GPU in that order (RTX 5060 at
  `0000:01:00.0` on this machine) and once distributed across both GPUs.
  Validation requires an equal FNV-1a 64 checksum and an element-by-element
  32-bit comparison (byte-exact, no tolerance).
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
  presets. Schema-2 reports record these values in a `workload` object plus a
  build ID and `distributed_validated` state; schema-1 reports rely on this file
  for their configuration and are labelled legacy by the launcher (K-018).

## Graphics/compute queue families (T-027)

Devices create the graphics queue and, when the GPU exposes a distinct compute
family with valid timestamps, a second compute queue and command pool. Compute
workers allocate from the compute pool, submit to the compute queue and use that
family's timestamp bits. If the split family has no timestamps, the graphics
queue is the fallback. On this machine the selector chooses dedicated compute
families (2/2/1) rather than the graphics family, so the split path is
hardware-exercised. The timestamp-less split-family fallback remains
code-inspected because no such GPU is present.

A validation-enabled `--benchmark compute --quick` run validates the split path
across all three GPUs: distributed output matched the single-GPU reference
byte-for-byte (checksum `0x81c061fa84190959`, 0 mismatches, 0 validation
errors). Evidence `docs/benchmarks/2026-12-09-t027-compute-queue-quick.json` and
the matching `.txt`.

## Results

### 4K full suite — 3840x2160, full defaults, 5 measured iterations

Archived report: `docs/benchmarks/2026-12-06-rtx5060-rtx3050-4k.json`

| Workload | Mode | GPU busy (ms) | Transfer (ms) | CPU compose (ms) | Wall (ms) | Output rate | Speedup | Validation |
|---|---|---|---:|---:|---:|---:|---:|---|
| Compute | single GPU (RTX 5060) | 3.30 | 1.42 | — | 4.87 | 205.1 fps | 1.00x | checksum `0xcd5e7c0efa291896` |
| Compute | 2 GPUs | 2.31 | 12.39 | 3.14 | 20.60 | 48.5 fps | 0.24x | same checksum, 0 mismatched bytes |
| Render | single GPU (RTX 5060) | 24.33 | 1.23 | — | 25.91 | 38.6 fps | 1.00x | checksum `0x0828a6346c80eeca` |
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
the deliberately transparent MVP (ADR-004); a same-device external-memory
transfer probe and a host-staged cross-device baseline are implemented, but
`OPAQUE_WIN32` is not a valid cross-device path (see the Bridge transfer
sections), and continuous game presentation is not implemented. No
game-performance claim is made.

### Three-GPU 4K full suite (T-035)

Validation-enabled 3840×2160 full-default run on RTX 5060 + RTX 3050 + AMD iGPU
(build `207bcdf7b5bb`):

| Workload | Status | Single checksum | Distributed checksum | Mismatched pixels | Speedup |
|---|---|---|---:|---:|---:|
| Compute | validated | `0xcd5e7c0efa291896` | `0xcd5e7c0efa291896` | 0 | 0.24x |
| Render | validated | `0x0828a6346c80eeca` | `0x0828a6346c80eeca` | 0 | 0.44x |

Render weights were `0.686 / 0.266 / 0.048`. Multi-GPU remains slower than the
RTX 5060 reference at 4K because the composed frame returns through host memory;
this is a correctness result. No discrete AMD or Intel GPU was available, so
that part of T-035 remains untested. Evidence
`docs/benchmarks/2026-12-09-t035-4k-three-gpu.{json,txt}`.

### 1080p full suite — 1920x1080, full defaults, 5 measured iterations

Archived report: `docs/benchmarks/2026-12-06-rtx5060-rtx3050-1080p.json`

| Workload | Mode | GPU busy (ms) | Transfer (ms) | CPU compose (ms) | Wall (ms) | Output rate | Speedup | Validation |
|---|---|---|---:|---:|---:|---:|---:|---|
| Compute | single GPU (RTX 5060) | 0.83 | 0.31 | — | 1.27 | 787.8 fps | 1.00x | checksum `0xd8fa6ead4479cde1` |
| Compute | 2 GPUs | 0.60 | 11.61 | 0.60 | 17.32 | 57.7 fps | 0.07x | same checksum, 0 mismatched bytes |
| Render | single GPU (RTX 5060) | 5.81 | 0.29 | — | 6.52 | 153.4 fps | 1.00x | checksum `0x26a9e409faf60b5e` |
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
The archived schema-2 reports were produced by build
`2026-12-06T15:40:57Z 8efea45a117f`. The post-review Low-risk fixes after the
fifth review do not change successful-run benchmark outputs.

### 4K full suite after review — 3840x2160, 5 iterations

Archived report: `docs/benchmarks/2026-12-06-post-review-4k.json`

The report records `workload.compute_passes=128`, `workload.render_passes=32`,
`workload.render_layers=48`, `multi_gpu_requested=true` and
`distributed_validated=true`.

| Workload | Mode | GPU busy (ms) | Transfer (ms) | CPU compose (ms) | Wall (ms) | Output rate | Speedup | Validation |
|---|---|---|---:|---:|---:|---:|---:|---|
| Compute | single GPU (RTX 5060) | 3.47 | 1.33 | — | 6.27 | 159.5 fps | 1.00x | checksum `0xcd5e7c0efa291896` |
| Compute | 2 GPUs | 2.92 | 11.92 | 3.85 | 30.12 | 33.2 fps | 0.21x | same checksum, 0 mismatched bytes |
| Render | single GPU (RTX 5060) | 23.17 | 1.16 | — | 25.03 | 39.9 fps | 1.00x | checksum `0x0828a6346c80eeca` |
| Render | 2 GPUs | 21.84 | 8.52 | 3.63 | 48.13 | 20.8 fps | 0.52x | same checksum, 0 mismatched pixels |

Partition: compute weights 0.730/0.270 → 1569 + 591 rows; render weights
0.952/0.048 → 2041 + 119 rows. The GPU phase was only modestly faster with two
GPUs in this run (compute 3.47 → 2.92 ms, render 23.17 → 21.84 ms), while the
readback critical path and composition still dominated end-to-end time. Earlier
4K samples recorded 0.24x/0.61x, 0.14x/0.72x and 0.21x/0.73x; this run recorded
0.21x/0.52x. The 0.14/0.72 and 0.21/0.73 reports were overwritten during
evidence refresh and came from earlier builds; only the final sample is
archived here. None is a performance claim.

### Quick suite after review — 1920x1080, 3 iterations

Archived report: `docs/benchmarks/2026-12-06-post-review-quick.json`

| Workload | Mode | GPU busy (ms) | Transfer (ms) | CPU compose (ms) | Wall (ms) | Output rate | Speedup | Validation |
|---|---|---|---:|---:|---:|---:|---:|---|
| Compute | single GPU (RTX 5060) | 0.22 | 0.31 | — | 0.61 | 1634.3 fps | 1.00x | checksum `0x81c061fa84190959` |
| Compute | 2 GPUs | 0.16 | 2.53 | 0.83 | 12.56 | 79.6 fps | 0.05x | same checksum, 0 mismatched bytes |
| Render | single GPU (RTX 5060) | 1.02 | 0.29 | — | 1.47 | 678.7 fps | 1.00x | checksum `0xc0bf72ab99d4366b` |
| Render | 2 GPUs | 0.74 | 11.31 | 0.95 | 20.08 | 49.8 fps | 0.07x | same checksum, 0 mismatched pixels |

The `workload` object confirms 32 compute passes, 16 render passes and 16
layers. This is the corrected launcher-style quick workload, not the old
128-render-pass full-suite path.

### Launcher UI quick run after review

Evidence: `docs/evidence/launcher-post-review-2026-12-06.png` and archived
report `docs/benchmarks/2026-12-06-launcher-post-review-quick.json`.

The Dashboard button was clicked on a running launcher. The launcher log
records the child process and the report path; the UI then loaded the new report
without restart. The report's `workload` object confirms the quick preset (32
compute / 16 render passes). This proves the quick UI path; the separate
full-suite argument path is covered by the next section.

| Workload | Mode | GPU busy (ms) | Transfer (ms) | CPU compose (ms) | Wall (ms) | Output rate | Speedup | Validation |
|---|---|---|---:|---:|---:|---:|---:|---|
| Compute | single GPU (RTX 5060) | 0.22 | 0.31 | — | 0.64 | 1560.1 fps | 1.00x | checksum `0x81c061fa84190959` |
| Compute | 2 GPUs | 0.16 | 0.42 | 0.41 | 1.40 | 714.7 fps | 0.46x | same checksum, 0 mismatched bytes |
| Render | single GPU (RTX 5060) | 1.01 | 0.29 | — | 1.44 | 695.5 fps | 1.00x | checksum `0xc0bf72ab99d4366b` |
| Render | 2 GPUs | 0.76 | 0.37 | 0.33 | 1.63 | 613.3 fps | 0.88x | same checksum, 0 mismatched pixels |

This run shows that small-workload wall times are noisy: the same quick compute
workload took 12.56 ms end-to-end in the CLI run above and 1.40 ms here, with
transfer samples of 2.53 ms and 0.42 ms. Validation remained exact. Do not treat
quick-run wall times as stable performance numbers.

### Launcher full-suite argument path after review

Evidence: `docs/evidence/launcher-full-suite-post-review-2026-12-06.png` and
archived report
`docs/benchmarks/2026-12-06-launcher-full-suite-post-review-small.json`.

This is a plumbing verification, not a performance sample. The launcher was
started with a temporary `config.json` of 320x64, 1 iteration, 3 compute
passes, 5 render passes and 2 layers. The "Run full suite" button spawned the
child and the resulting report records exactly
`workload={320,64,1,3,5,2}`. Both workloads validated exactly and the launcher
loaded the report. This proves the launcher sends the separate compute/render
pass values on the full-suite path; earlier evidence only covered `--quick`.

### Three-GPU cross-vendor quick run

Archived report: `docs/benchmarks/2026-12-06-three-gpu-quick.json`

The current machine exposes two NVIDIA GPUs plus an AMD integrated GPU. This
run selected all three independent devices; the RTX 5060 remained the single
reference by PCI order.

| Workload | Mode | GPU busy (ms) | Transfer (ms) | CPU compose (ms) | Wall (ms) | Output rate | Speedup | Validation |
|---|---|---|---:|---:|---:|---:|---:|---|
| Compute | single RTX 5060 | 0.21 | 0.31 | — | 0.66 | 1516.8 fps | 1.00x | checksum `0x81c061fa84190959` |
| Compute | 3 GPUs | 1.06 | 0.38 | 0.38 | 2.57 | 388.8 fps | 0.26x | same checksum, 0 mismatched bytes |
| Render | single RTX 5060 | 1.01 | 0.29 | — | 1.42 | 702.9 fps | 1.00x | checksum `0xc0bf72ab99d4366b` |
| Render | 3 GPUs | 3.39 | 0.35 | 0.78 | 9.14 | 109.5 fps | 0.16x | same checksum, 0 mismatched pixels |

Partition: compute weights 0.649/0.302/0.048 → 686 + 328 + 66 rows; render
weights 0.677/0.275/0.048 → 714 + 300 + 66 rows. The AMD integrated GPU
received about 5% of the rows. **This is the first cross-vendor validation in
the repository: compute and render outputs matched exactly.** It is a quick
workload, not a 4K/full-suite or performance claim; the integrated GPU and the
unstable NVIDIA PCIe link both limit end-to-end speedup.

### Validation-semantics evidence

- `docs/benchmarks/2026-12-06-post-review-single-quick.json`:
  `--single-only` render run, `status=single-gpu-only`, exit code 0,
  `distributed_validated=false`. A single-GPU run that was explicitly requested
  is valid without claiming distributed validation.
- `docs/benchmarks/2026-12-06-post-review-one-gpu-skipped.json`:
  `--gpus 1` (the RTX 5060 in this enumeration) with multi-GPU still requested.
  The report says `status=distributed-skipped`, `success=false`,
  `distributed_validated=false` and the process exits 3. The non-selected GPU
  records `usable=true`, `selected=false`, `participated=false`.
- `docs/benchmarks/2026-12-06-post-review-h1-small.json`:
  `--width 64 --height 1` with two calibrated GPUs. The scheduler produces one
  tile, so the benchmark refuses to call it distributed: `distributed-skipped`,
  `success=false`, exit 3. `participating_gpus` contains only the reference GPU,
  the other GPU records `participated=false`, and `weights`/`tiles` are empty.
  This is the regression case for follow-up finding H-1 and the third-review
  participation defect. The launcher participation view is captured in
  `docs/evidence/launcher-h1-participation-2026-12-06.png`.

## GPU enumeration evidence

Archived report: `docs/benchmarks/2026-12-06-gpu-enumeration-post-review.json`

The schema-2 report serializes each device's `queue_summary` and `features`
array. The NVIDIA GPUs expose 16 graphics queues; the AMD integrated GPU
exposes 8. All three report 64-bit timestamps, dynamic rendering, descriptor
indexing, timeline semaphores, memory budget and Win32
external-memory/semaphore support. They are in separate device groups.
`participated` is false in this list-only snapshot.

## Vultra Bridge capability probe (read-only)

Command: `vultra_bench.exe --bridge-capabilities --json docs/benchmarks/2026-12-06-bridge-capabilities.json`

Archived report: `docs/benchmarks/2026-12-06-bridge-capabilities.json`

All three GPUs report `VK_KHR_external_memory_win32` and
`VK_KHR_external_semaphore_win32`. The capability query for a transfer
source/destination buffer reports:

| Handle type | RTX 3050 | RTX 5060 | AMD integrated |
|---|---|---|---|
| `OPAQUE_WIN32` buffer | exportable + importable | exportable + importable | exportable + importable |
| `D3D12_HEAP` buffer | importable | importable | compatible, no feature |
| `D3D12_RESOURCE` buffer | importable | importable | dedicated-only + importable |
| `D3D11_TEXTURE` buffer | compatible, no feature | compatible, no feature | dedicated-only + importable |
| `OPAQUE_WIN32` semaphore | exportable + importable | exportable + importable | exportable + importable |

The archived report was produced by build
`2026-12-06T16:42:48Z 38601de3a75e`. **This is a capability probe only.** It
does not export a Win32 handle, import it on another device, or measure transfer
bandwidth/latency. The report's `note` field states this explicitly. For
`OPAQUE_WIN32`, cross-device import is not permitted by Vulkan. T-037 measures
host staging and T-040 measures shared host memory; T-045 evaluated CUDA peer
VRAM and found no peer access on this hardware. Capability bits alone do not
prove a working import, even on the same physical device.

## Vultra Bridge transfer probe (T-010)

Commands:

```text
vultra_bench.exe --bridge-transfer --bridge-same-device --gpus 2 --iterations 3 --validation --json docs/benchmarks/2026-12-06-bridge-transfer-amd-same-device.json
vultra_bench.exe --bridge-transfer --bridge-same-device --gpus 1 --iterations 3 --validation --json docs/benchmarks/2026-12-06-bridge-transfer-nvidia-same-device.json
vultra_bench.exe --bridge-transfer --bridge-same-device --gpus 0 --iterations 3 --validation --json docs/benchmarks/2026-12-06-bridge-transfer-rtx3050-same-device.json
```

`OPAQUE_WIN32` external-memory handles are **same-physical-device only**:
`VUID-VkImportMemoryWin32HandleInfoKHR-handle-00659` and
`VUID-VkMemoryAllocateInfo-None-00644` require the exporting and importing
physical-device lists to match, and `vkGetMemoryWin32HandlePropertiesKHR` must
not be called with an opaque handle type (`VUID-...-handleType-00666`). The probe
therefore creates two logical devices on the **same physical GPU**, reuses the
source allocation size/memory type for import
(`VUID-VkMemoryAllocateInfo-allocationSize-01743`), and never attempts a
cross-physical-device import. T-045 evaluated CUDA peer VRAM and found no peer
access on this hardware; T-037 measures host staging and T-040 measures shared
host memory.

The probe exports a 4 MiB buffer as a Win32 NT handle, imports it on the second
logical device, reads it back, and compares it with the source pattern. The
external timing includes a source upload and a destination readback (two 4 MiB
copies), so the MiB/s number is a round-trip probe rate, not a one-way peer
transfer. The CPU baseline reads to host, copies, and writes destination
host-visible memory; it is not a destination GPU transfer.

| GPU | External import | External round trip | CPU baseline | Content | Validation |
|---|---|---:|---:|---|---|
| AMD integrated | success | 3,565 MiB/s (1.122 ms) | 3,552 MiB/s (1.126 ms) | match | enabled, no VUID errors |
| RTX 5060 | success | 6,232 MiB/s (0.642 ms) | 5,228 MiB/s (0.765 ms) | match | enabled, no VUID errors |
| RTX 3050 | success | 2,280 MiB/s (1.755 ms) | 2,886 MiB/s (1.386 ms) | match | enabled, no VUID errors |

All three same-device controls pass. This validates the handle export/import
path and the source allocation metadata reuse. It does **not** validate
cross-device sharing; that is not permitted for `OPAQUE_WIN32`. The CPU-staged
path remains the validated cross-device fallback. The archived reports were
produced by build `2026-12-06T17:49:32Z 7a920eeea260`.

Archived reports:

- `docs/benchmarks/2026-12-06-bridge-transfer-amd-same-device.json`
- `docs/benchmarks/2026-12-06-bridge-transfer-nvidia-same-device.json`
- `docs/benchmarks/2026-12-06-bridge-transfer-rtx3050-same-device.json`

## Host-staged cross-device transfer (T-037)

`OPAQUE_WIN32` cannot be imported across physical devices, so T-037 implements
the vendor-independent fallback instead: source GPU -> host -> destination GPU.
This is a real cross-device transfer with exact content verification, but it is
**not** a peer-to-peer or external-memory transfer. Shared host memory is
implemented in T-040 and D3D12 cross-adapter sharing is measured in T-042;
T-045 evaluated CUDA peer VRAM and found no peer access on this hardware; true
peer VRAM requires a different configuration.

Commands:

```text
vultra_bench.exe --bridge-host --gpus 1,0 --iterations 5 --validation --json docs/benchmarks/2026-12-06-host-bridge-5060-to-3050.json
vultra_bench.exe --bridge-host --gpus 0,1 --iterations 5 --validation --json docs/benchmarks/2026-12-06-host-bridge-3050-to-5060.json
vultra_bench.exe --bridge-host --gpus 1,2 --iterations 5 --validation --json docs/benchmarks/2026-12-06-host-bridge-5060-to-amd.json
vultra_bench.exe --bridge-host --gpus 2,1 --iterations 5 --validation --json docs/benchmarks/2026-12-06-host-bridge-amd-to-5060.json
```

Each run allocates a 4 MiB device-local source buffer, uploads a deterministic
pattern once, performs one uncounted warm-up transfer, then measures five
iterations of:

1. source GPU copy device-local -> host-visible staging;
2. host `memcpy` staging -> host buffer -> destination staging;
3. destination GPU copy host-visible staging -> device-local buffer.

Every GPU copy is submitted and waited synchronously, so the reported total
includes two queue-submit/wait latencies. The final destination buffer is read
back and compared byte-for-byte with the source pattern. `mib_per_s` is
`4 MiB / total median`; the component rates are `4 MiB / component median`.
The setup upload and final verification readback are excluded.

The table below uses the median run of three independent runs per direction.
Component medians are computed independently, so they may not sum exactly to
the total median.

| Direction | Total median | Effective rate | Readback | Host copy | Upload | Content | Validation |
|---|---:|---:|---:|---:|---:|---|---|
| RTX 5060 -> RTX 3050 | 1.643 ms | 2,435 MiB/s | 0.266 ms | 0.479 ms | 0.849 ms | match | enabled, no VUID errors |
| RTX 3050 -> RTX 5060 | 1.509 ms | 2,651 MiB/s | 0.737 ms | 0.477 ms | 0.254 ms | match | enabled, no VUID errors |
| RTX 5060 -> AMD integrated | 1.471 ms | 2,718 MiB/s | 0.269 ms | 0.487 ms | 0.737 ms | match | enabled, no VUID errors |
| AMD integrated -> RTX 5060 | 1.490 ms | 2,684 MiB/s | 0.738 ms | 0.485 ms | 0.274 ms | match | enabled, no VUID errors |

All three runs per direction are archived, so the selection is verifiable:

| Direction | Run 1 | Run 2 | Run 3 | Median run |
|---|---:|---:|---:|---:|
| RTX 5060 -> RTX 3050 | 2,435 MiB/s | 315 MiB/s | 2,649 MiB/s | run 1 |
| RTX 3050 -> RTX 5060 | 2,678 MiB/s | 2,343 MiB/s | 2,651 MiB/s | run 3 |
| RTX 5060 -> AMD integrated | 2,718 MiB/s | 2,734 MiB/s | 2,659 MiB/s | run 1 |
| AMD integrated -> RTX 5060 | 2,498 MiB/s | 2,684 MiB/s | 2,717 MiB/s | run 2 |

The RTX 3050 directions remain unstable: one 5060 -> 3050 run fell to
315 MiB/s (12.68 ms), consistent with the previously observed degraded PCIe
link. The host copy alone is about 0.5 ms for 4 MiB (about 8,000 MiB/s), and the
synchronous submit/wait pair adds latency. These numbers are a conservative
baseline, not a production transfer throughput. Host staging is the validated
cross-device fallback; this probe measures it rather than claiming a
peer-to-peer path.

All archived runs are content-exact with validation enabled. They were produced
by build `2026-12-06T18:35:51Z 67621e5ee8ac`; later commits only changed
launcher report discovery and documentation, not the transfer path.

Archived reports:

- `docs/benchmarks/2026-12-06-host-bridge-5060-to-3050.json` (median run)
- `docs/benchmarks/2026-12-06-host-bridge-3050-to-5060.json` (median run)
- `docs/benchmarks/2026-12-06-host-bridge-5060-to-amd.json` (median run)
- `docs/benchmarks/2026-12-06-host-bridge-amd-to-5060.json` (median run)

Each direction also has `-run1.json`, `-run2.json` and `-run3.json` files
alongside its median report.

## Shared-host-memory cross-device transfer (T-040)

`VK_EXT_external_memory_host` lets both physical devices import the same host
allocation. This removes the CPU `memcpy` and the two separate staging buffers
used by the host-staged path: the source GPU writes directly into shared host
memory and the destination GPU reads directly from it. It is still not
peer-to-peer; both GPUs access host memory over PCIe.

Commands:

```text
vultra_bench.exe --bridge-host-memory --gpus 1,0 --iterations 5 --validation --json docs/benchmarks/2026-12-06-shared-host-memory-5060-to-3050.json
vultra_bench.exe --bridge-host-memory --gpus 0,1 --iterations 5 --validation --json docs/benchmarks/2026-12-06-shared-host-memory-3050-to-5060.json
vultra_bench.exe --bridge-host-memory --gpus 1,2 --iterations 5 --validation --json docs/benchmarks/2026-12-06-shared-host-memory-5060-to-amd.json
vultra_bench.exe --bridge-host-memory --gpus 2,1 --iterations 5 --validation --json docs/benchmarks/2026-12-06-shared-host-memory-amd-to-5060.json
```

The probe requires `VK_EXT_external_memory_host` on both GPUs, importable
host-allocation buffers for transfer usage, and a host-visible coherent memory
type. It allocates a 4 MiB `VirtualAlloc` block aligned to the larger of the two
`minImportedHostPointerAlignment` values (4,096 bytes on this machine), creates
`HOST_ALLOCATION` external buffers on both devices, and imports the same
allocation into both. One uncounted warm-up is followed by five measured
iterations of:

1. source GPU copy device-local -> shared host memory;
2. destination GPU copy shared host memory -> device-local.

Each copy is submitted and waited synchronously. After the warm-up, both shared
host memory and the destination buffer are poisoned; the measured copies must
overwrite the poison before the final comparison. The shared host bytes and the
final destination buffer are both compared byte-for-byte with the source
pattern. `mib_per_s` is `4 MiB / total median`; component rates use the write
and read medians. The 4 MiB synchronous copies are latency-influenced, not a
stable link-bandwidth measurement.

| Direction | Total median | Effective rate | Write | Read | Memory types | Content | Validation |
|---|---:|---:|---:|---:|---|---|---|
| RTX 5060 -> RTX 3050 | 0.997 ms | 4,012 MiB/s | 0.244 ms | 0.753 ms | 3 / 4 | match | enabled, no VUID errors |
| RTX 3050 -> RTX 5060 | 0.987 ms | 4,051 MiB/s | 0.740 ms | 0.233 ms | 4 / 3 | match | enabled, no VUID errors |
| RTX 5060 -> AMD integrated | 0.988 ms | 4,050 MiB/s | 0.254 ms | 0.738 ms | 3 / 3 | match | enabled, no VUID errors |
| AMD integrated -> RTX 5060 | 0.961 ms | 4,164 MiB/s | 0.720 ms | 0.241 ms | 3 / 3 | match | enabled, no VUID errors |

All three runs per direction are archived. The run-by-run rates were:

| Direction | Run 1 | Run 2 | Run 3 | Median run |
|---|---:|---:|---:|---:|
| RTX 5060 -> RTX 3050 | 4,072 MiB/s | 4,012 MiB/s | 2,680 MiB/s | run 2 |
| RTX 3050 -> RTX 5060 | 4,051 MiB/s | 4,050 MiB/s | 4,091 MiB/s | run 1 |
| RTX 5060 -> AMD integrated | 4,101 MiB/s | 4,050 MiB/s | 3,780 MiB/s | run 2 |
| AMD integrated -> RTX 5060 | 6,391 MiB/s | 3,940 MiB/s | 4,164 MiB/s | run 3 |

The 2,680 MiB/s RTX 3050 run is the same intermittent link problem seen in the
other transfer probes; the 6,391 MiB/s AMD -> 5060 run is a high outlier. The
4 MiB working set can be cache- and latency-influenced, so these are effective
probe rates, not steady-state link bandwidth. The shared-host-memory path is
faster than the host-staged path on this machine (about 4,000 vs 2,400-2,720
MiB/s median) because it removes the CPU copy; it is still limited by PCIe and
host-memory access. Do not present it as a peer-to-peer result.

All 16 reports are content-exact with validation enabled. Validation messages
are not archived; the "no VUID errors" statement comes from the run logs and
independent review re-runs. The AMD integrated GPU reports no UUID, so AMD pair
identity is not UUID-verifiable. The reports were produced by build
`2026-12-06T19:17:55Z 651338a0e52d`. The baseline was accepted as experimental
after the T-043 follow-up.

Archived reports:

- `docs/benchmarks/2026-12-06-shared-host-memory-5060-to-3050.json` (median run)
- `docs/benchmarks/2026-12-06-shared-host-memory-3050-to-5060.json` (median run)
- `docs/benchmarks/2026-12-06-shared-host-memory-5060-to-amd.json` (median run)
- `docs/benchmarks/2026-12-06-shared-host-memory-amd-to-5060.json` (median run)

Each direction also has `-run1.json`, `-run2.json` and `-run3.json` files
alongside its median report.

## D3D12 cross-adapter shared-resource probe (T-042)

This is a D3D12-only feasibility probe, not a Vulkan transfer path. Microsoft
documents cross-adapter shared resources as **system-memory-backed**, not peer
VRAM. The probe creates a row-major `Texture2D` (1024x1024 RGBA8, 4 MiB) on the
source adapter with `D3D12_HEAP_FLAG_SHARED | D3D12_HEAP_FLAG_SHARED_CROSS_ADAPTER`
and `D3D12_RESOURCE_FLAG_ALLOW_CROSS_ADAPTER`, shares it with
`CreateSharedHandle`, opens it on the destination adapter with
`OpenSharedHandle`, and copies:

1. source local buffer -> shared texture on the source copy queue;
2. shared texture -> destination local buffer on the destination copy queue.

Both ends are poisoned after an uncounted warm-up, and the poison is read back
and verified before timing. Each measured iteration uses a distinct pattern;
after the timed write/read, both the shared texture and the destination buffer
are read back and compared byte-for-byte with that iteration's pattern. A
silently skipped source write or destination read therefore cannot pass. The
source-buffer refresh, poison verification and per-iteration readbacks are
outside the timed region. The source and destination copies are submitted and
waited synchronously; the reported total includes both submit/wait latencies.
`mib_per_s` is `4 MiB / total median`. The `*_srv_uav` report fields use the
API's name for this bit; a true value also adds RTV support.

`CrossAdapterRowMajorTextureSupported=false` means the device supports
**copy-only** cross-adapter row-major textures; `true` adds SRV/UAV/RTV support.
The probe uses copies only and does not test shader/render views. The bit is
false on all three adapters here, but committed-resource creation,
shared-handle open and copies succeed. Reports record the per-adapter bits,
`feature_cross_adapter` (the AND) and effective `cross_adapter_supported`.
With `--validation`, the D3D12 debug layer is enabled and `debug_errors` must be
zero for success; "debug-clean" in this document means zero errors, not zero
informational messages.

Commands:

```text
vultra_bench.exe --bridge-peer-d3d12 --gpus 1,0 --iterations 5 --validation --json docs/benchmarks/2026-12-06-d3d12-peer-5060-to-3050.json
vultra_bench.exe --bridge-peer-d3d12 --gpus 0,1 --iterations 5 --validation --json docs/benchmarks/2026-12-06-d3d12-peer-3050-to-5060.json
vultra_bench.exe --bridge-peer-d3d12 --gpus 1,2 --iterations 5 --validation --json docs/benchmarks/2026-12-06-d3d12-peer-5060-to-amd.json
vultra_bench.exe --bridge-peer-d3d12 --gpus 2,1 --iterations 5 --validation --json docs/benchmarks/2026-12-06-d3d12-peer-amd-to-5060.json
vultra_bench.exe --bridge-peer-d3d12 --gpus 0,2 --iterations 5 --validation --json docs/benchmarks/2026-12-06-d3d12-peer-3050-to-amd.json
vultra_bench.exe --bridge-peer-d3d12 --gpus 2,0 --iterations 5 --validation --json docs/benchmarks/2026-12-06-d3d12-peer-amd-to-3050.json
```

| Direction | Total median | Effective rate | Write | Read | Content | Debug errors |
|---|---:|---:|---:|---:|---|---:|
| RTX 5060 -> RTX 3050 | 0.983 ms | 4,068 MiB/s | 0.218 ms | 0.752 ms | match | 0 |
| RTX 3050 -> RTX 5060 | 1.074 ms | 3,725 MiB/s | 0.854 ms | 0.224 ms | match | 0 |
| RTX 5060 -> AMD integrated | 1.651 ms | 2,423 MiB/s | 0.222 ms | 1.438 ms | match | 0 |
| AMD integrated -> RTX 5060 | 1.004 ms | 3,986 MiB/s | 0.631 ms | 0.402 ms | match | 0 |
| RTX 3050 -> AMD integrated | 2.591 ms | 1,544 MiB/s | 1.286 ms | 1.304 ms | match | 0 |
| AMD integrated -> RTX 3050 | 1.564 ms | 2,557 MiB/s | 0.806 ms | 0.762 ms | match | 0 |

All three runs per direction are archived:

| Direction | Run 1 | Run 2 | Run 3 | Median run |
|---|---:|---:|---:|---:|
| RTX 5060 -> RTX 3050 | 2,738 MiB/s | 4,194 MiB/s | 4,068 MiB/s | run 3 |
| RTX 3050 -> RTX 5060 | 4,061 MiB/s | 2,723 MiB/s | 3,725 MiB/s | run 3 |
| RTX 5060 -> AMD integrated | 2,604 MiB/s | 2,115 MiB/s | 2,423 MiB/s | run 3 |
| AMD integrated -> RTX 5060 | 3,942 MiB/s | 4,235 MiB/s | 3,986 MiB/s | run 3 |
| RTX 3050 -> AMD integrated | 300 MiB/s | 1,544 MiB/s | 1,545 MiB/s | run 2 |
| AMD integrated -> RTX 3050 | 2,557 MiB/s | 2,524 MiB/s | 2,747 MiB/s | run 1 |

The 300 MiB/s RTX 3050 -> AMD run is the known intermittent RTX 3050 link
problem. The D3D12 path is slower than shared host memory for most directions
(about 1,500-4,100 vs 4,000-4,200 MiB/s median); the distinct per-iteration
patterns prevent cache reuse, so these are more conservative than earlier
same-pattern runs. Both paths are system-memory-backed; neither is peer VRAM.
The 4 MiB working set is still latency-influenced, so these are effective probe
rates, not steady-state link bandwidth.

All 24 reports are content-exact, poison-verified, per-iteration verified and
debug-clean (zero errors) with the D3D12 debug layer enabled. They were produced by build
`2026-12-06T20:32:13Z 73e64fc8c7d4`. The probe was accepted as experimental
after the T-044 follow-up. It is CLI-only for now; launcher integration is
future work.

Archived reports:

- `docs/benchmarks/2026-12-06-d3d12-peer-5060-to-3050.json` (median run)
- `docs/benchmarks/2026-12-06-d3d12-peer-3050-to-5060.json` (median run)
- `docs/benchmarks/2026-12-06-d3d12-peer-5060-to-amd.json` (median run)
- `docs/benchmarks/2026-12-06-d3d12-peer-amd-to-5060.json` (median run)
- `docs/benchmarks/2026-12-06-d3d12-peer-3050-to-amd.json` (median run)
- `docs/benchmarks/2026-12-06-d3d12-peer-amd-to-3050.json` (median run)

Each direction also has `-run1.json`, `-run2.json` and `-run3.json` files.

## D3D11/Vulkan shared Texture2D probe (T-101)

Command:

```powershell
.\build\bin\vultra_bench.exe --bridge-d3d11-texture --gpus 0
```

The probe creates a 1024x1024 D3D11 `Texture2D`
(`DXGI_FORMAT_R8G8B8A8_UNORM`, render-target + shader-resource bind flags,
`SHARED_NTHANDLE` and a keyed mutex), exports an NT shared handle, matches the
Vulkan physical device by LUID, imports the handle with
`VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT` and a dedicated allocation,
clears the image to `(17,34,51,255)` on Vulkan under
`VK_KHR_win32_keyed_mutex`, then reads the same allocation back through D3D11
staging.

All three GPUs matched byte-exactly (`mismatched_pixels=0`):

| GPU | Keyed mutex | Setup ms | Round-trip ms |
|---|---|---|---|
| NVIDIA RTX 5060 | yes | 149.80 | 2.20 |
| NVIDIA RTX 3050 | yes | 138.85 | 3.01 |
| AMD Radeon integrated | yes | 29.56 | 3.08 |

Each run reported `outcome=validated`, `content_match=true`,
`keyed_mutex_used=true`, `external_memory_importable=true`,
`dedicated_only=true` and exit code 0; all used `--validation` with no Vulkan
VUID/error messages. This is a same-adapter probe, not cross-GPU sharing and not
a presentation path. The live renderer still uses CPU readback; integration is
T-103. Archived report:
`docs/benchmarks/2026-12-07-d3d11-vulkan-shared-texture.json`; details in the
matching `.txt`.

## Shared-texture probe hardening (T-104)

Command (repeat per GPU; raw per-run JSON is archived):

```powershell
.\build\bin\vultra_bench.exe --bridge-d3d11-texture --gpus 0 --validation `
  --json docs\benchmarks\2026-12-09-d3d11-texture-share-t104-gpu0.json
```

T-104 makes `VK_KHR_win32_keyed_mutex` an explicit `Device::Create` opt-in
rather than adding it to every external-memory device. The probe requests the
D3D11 debug layer when the Vulkan instance reports validation enabled
(normally `--validation`) and falls back to a normal D3D11 device if
debug-device creation fails (for example, the layer is missing), recording
`d3d11_debug_requested`, `d3d11_debug_enabled` and `d3d11_debug_error`. Before
the Vulkan clear it poisons the shared allocation with a magenta D3D11 clear,
waits for completion, and verifies the poison through a D3D11 staging readback;
this is a verified pre-Vulkan control, not a guarantee that an `UNDEFINED`
transition preserves the bytes.
The image remains in `TRANSFER_DST_OPTIMAL` for the external handoff; D3D11
does not consume Vulkan layouts.

Fresh validation-enabled runs on all three GPUs reported `outcome=validated`,
`success=true`, `poisoned=true`, `poison_verified=true`,
`keyed_mutex_used=true`, `d3d11_debug_enabled=true`, `mismatched_pixels=0` and
exit code 0:

| GPU | Setup ms | Round-trip ms | Debug | Poisoned | Mismatched |
|---|---:|---:|---|---|---:|
| NVIDIA RTX 5060 | 161.49 | 1.92 | enabled | yes | 0 |
| NVIDIA RTX 3050 | 256.98 | 2.83 | enabled | yes | 0 |
| AMD Radeon integrated | 53.64 | 3.11 | enabled | yes | 0 |

Raw per-run evidence:
`docs/benchmarks/2026-12-09-d3d11-texture-share-t104-gpu{0,1,2}.json`
and the matching `.txt`. This remains same-adapter/same-driver interop, not
cross-GPU sharing or zero-copy presentation.

## Peer-VRAM feasibility (T-045)

Command:

```text
vultra_bench.exe --bridge-peer-vram --gpus 1,0 --iterations 5 --json docs/benchmarks/2026-12-06-peer-vram.json
```

The probe loads `nvcuda.dll`, matches CUDA devices to the selected Vulkan GPUs
by UUID, and queries `cuDeviceCanAccessPeer` in both directions. If both
directions report access, it runs a `cuMemcpyPeer` transfer with exact
readback validation. On this machine it reports:

- `nvidia-smi topo -m`: RTX 5060 <-> RTX 3050 traverses a PCIe Host Bridge
  (`PHB`), with no NVLink.
- CUDA `cuDeviceCanAccessPeer`: **0** in both directions.
- Vulkan device groups: separate (`group 1 of 3` and `group 0 of 3`).
- AMD integrated: no matching CUDA device, so no CUDA peer path exists for
  cross-vendor pairs.

Because CUDA reports no peer access, no `cuMemcpyPeer` transfer is executed and
no peer-VRAM bandwidth/latency or content validation is possible. The archived
report is `outcome=unsupported`, `attempted=false`,
`source_can_access_peer=false`, `destination_can_access_peer=false`. The probe
contains the `cuMemcpyPeer` validation path for hardware where peer access is
available, but that path is **untested on this machine**.

This is a hardware/driver capability result, not a performance failure. D3D12
cross-adapter sharing (T-042) is system-memory-backed and does not fill this
gap; host staging and shared host memory remain the measured transfer paths.
True peer VRAM remains unimplemented because the available GPUs do not expose a
supported peer path.

Archived report: `docs/benchmarks/2026-12-06-peer-vram.json` (build
`2026-12-06T21:10:21Z 9a72af0fc4a2`).

## Translation capability probe (T-047)

This is a read-only availability check, not a translation benchmark.

| API | DLL version | Entry point | Result |
|---|---|---|---|
| D3D11 | 10.0.26100.9818 | `D3D11CreateDevice` | available |
| DXGI | 10.0.26100.9818 | `CreateDXGIFactory1` | available |
| D3D12 | 10.0.26100.9818 | `D3D12CreateDevice` | available |
| OpenGL | 10.0.26100.9818 | `wglCreateContext`, `wglGetProcAddress` | available |

Report: `docs/benchmarks/2026-12-06-translation-probe.json` (schema 2), pinned
to build `2026-12-06T21:34:35Z e7067c440f01`; later commits do not change the
probe. The report records both the human-readable string `FileVersion` and the
fixed `VS_FIXEDFILEINFO` version; the table shows the string version without
the Windows build suffix. `all_available` covers DLL load availability only;
inspect each `entry_points[].available` for export resolution. The probe loads
the DLLs and resolves exports in its own process; it does not hook, inject,
replace a DLL, create a graphics device, enumerate DXGI adapters or query
feature levels. No translation or game performance is measured.

## D3D11 pass-through proxy probe (T-048)

This is a correctness/feasibility check, not a performance benchmark.

| Path | Module | HRESULT | Requested driver | Feature level | Device/context |
|---|---|---|---|---|---|
| Direct System32 | `C:\Windows\System32\d3d11.dll` | `0x00000000` | hardware | 11_1 | created/created |
| Temporary proxy as `d3d11.dll` | `%TEMP%\vul*.tmp\d3d11.dll` | `0x00000000` | hardware | 11_1 | created/created |

The proxy reported the actual `C:\Windows\System32\d3d11.dll` path, the direct
and proxy export addresses differ, and cleanup was checked (`cleanup_ok=true`).
No swapchain, rendering or shader translation is exercised. Report:
`docs/benchmarks/2026-12-06-translation-passthrough.json` (schema 2), build
`2026-12-06T22:14:50Z 580e40c4e966`.

## Windowed D3D11 pass-through probe (T-050)

This is a correctness/feasibility check, not a performance benchmark.

| Path | Swapchain | Clear/readback | Readback HRESULT | Present | Checksum |
|---|---|---|---|---|---|
| Direct System32 | 256x256 BGRA8, discard | ok | `0x00000000` | `0x00000000` | `0x3e909f32e8ba2325` |
| Temporary proxy as `d3d11.dll` | 256x256 BGRA8, discard | ok | `0x00000000` | `0x00000000` | `0x3e909f32e8ba2325` |

Both paths used a hardware device at feature level 11_1. The probe shows a
fixed-size window, clears the backbuffer to a fixed color, copies it to a
staging texture, verifies the pixels within one UNORM step, and presents once.
`Present` must return `S_OK`; cleanup is checked (`cleanup_ok=true`). It is
pass-through only; no shader or scene is rendered. Report:
`docs/benchmarks/2026-12-06-translation-present.json` (schema 2), build
`2026-12-06T22:14:50Z 580e40c4e966`.

## DXGI adapter enumeration (T-051)

Read-only DXGI enumeration; no D3D device or swapchain is created.

| Index | Description | Vendor | Device | LUID | Dedicated VRAM | Flags |
|---|---|---|---|---|---|---|
| 0 | NVIDIA GeForce RTX 3050 | 0x10DE | 0x2507 | 00000000000145B2 | 8,431,599,616 | hardware |
| 1 | NVIDIA GeForce RTX 5060 | 0x10DE | 0x2D05 | 0000000000010E44 | 8,278,507,520 | hardware |
| 2 | AMD Radeon(TM) Graphics | 0x1002 | 0x164E | 000000000371C309 | 509,378,560 | hardware |
| 3 | Microsoft Basic Render Driver | 0x1414 | 0x008C | 0000000000014572 | 0 | software |

Report: `docs/benchmarks/2026-12-06-translation-adapters.json`, build
`2026-12-06T22:14:50Z 580e40c4e966`.

## Opt-in feature-level probe (T-052)

This is a capability check, not a performance benchmark. It deliberately
creates devices/contexts; it does not render or create a swapchain.

| API | Result | Detail |
|---|---|---|
| D3D11 | hardware device created | feature level 11_1, HRESULT `0x00000000` |
| D3D12 | device created | maximum feature level 12_2, HRESULT `0x00000000` |
| OpenGL | context created | 4.6.0 NVIDIA 621.47, renderer `NVIDIA GeForce RTX 5060/PCIe/SSE2`, vendor `NVIDIA Corporation` |

All devices/contexts were released and cleanup was checked. Report:
`docs/benchmarks/2026-12-06-translation-features.json`, build
`2026-12-06T22:35:31Z 052082eac31a`.

## Distributed presentation (T-011)

One synchronous frame: distributed render -> host composition -> Vulkan
swapchain upload/blit -> readback comparison -> present.

| Field | Result |
|---|---|
| Render status | `validated`, 0 mismatched pixels |
| Presentation GPU | NVIDIA GeForce RTX 5060 |
| Swapchain | 1280x720, `B8G8R8A8_UNORM`, mailbox |
| Composed checksum | `0xae542574869c8605` |
| Render checksum match | true |
| Uploaded/readback checksum | `0xba9f241f6eb0d159` (BGRA upload; exact match) |
| Acquire / present | `VK_SUCCESS` / `VK_SUCCESS` |
| Validation | enabled, no VUID/validation errors |
| Fallback | not used for the distributed run; `--gpus 1` fallback report archived separately |

The readback checksum differs from the composed checksum because the composed
RGBA bytes are swizzled to BGRA for the chosen swapchain format; the readback is
converted back to RGBA and compared to the composed source, and
`composed_checksum_match=true`. The archived 1280x720 run had validation enabled
and completed with no validation errors. Report:
`docs/benchmarks/2026-12-06-present-distributed.json`, build
`2026-12-06T23:05:34Z bfc6482fa4c0` (validation enabled).

Forced fallback: `--present-distributed --gpus 1 --width 320 --height 180
--validation` records `distributed_status=distributed-skipped`,
`fallback_used=true`, `fallback_status=single-gpu-only`, presents the
single-GPU frame, and validates the readback. Report:
`docs/benchmarks/2026-12-06-present-distributed-fallback.json`, same build.

## Continuous presentation loop (T-060)

Persistent Win32 Vulkan swapchain, deterministic animated base frame, target
30 fps, 60 frames, explicit swapchain recreation every 20 frames, validation
enabled.

| Field | Result |
|---|---|
| Frames | 60/60 presented, 60 validated |
| Readback mismatches | 0 |
| Recreations | 2 explicit |
| Resized frames | 0 |
| Target / actual FPS | 30 / 27.0 |
| Paced avg / p95 | 32.1 ms / 34.2 ms |
| Work avg / p95 | 2.5 ms / 2.7 ms |
| Validation | enabled, no VUID/errors |

The base frame is the validated distributed render (or the single-GPU fallback
when distributed validation fails). Work time covers upload/blit/readback/submit;
the paced period includes the target-FPS sleep. Report:
`docs/benchmarks/2026-12-06-present-loop.json`, build
`2026-12-06T23:44:40Z 307efd1476aa` (validation enabled).

60 fps sample at 640x360: 60/60 frames, 60 validated, 0 mismatches, 52.5 fps,
paced avg/p95 19.0/29.3 ms, work avg/p95 6.3/29.3 ms. This is a single sample;
run-to-run variance is about 52-60 fps, driven by scheduling and occasional
readback spikes rather than average work. Report:
`docs/benchmarks/2026-12-06-present-loop-60fps.json`, same build.

Forced fallback (`--gpus 1`, 320x180, 10 frames): `fallback_used=true`,
`distributed_validated=false`, 10/10 presented and validated. Report:
`docs/benchmarks/2026-12-06-present-loop-fallback.json`, same build.

Scripted resize (`640x360`, resize to `800x500` at frame 20, back at frame 40):
60/60 presented, 40 validated, 20 unvalidated while resized, 2 resize events and
2 recreations; the loop reports `loop-incomplete` and exits 3 as designed.
Report: `docs/benchmarks/2026-12-06-present-loop-resize.json`, same build.

## Shader-driven D3D11 pass-through sample (T-063)

Command: `vultra_bench.exe --translation-sample`

This is a correctness probe, not a performance benchmark. HLSL is compiled at
runtime with `D3DCompile`; a fullscreen triangle is drawn with a vertex/pixel
pipeline into a 256x256 `B8G8R8A8_UNORM` swapchain; the backbuffer is copied to
a staging texture, mapped and compared channel-wise against the expected color
(within one UNORM step, tolerance 1); one frame is presented and must return
`S_OK` (`DXGI_STATUS_OCCLUDED` is reported but not accepted). Shader Model 5.0
requires feature level 11_0+, so the probe requests 11_1/11_0 and falls back to
WARP if hardware creation fails. The same sample runs through System32
`d3d11.dll` and through the staged `vultra_d3d11_proxy.dll`; the comparison
requires equal driver types.

| Field | Direct | Proxy |
|---|---|---|
| Feature level | 11_1 hardware | 11_1 hardware |
| VS / PS compile | `0x00000000` / `0x00000000` | `0x00000000` / `0x00000000` |
| Pipeline / draw | created / issued | created / issued |
| Readback / pixels | ok / match | ok / match |
| Present | `S_OK`, not occluded | `S_OK`, not occluded |
| Max channel delta | 1 | 1 |
| Checksum | `0x3e909f32e8ba2325` | `0x3e909f32e8ba2325` |

Entry points differ and the proxy reports System32 as its real DLL. Report:
`docs/benchmarks/2026-12-06-translation-sample.json`, build
`2026-12-07T00:08:21Z 1affa641c651`.

## D3D11 swapchain interception (T-065)

Command: `vultra_bench.exe --translation-swapchain`

This is a correctness probe, not a performance benchmark. The proxy wraps the
`IDXGISwapChain` returned by `D3D11CreateDeviceAndSwapChain`; the probe runs the
same sequence through System32 and the proxy:

1. create a 256x256 window, D3D11 device and swapchain;
2. compile HLSL, create the pipeline, draw and present three frames, reading
   back the first frame within one UNORM step;
3. release the backbuffer references, resize the window and swapchain to
   320x240, reacquire the backbuffer and create a new RTV;
4. draw and present two more frames, reading back the first resized frame;
5. query the proxy counters and `GetLastPresentCount`.

| Field | Direct | Proxy |
|---|---|---|
| Feature level / driver | 11_1 hardware | 11_1 hardware |
| Frames presented | 5 | 5 |
| `GetLastPresentCount` | 5 | 5 |
| Window/swapchain resize to 320x240 | ok | ok |
| First-frame checksum | `0x3e909f32e8ba2325` | `0x3e909f32e8ba2325` |
| Resized-frame checksum | `0x428a84fa4e044325` | `0x428a84fa4e044325` |
| Max channel delta | 1 / 1 | 1 / 1 |
| Interception counters | n/a | 1 swapchain, 5 presents (`present_s_ok=5`, `present_ok=5`), 1 resize |

Entry points differ, the proxy reports System32 as its real DLL, and the
counters match exactly. Report:
`docs/benchmarks/2026-12-07-translation-swapchain.json`, build
`2026-12-07T00:59:44Z b67898746563` (stats v2). Only the D3D11 creation entry
point is wrapped; newer interfaces (`IDXGISwapChain2`/3/4) and `dxgi.dll`
factory swapchains bypass the wrapper entirely (K-039).

## D3D11 Present1 interception (T-067)

Command: `vultra_bench.exe --translation-present1`

Same sequence as the swapchain probe, but presentation goes through
`IDXGISwapChain1::Present1` with zeroed `DXGI_PRESENT_PARAMETERS` (no dirty
rects, no scroll rect). The wrapper implements `IDXGISwapChain1`, so the probe
reaches the counted path; `present_calls` must remain 0 and `present1_*` must
match the five presents.

| Field | Direct | Proxy |
|---|---|---|
| Feature level / driver | 11_1 hardware | 11_1 hardware |
| Frames presented via `Present1` | 5 | 5 |
| `GetLastPresentCount` | 5 | 5 |
| Window/swapchain resize to 320x240 | ok | ok |
| First-frame checksum | `0x3e909f32e8ba2325` | `0x3e909f32e8ba2325` |
| Resized-frame checksum | `0x428a84fa4e044325` | `0x428a84fa4e044325` |
| Max channel delta | 1 / 1 | 1 / 1 |
| Interception counters | n/a | `present_calls=0`, `present1_calls=5`, `present1_s_ok=5`, 1 resize |

Report: `docs/benchmarks/2026-12-07-translation-present1.json`, build
`2026-12-07T00:59:44Z b67898746563` (stats v2). Only the D3D11-created swapchain
and its `IDXGISwapChain1` interface are wrapped; `IDXGISwapChain2`/3/4 and
`dxgi.dll` factory swapchains bypass the counters (K-039).

## DXGI factory interception (T-069)

Command: `vultra_bench.exe --translation-dxgi-factory`

The probe creates a D3D11 device without a swapchain, loads either System32
`dxgi.dll` or the staged `vultra_dxgi_proxy.dll` as `dxgi.dll`, obtains an
`IDXGIFactory2` with `CreateDXGIFactory2`, and creates a 256x256
`B8G8R8A8_UNORM` flip-discard swapchain with `CreateSwapChainForHwnd`. It then
runs the same three-frame/one-resize/two-frame sequence with `Present1` and
reads back the first and resized frames within one UNORM step.

| Field | Direct | Proxy |
|---|---|---|
| D3D11 device | 11_1 hardware | 11_1 hardware |
| Factory / swapchain | created | created and wrapped |
| Legacy `CreateDXGIFactory` (`EnumAdapters1`, `IsCurrent`) | ok | ok |
| Frames presented via `Present1` | 5 | 5 |
| `GetLastPresentCount` | 5 | 5 |
| Window/swapchain resize to 320x240 | ok | ok |
| First-frame checksum | `0x3e909f32e8ba2325` | `0x3e909f32e8ba2325` |
| Resized-frame checksum | `0x428a84fa4e044325` | `0x428a84fa4e044325` |
| Max channel delta | 1 / 1 | 1 / 1 |
| Interception counters | n/a | 1 swapchain, `present1_calls=5`, `present1_s_ok=5`, 1 resize |

Report: `docs/benchmarks/2026-12-07-translation-dxgi-factory.json`, build
`2026-12-07T01:33:25Z e39206cd91d8`. The staged proxy exports only the
factory/debug entry points, is never installed system-wide, and
`IDXGIFactory3`+ bypass the wrapper (K-040).

## Standalone app capture (T-071)

Command: `vultra_bench.exe --translation-app-capture`

The harness copies `vultra_d3d11_app.exe` into two temporary directories: one
with only the app, one with the app plus `vultra_d3d11_proxy.dll` staged as
`d3d11.dll` and `vultra_dxgi_proxy.dll` staged as `dxgi.dll`. It runs both
copies. The proxy copy captures the current backbuffer checksum at each
`Present1` into a file; the harness validates count, extent, format and
checksum. The app uses standard D3D11/DXGI/Win32 APIs and loads
`d3dcompiler_47.dll` by name for capture; it contains no Vultra code.

| Field | Direct | Proxy |
|---|---|---|
| Exit code | 0 | 0 |
| Captured frames | n/a | 5 |
| Extent / format | 256x256 BGRA8 | 256x256 BGRA8 |
| First / last checksum | n/a | `0x3e909f32e8ba2325` |
| Capture errors | n/a | `capture_errors=0` |
| Cleanup | ok | ok |

Report: `docs/benchmarks/2026-12-07-translation-app-capture.json`, build
`2026-12-07T15:47:51Z a921156884c0`. Capture adds staging readback and file I/O
per `Present1`, so this is a correctness probe, not a performance measurement
(K-041).

## Real-game capture (T-073)

Command:

```
vultra_bench.exe --translation-game-capture `
  --game-exe "D:\SteamLibrary\steamapps\common\REPO\REPO.exe" `
  --game-args "-force-d3d11 -screen-fullscreen 0 -screen-width 1280 -screen-height 720"
```

The harness stages `vultra_d3d11_proxy.dll` as `d3d11.dll` and
`vultra_dxgi_proxy.dll` as `dxgi.dll` in the game directory, launches the
unmodified R.E.P.O. executable, waits for captured frames, terminates the game
and removes both proxies. Validation is structural: at least 10 frames,
consistent extent/format, at least two distinct checksums and no capture
errors.

| Field | Value |
|---|---|
| Game | R.E.P.O. (`REPO.exe`, Steam app 3241660) |
| Launch arguments | `-force-d3d11 -screen-fullscreen 0 -screen-width 1280 -screen-height 720` |
| Captured frames | 39 |
| Distinct checksums | 39 |
| Extent / format | 1280x720, `DXGI_FORMAT_R8G8B8A8_UNORM` (28) |
| First / last checksum | `0x26553d972f7c1775` / `0xe8c0994273a2322c` |
| Capture errors | 0 |
| Proxies staged / removed | yes / yes |
| Game termination | terminated by harness after capture |

Report: `docs/benchmarks/2026-12-07-translation-game-capture-repo.json`, build
`2026-12-07T02:58:05Z 1bcc7cf45725`. The child runs in a kill-on-close Job
Object and is force-terminated after capture (unsaved progress can be lost);
stale proxies from an interrupted run are removed on the next run only when
they byte-match the current proxy binaries. This is a structural capture
probe, not a reference-image comparison or a game compatibility result
(K-042). No DRM or anti-cheat bypass was attempted.

## Shader extraction / translated SPIR-V render (T-075/T-077)

Command: `vultra_bench.exe --translation-shader`

The standalone app runs through staged `d3d11.dll`/`dxgi.dll`/
`d3dcompiler_47.dll` proxies. The compiler proxy captures the HLSL source and
DXBC blob for each `D3DCompile` call. The probe compiles the captured HLSL to
SPIR-V with dxc, validates both modules with spirv-val, creates a Vulkan
graphics pipeline, renders a 256x256 constant-color triangle offscreen and
compares the Vulkan RGBA readback channel-wise against the raw D3D11 BGRA
reference frame captured by the proxy. The two checksums below cover different
channel orders and are not directly comparable; `max_delta` is the comparison
result.

| Field | Value |
|---|---|
| Captured shaders | 2 (VS + PS) |
| VS / PS DXBC bytes | 512 / 660 |
| VS / PS SPIR-V bytes | 448 / 540 |
| dxc | found |
| spirv-val | found, Vulkan 1.0 target, passed |
| Vulkan validation | requested/enabled, clean |
| Vulkan pipeline | created |
| D3D11 reference checksum | `0x3e909f32e8ba2325` |
| Vulkan rendered checksum | `0x0cdfd7858b7a2325` |
| Pixel comparison | match, `max_delta=0` |

Report: `docs/benchmarks/2026-12-07-translation-shader.json`, build
`2026-12-07T15:47:51Z a921156884c0` (validation enabled). This is a prototype
for one VS/PS pair and one offscreen scene, not game shader translation or an
in-process replacement render path (K-043). `--translation-shader` does not
open the Vulkan presenter window, but the standalone app it captures still
creates and shows its own D3D11 window.

## Real-game shader extraction (T-079/T-083)

Command (one line; the PowerShell line continuation is omitted):

```powershell
vultra_bench.exe --translation-game-shaders --game-exe <game.exe> --game-args "<args>" --json <path>
```

The staged `d3d11.dll` proxy wraps the game's `ID3D11Device`; successful
`CreateVertexShader`/`CreatePixelShader`/... calls are written as DXBC when
`VULTRA_DXBC_CAPTURE_DIR` is set, then forwarded unchanged. The harness parses
the manifest, verifies every entry against the actual file size and recomputed
FNV-1a hash, removes the capture directory and staged proxies, and sweeps
same-directory processes created after launch so a Steam/launcher relaunch
cannot outlive the run. `shader_bytes` is the sum over creation calls;
`distinct_shader_bytes` counts each distinct blob once. `frame_capture_ok` is
reported separately; shader mode succeeds on a validated inventory even when
the game renders a static loading screen or does not present through the
wrapped swapchain.

Eight games produced validated inventories:

| Game | Engine | Calls | Distinct | Call bytes | Unique bytes | Inventory checksum | Frame capture |
|---|---|---|---|---|---|---|---|
| R.E.P.O. | Unity | 110 | 77 | 164108 | 135496 | `0x8ac3bf566e8afe07` | yes (16 frames) |
| 20 Minutes Till Dawn | Unity | 12 | 12 | 7868 | 7868 | `0xed6d27dab27a8f83` | yes (20) |
| ENA: Dream BBQ | Unity | 12 | 12 | 6840 | 6840 | `0x1f7404b769a9aaa2` | yes (38) |
| Schedule I | Unity IL2CPP | 8 | 8 | 4624 | 4624 | `0x4e8150f34fd6be20` | yes (16) |
| Subnautica | Unity | 8 | 8 | 5624 | 5624 | `0xa75363c8c824063c` | no (static, 38) |
| Subnautica: Below Zero | Unity | 6 | 6 | 4540 | 4540 | `0xe8e85524d87ec6a0` | no (static, 10) |
| DELTARUNE | GameMaker | 8 | 6 | 18088 | 14824 | `0x1e65de9cbea3e26b` | no (0 frames) |
| Aperture Desk Job | Source 2 | 6 | 6 | 7552 | 7552 | `0x6cc0755b20ace094` | no (capture error, 0) |

All eight: `success=true`, `outcome=game-shaders-extracted`,
`shader_inventory_complete=true`, `invalid_shader_entries=0`, `cleanup_ok=true`.
“Complete” means every captured manifest entry was validated; the capture loop
normally stops at the 10-frame threshold (`capture_end_reason=frame-threshold`),
so the inventory is scoped to that capture window and is not claimed to be every
shader the game can create. Reports use the prefix
`docs/benchmarks/2026-12-07-translation-game-shaders-<slug>.json`.

Direct launch failed for four additional titles (archived as
`*-blocked.json`; no shader inventory, no compatibility claim):

| Game | Exit code | Result |
|---|---|---|
| Fallout 4 | 53 | no frames/shaders; direct launch refused, likely Steam DRM |
| Dying Light | 53 | no frames/shaders; direct launch refused, likely Steam DRM |
| Generation Zero | 1 | no frames/shaders; ran without capture and was force-terminated after timeout |
| Turbo Overkill | `0xC0000005` | crashed with the staged proxies; no inventory |

This is extraction evidence only: no game DXBC was decompiled, translated to
SPIR-V, or rendered through Vulkan (K-044).

## Real-game pixel-shader translation (T-086)

Command:

```powershell
vultra_bench.exe --translation-game-shader --game-ps-dxbc <captured_ps.dxbc> --validation
```

Provenance: a staged `d3d11.dll`/`dxgi.dll` proxy captured 16 DXBC blobs from
20 Minutes Till Dawn (Unity, D3D11) while the game ran unmodified. The selected
pixel shader is `shader_3_ps.dxbc` (`ps_4_0`, 244 bytes,
`0x391092b7a0b9817f`); its assembly is a single pass-through
(`mov o0.xyzw, v1.xyzw`). The captured DXBC is kept outside the repository and
is not embedded or redistributed. Reprocessing requires recapturing it with the
opt-in proxy: copy `vultra_d3d11_proxy.dll` as `d3d11.dll` and
`vultra_dxgi_proxy.dll` as `dxgi.dll` beside `MinutesTillDawn.exe`, set
`VULTRA_DXBC_CAPTURE_DIR` to an empty directory, run the game with
`-screen-fullscreen 0 -screen-width 1280 -screen-height 720` for about ten
seconds, stop it, remove both proxy DLLs and pick the `shader_3_ps.dxbc` entry
with hash `0x391092b7a0b9817f`.

The D3D11 reference app loads the captured DXBC pixel shader and draws a
256x256 fullscreen triangle with a harness vertex shader that emits a constant
color. The Vulkan path uses the hand-written `game_passthrough.vert/.frag`
translation (the pixel stage is a direct `v_color` pass-through) and the same
triangle. The D3D11 BGRA reference is compared channel-wise to the Vulkan RGBA
readback.

| Field | Value |
|---|---|
| Outcome | `game-shader-translated` |
| Captured PS | 20 Minutes Till Dawn `shader_3_ps.dxbc` |
| PS bytes / hash | 244 / `0x391092b7a0b9817f` |
| Translated VS/PS SPIR-V hashes | `0xb0a0d934d4d77ee5` / `0x4879c39683ce66e0` |
| D3D11 adapter / feature level | NVIDIA GeForce RTX 5060 / `0xB100` |
| Vulkan GPU / format | NVIDIA GeForce RTX 5060 / `R8G8B8A8_UNORM` |
| D3D11 reference checksum | `0x7e74e026bf3a2325` |
| Vulkan rendered checksum | `0xca838611e1922325` |
| Pixel comparison | match, `max_delta=0` |
| Vulkan validation | requested/enabled, clean |

The reference/game color is deliberately 0.1/0.2/0.3 rather than the synthetic
app's 0.25/0.5/0.75, so the standalone synthetic app capture is not being
reused. The captured-PS selection is verified by code inspection and a negative
control: a red-output `ps_4_0` produced reference `0x4b04d96d514c2325`, rendered
`0xca838611e1922325`, `max_delta=230`, exit 3 (archived as
`docs/benchmarks/2026-12-07-translation-game-shader-negative-control.json`).
The adapter/feature/GPU/format/SPIR-V hashes are diagnostic identity fields;
success is gated on the reference, pipeline, render and per-pixel comparison,
not on those strings.
Report: `docs/benchmarks/2026-12-07-translation-game-shader.json`, build
`2026-12-07T16:49:36Z afbc17078bc7`. Scope: one real pixel shader, one
fullscreen triangle, synthetic vertex shader, no game draw replaced and no game
frame rendered (K-046).

## Real-game VS+PS translation (T-088)

Command:

```powershell
vultra_bench.exe --translation-game-shader --game-vs-dxbc <captured_vs.dxbc> --game-ps-dxbc <captured_ps.dxbc> --validation
```

The captured pair is 20 Minutes Till Dawn `shader_2_vs.dxbc` (`vs_4_0`,
636 bytes, `0x9a2a922d7dd90590`, POSITION+COLOR, CB0[4] and CB1[21]) and
`shader_3_ps.dxbc` (`ps_4_0`, 244 bytes, `0x391092b7a0b9817f`, pass-through).
The D3D11 reference app loads both DXBC files unchanged, builds POSITION+COLOR
vertices and identity CB0/CB1 constant buffers, and draws the fullscreen
triangle. Vulkan uses the hand-written `game_matrix.vert` and
`game_passthrough.frag`, a 400-byte identity matrix UBO and the same vertices.
The captured DXBC is kept outside the repository.

| Field | Value |
|---|---|
| Outcome | `game-shader-translated` |
| Captured VS | 636 bytes / `0x9a2a922d7dd90590` |
| Captured PS | 244 bytes / `0x391092b7a0b9817f` |
| Translated VS/PS SPIR-V | `0x4bd07d52d2131cab` / `0x4879c39683ce66e0` |
| D3D11 reference checksum | `0x7e74e026bf3a2325` |
| Vulkan rendered checksum | `0xca838611e1922325` |
| Pixel comparison | match, `max_delta=0` |
| Vulkan validation | requested/enabled, clean |

The two checksums are over different channel orders: the D3D11 reference hashes
raw BGRA bytes and the Vulkan readback hashes RGBA bytes, so equal pixels still
produce different hashes; `max_delta` is the actual comparison. A negative VS
control (same PS, a valid VS that halves the triangle) produced reference
`0xd6bc8e2e1de61525`, rendered `0xca838611e1922325`, `max_delta=76`, exit 3,
proving the reference responds to the supplied VS bytes. The synthetic control
sources are `tests/shaders/game_vs_negative.hlsl` / `game_ps_red.hlsl`.
Reports:
`docs/benchmarks/2026-12-07-translation-game-shader-vs-ps.json` and
`docs/benchmarks/2026-12-07-translation-game-shader-vs-negative-control.json`,
build `2026-12-07T17:28:32Z c645f860833a`. Scope: one real VS/PS pair with
identity matrices and a synthetic draw; no resources, pipeline state or game
draw (K-046).

## Real external DXBC backend compile (T-130)

This is a correctness/compile probe, not a performance benchmark. The checked
`vultra_dxbc_spirv` wrapper was run against the same captured 20MTD pair with
the MIT `doitsujin/dxbc-spirv` `dxbc_compiler.exe` (commit `2ecf5bc`) supplied
through `VULTRA_DXBC_SPIRV_BACKEND`. The backend was built from source in a
temporary tree; its binary is not committed and this is not the ADR-059 primary
`vkd3d-compiler` (which remains unavailable).

```powershell
$env:VULTRA_DXBC_SPIRV_BACKEND = "<temp>\dxbc-spirv-src\build\tools\dxbc_compiler.exe"
vultra_dxbc_spirv.exe --input <shader_2_vs.dxbc> --profile vs_5_0 `
  --output <vs.spv> --json <vs.json>
vultra_dxbc_spirv.exe --input <shader_3_ps.dxbc> --profile ps_5_0 `
  --output <ps.spv> --json <ps.json>
```

| Stage | Input bytes / FNV-1a | Outcome | Output bytes / FNV-1a | Backend time | `spirv-val` Vulkan 1.3 |
|---|---|---|---|---|---|
| VS | 636 / `0x9a2a922d7dd90590` | `translated` | 4,388 / `0xa8cde844ddce139b` | 18.2287 ms | exit 0, clean |
| PS | 244 / `0x391092b7a0b9817f` | `translated` | 852 / `0xd6cb7af2f74b58e2` | 18.4272 ms | exit 0, clean |

Both wrapper JSON reports have `success=true` and empty backend stdout/stderr.
A VS rerun reproduced the 4,388-byte count and `0xa8cde844ddce139b` checksum. The
modules are SPIR-V 1.6 and declare `PhysicalStorageBufferAddresses`,
`VulkanMemoryModel`, `RoundingModeRTE` and `DenormFlushToZero`. At T-130 time
Vultra's device creation enabled only base features; T-131 adds an opt-in
Vulkan 1.3 path and replays these modules (below). Evidence:
`docs/benchmarks/2026-12-09-t130-real-dxbc-backend/`.

## External-backend DXBC replay (T-131)

This is the pixel-equality counterpart to T-130. The same MIT `dxbc-spirv`
build translates the real captured 20MTD VS/PS pair; `--game-shader-backend`
selects the external wrapper instead of the embedded hand-written GLSL. The
D3D11 reference app loads the captured DXBC unchanged. The probe uses an opt-in
Vulkan 1.3 instance/device so the backend's SPIR-V 1.6 is accepted, enables
`bufferDeviceAddress`/`vulkanMemoryModel`, and binds cb0/cb1 separately.

```powershell
$env:VULTRA_DXBC_SPIRV_BACKEND = "<temp>\dxbc-spirv-src\build\tools\dxbc_compiler.exe"
vultra_bench.exe --translation-game-shader --game-shader-backend `
  --game-vs-dxbc <shader_2_vs.dxbc> --game-ps-dxbc <shader_3_ps.dxbc> `
  --validation --json <report.json>
```

| Field | Value |
|---|---|
| Outcome | `game-shader-translated` |
| Pipeline / render / comparison | true / true / true |
| Pixel comparison | exact, `max_delta=0`, `pixels_match=true` |
| D3D11 reference checksum | `0x7e74e026bf3a2325` |
| Vulkan rendered checksum | `0xca838611e1922325` |
| Validation | requested/enabled/clean, `validation_error_count=0` |
| Denorm fix-up | `denorm_flush_fallback=true` |
| D3D11 adapter / feature level | NVIDIA GeForce RTX 5060 / `0xB100` |
| Inputs | VS 636 B / `0x9a2a922d7dd90590`; PS 244 B / `0x391092b7a0b9817f` |
| Backend SPIR-V | VS 4,388 B / `0xa8cde844ddce139b`; PS 852 B / `0xd6cb7af2f74b58e2` |

NVIDIA does not advertise `shaderDenormFlushToZeroFloat32` (or the preserve
mode), so Vultra removes the unsupported 32-bit `DenormFlushToZero` execution
mode/capability and reports the rewrite. The scene has no denormal inputs and
matches exactly, but this is **not** an exact float-control translation for
arbitrary shaders. `vkd3d-compiler` remains unavailable; this is the secondary
backend, one synthetic harness triangle, not a game draw or in-game
replacement. Report: `docs/benchmarks/2026-12-09-t131-external-dxbc-replay/`
(`replay.json`, `run-log.txt`). 134 tests; CTest 3/3. `--game-shader-backend`
currently assumes dxbc-spirv's `main` entry points and cb0/cb1 bindings;
`vkd3d-compiler` remains unavailable and untested.

## External-backend real draw replay (T-132)

This is the full-draw counterpart to T-131. The captured 20MTD draw 1 and its
shader inventory are replayed with the external `dxbc-spirv` backend:

```powershell
$env:VULTRA_DXBC_SPIRV_BACKEND = "<temp>\dxbc-spirv-src\build\tools\dxbc_compiler.exe"
vultra_bench.exe --translation-draw-replay `
  --draw-capture-dir <draw-capture> `
  --draw-replay-external-backend `
  --draw-replay-shader-dir <shader-inventory> `
  --validation --json <report.json>
```

The replay matches the captured VS/PS hashes in the inventory, translates both
DXBC files, remaps the PS sampler/image descriptors from set 0 to set 1, and
binds the declared 48/64/336-byte VS views at set 0 (the captured files are
48/176/368 bytes). The external path uses the
opt-in Vulkan 1.3 memory-model/device-address features and the reported 32-bit
denorm fix-up.

| Field | Value |
|---|---|
| Outcome | `game-draw-replayed` |
| Draw | `DrawIndexed`, 6 indices, 1920x1080 RGBA8 |
| Pixel comparison | exact, `max_delta=0`, `mismatched_pixels=0` |
| Captured RTV changed | true |
| D3D11 reference checksum | `0xd3bee66eb0f86325` |
| Vulkan rendered checksum | `0xd3bee66eb0f86325` |
| Validation | requested/enabled/clean, `validation_error_count=0` |
| Denorm fix-up | `denorm_flush_fallback=true` |
| VS DXBC / SPIR-V | 784 B / `0x6ac4a20eccdabf3f`; 5,184 B / `0xeec32ca0b3d9fbba` |
| PS DXBC / SPIR-V | 396 B / `0x376df559ebf1cde2`; 1,672 B / `0x0d00356f4fea7583` |

This is one real game draw from one title, not a full frame, a multi-pass scene
or general compatibility. The secondary `dxbc-spirv` backend is used;
`vkd3d-compiler` remains unavailable. The denorm fix-up is a compatibility
path, not exact float-control semantics. Report:
`docs/benchmarks/2026-12-09-t132-external-draw-replay/`. 136 tests; CTest 3/3.

## Live in-process external-shader replacement (T-133)

The live in-process DLL can now use the external backend. Set
`VULTRA_LIVE_RENDER_EXTERNAL=1` and
`VULTRA_LIVE_RENDER_SHADER_DIR=<shader inventory>` together with the normal
`VULTRA_LIVE_RENDER_SHARED=1`, `VULTRA_LIVE_RENDER_VALIDATION=1` and draw
replacement variables. The DLL loads the captured VS/PS by hash, translates
them through `VULTRA_DXBC_SPIRV_BACKEND`, remaps the PS sampler/image to set 1,
and applies the reported denorm fix-up.

The actual 20MTD process, run through the staged proxies, logged:

```text
index=1 ... vs=0x6ac4a20eccdabf3f ps=0x376df559ebf1cde2 ...
live-render-shared-mode=gpu-checksum
live-render-shared-gpu-checksum=253801eb904e01153e44ac6396e10102
live-render-shared-validation=enabled
live-render-shared-validation-errors=0
live-render-shared-translator=external-backend
live-render-shared-external=verified
live-render-shared-denorm-fallback=1
live-render-shared-status=ok luid=00000000000104dd keyed_mutex=used
replace-shared-upload
replace-skip
```

The GPU checksum is the expected reduction of `rtv_after.bin`; the proxy skipped
the real draw only after the shared upload. The ABI-3 harness independently read
the full 1920x1080 shared texture back and compared it with `rtv_after.bin`:

| Field | Value |
|---|---|
| Outcome | `validated` |
| Checksum match | true |
| Full reference match | true |
| Mismatched bytes | 0 |
| `max_delta` | 0 |
| Validation | enabled/clean, `validation_error_count=0` |
| Translator | `external-backend`, `external_verified=true` |
| Denorm fix-up | true |
| Helper duration | ~211 ms |

The opt-in device path now enables `vulkanMemoryModelDeviceScope`: the generated
GPU-checksum compute SPIR-V contains Device-scope `OpAtomicIAdd` on the result
storage buffer, which VUID-RuntimeSpirv-vulkanMemoryModel-06265 requires once
`vulkanMemoryModel` is enabled. This is still one captured draw/snapshot, one
1920x1080 RGBA8 target and a shared-texture path with a 16-byte checksum
readback; T-107 zero-readback and general game compatibility remain open. The
secondary `dxbc-spirv` backend is used; `vkd3d-compiler` remains unavailable.
A deliberate missing-shader-dir run logged `live-render-shared-gpu-failed`,
`live-render-shared-external-unverified`, `validation=unavailable` and
`status=failed` with zero `replace-skip`. A pre-external stale ABI 3 mock DLL
logged `live-render-external-exports-missing` at load, then
`live-render-shared-fallback`/`live-render-fallback`, also with zero
`replace-skip`. The non-shared pixel path, run with the real external DLL,
logged `live-render-external=verified`, `live-render-checksum=0xd3bee66eb0f86325`
and `replace-upload`/`replace-skip`. 140 unit tests; CTest 3/3.
Evidence: `docs/benchmarks/2026-12-09-t133-live-external-draw/`.

## GPU-shared pre-draw RTV (T-109 / T-107b)

ABI 5 `VultraLiveRenderSharedFlaggedLiveBefore` accepts a keyed-mutex shared
NT-handle copy of the game RTV (UNORM/SRGB; creation layout UNDEFINED, first
oldLayout GENERAL). With
`VULTRA_LIVE_RENDER_LIVE_BEFORE=1`, the proxy copies the target to the shared
texture before the real draw, acquires/releases the D3D11 keyed mutex, waits
for the queue, and the helper imports it and copies it GPU-to-GPU instead of
uploading the 8 MB `rtv_before.bin` host buffer. The 20MTD draw 1 in-game run
logged `postdraw-live-before=applied`, `postdraw-prepared`, `postdraw-flag=1`,
`postdraw-captured` and `postdraw-applied`; the target exactly matched
`rtv_after.bin` (`mismatched_bytes=0`, same SHA-256). The ABI 4 host-upload
fallback remains only when ABI 5 is unavailable; an ABI 5 call failure fails
closed. The 8 MB disk read/host
vector and texture/VB/IB/CB uploads remain on the ABI 5 path; performance
versus upload is untested. Evidence:
`docs/benchmarks/2026-12-10-t109-live-before/`.

## GPU-shared live VB/IB/CB bundle (T-109 / T-107b second increment)

ABI 6 `VultraLiveRenderSharedFlaggedLiveResources` accepts one shared
keyed-mutex `R8_UINT` texture containing the live VB, IB and VS CB0-2 bytes.
With `VULTRA_LIVE_RENDER_LIVE_RESOURCES=1` (and post-draw + live-before), the
proxy reads the currently bound D3D11 buffers and copies them into a temporary
raw-view buffer with buffer-to-buffer copies. A compute shader packs the bytes
into the shared texture because D3D11 `CopySubresourceRegion` requires
same-type resources; a direct buffer-to-texture copy produced an all-zero
texture, and a single shared-buffer bundle was rejected by
`CreateBuffer` with `E_INVALIDARG` (`0x80070057`). The helper imports the
texture, copies it into one device buffer and binds VB/IB/CB at byte offsets,
skipping the captured VB/IB/CB host uploads.

The first transition of the imported bundle and ABI 5 before images now uses
`VK_IMAGE_LAYOUT_GENERAL` as the old layout (external D3D11 implied layout),
while creation keeps `UNDEFINED`. The pack layout is checked in 64-bit and
rejects bundles over the D3D11 dispatch/texture/32-bit limits with
`postdraw-live-resources=too-large`; the unit suite includes a boundary test.
The pack restores CS class instances and predication, runs only when ABI 6 is
loaded, and requires the live IA stride/offset/index format to match the capture
(zero offsets).

The 20MTD draw 1 in-game run logged
`postdraw-live-resources=prepared`, `postdraw-live-before=applied`,
`postdraw-live-resources=applied`, `postdraw-prepared`, `postdraw-flag=1`,
`postdraw-captured` and `postdraw-applied`; the target exactly matched
`rtv_after.bin` (`mismatched_bytes=0`, SHA-256
`17705F08...3ED020`), with 0 Vulkan ERROR/VUID lines. The test-only
`VULTRA_LIVE_RENDER_LIVE_RESOURCES_POISON=1` control flips the first used index,
logs `postdraw-flag=0` and leaves the real game draw intact. The ABI 5
regression with `LIVE_RESOURCES=0` also passed. An ABI 6 call failure fails
closed; ABI 5 live-before is used when the bundle or ABI 6 export is
unavailable. The pack compiles a shader and creates D3D11/Vulkan objects per
prepared draw, performs a full queue wait and a synchronous helper call with 5 s
timeouts; the 64-byte texture upload, disk read/host vectors, host-visible
upload buffers and a persistent cache remain; one game/draw/UNORM and the
RTX 5060 only. No performance or GPU-handle-leak result is claimed. 142 tests.
Evidence: `docs/benchmarks/2026-12-10-t109-live-resources/`.

## Persistent pack resource cache (T-109 third increment)

The ABI 6 pack now keeps its compiled compute shader, 16-byte parameter buffer,
raw-view staging buffer/SRV, shared `R8_UINT` texture/UAV/keyed mutex/resource
and NT handle in a process-persistent cache. The size-dependent objects are
reused while the layout's width/height/packed size match; a layout change
releases and recreates them. Per-call work remains the keyed-mutex
acquire/release, buffer copies, dispatch, queue wait and helper Vulkan call.

`VULTRA_LIVE_RENDER_LIVE_RESOURCES_CACHE_SELFTEST=1` packs the same live state
twice in one prepare; a fake consumer performs the helper's acquire-1/release-0
handshake between the packs. The draw 1 run logged:

```text
postdraw-live-resources=cache-miss
postdraw-live-resources-cache hits=0 misses=1
postdraw-live-resources=selftest-key-handoff
postdraw-live-resources=cache-hit
postdraw-live-resources-cache hits=1 misses=1
postdraw-live-resources=selftest
postdraw-live-resources=prepared
postdraw-flag=1
```

A second control (`...CACHE_SELFTEST_POISON_SECOND=1`) poisons only the
cache-hit pack and produces `selftest-poison-second`, `postdraw-flag=0` with
the target intact; if the hit skipped the copies/dispatch, the first pack's
unpoisoned texture would keep flag=1. The normal cache path logs only the miss
and matches exactly. Packing is gated on live-before; a live-before-disabled
run logs `live-before-unavailable` without packing. A missing-shader helper
failure logs `failed`/`invalidated`, so a leftover key-1 state does not stall a
later cache hit. The bundle now owns AddRef'd texture/resource and a duplicated
NT handle; the cache is process-lifetime retained. Draw 4 with the same shader
pair and different start/base passes the same self-test; its `rtv_before` and
`rtv_after` are identical, so it is argument/ordinal coverage, not a visible
second draw and not independent VB/IB/CB proof. A second game remains blocked:
the live wrapper only accepts the pinned 20MTD pair; Aperture needs a
specialized live wrapper and MSAA resolve; Lethal Company fails the pinned pair
before BC3/mips. The helper still creates a Vulkan instance/device/pipeline per
call; cross-frame cache hits are not exercised because the replacement fires
once per process. 142 tests, CTest 3/3. Evidence:
`docs/benchmarks/2026-12-10-t109-live-cache/`.

## Per-frame replacement matching (T-109 fourth increment)

Replacement matching now uses a separate frame draw ordinal reset at Present.
A named auto-reset event (`Local\VultraFrameReset-<pid>`) is signalled by both
the D3D11 and DXGI swapchain wrappers; `NextFrameDrawOrdinal()` consumes it and
resets the frame ordinal before the draw hooks run. The process-global ordinal
is unchanged for logging and full-draw capture. `VULTRA_LIVE_RENDER_FRAME_LOG=1`
logs `postdraw-frame-reset` and candidate args/hashes.

The 20MTD draw log has 12 frame segments, 11 consumed resets and 12
frame-1 candidates:

```text
first: frame=1 global=1 count=6 start=6 base=768 vs=0x6ac4a20eccdabf3f ps=0x376df559ebf1cde2
later: frame=1 global=5,8,11,... count=6 start=0 base=0 vs=0x9d5a11256c26965a ps=0xd8e97a3256713781
1 postdraw-prepared (first segment only)
postdraw-frame=1 global=1
postdraw-flag=1
```

The exact captured Unity tuple occurs once and the single prepare is
first-segment-only; the target matches `rtv_after.bin` exactly with zero
validation errors. The Unity pair recurs at frame ordinal 0 in later segments
with advancing `start/base`, not at the captured tuple. The later frame-1
candidates are the invariant depth-background draw, so they fail the shader/args
match. This verifies the per-frame reset and the frame-ordinal candidate gate,
with one first-segment match, but **does not** exercise cross-frame cache hits
or repeated handle imports. The depth-background draw is the only recurring draw
with invariant arguments, which motivates a specialized live wrapper. The bench
`frames_captured=11` is a
swapchain backbuffer count, not a draw-segment/Present count.
`live_frame_ordinal_resets_on_present_signal` covers only the in-process reset
logic. 143 tests, CTest 3/3. Evidence:
`docs/benchmarks/2026-12-10-t109-perframe/`.

## Live depth-target preflight (T-109 fifth increment)

The direct D3D11 NT-handle route for the recurring depth target failed:
`CreateTexture2D(D32_FLOAT_S8X24, SHARED_NTHANDLE[|KEYEDMUTEX])` returned
`E_INVALIDARG` (0x80070057) with typed/typeless formats, zero/depth-stencil/SRV
bind flags. Legacy `D3D11_RESOURCE_MISC_SHARED` + `GetSharedHandle` (KMT)
worked in the tested run (RTX 5060/NVIDIA, Vulkan 1.4.357); that legacy route
is not strictly runtime-validated, and there is no AMD/Intel/WARP coverage. A
test-only helper export, `VultraLiveRenderProbeDepthKmt`, creates a Vulkan
instance/device on the matching adapter, queries
`VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_KMT_BIT`, imports the KMT depth as
`VK_FORMAT_D32_SFLOAT_S8_UINT` with `TRANSFER_SRC`, allocates/binds memory,
transitions it from `GENERAL` and copies both depth/stencil aspects into an
internal attachment image. It proves import/bind/transition/copy only (no
content/checksum, depth-attachment draw or helper-render-device import).
Validation is requested with the normal env flag and the probe fails if the
layer is unavailable or reports an error.

The depth-pair draw matched on later frames: the import-only run has 10
`postdraw-live-depth=prepared` lines (width 1920, height 1080, source format
19), 9 observed `kmt-import-ok`, 9 `postdraw-error=live depth renderer not
wired` lines and 0 observed create/import failures. The 10th prepare's probe
outcome is unknown because the process was killed at the capture threshold. The
later transition/copy run reached 2 prepares and 2 observed `kmt-copy-ok` lines
with validation enabled and 0 failures; content/stencil correctness is still not
checked. Each preflight returned false, so the real draw ran (code-inspected; no
frame capture), and the frame was not replaced. This is a capability preflight, not a replacement.
The 3-VB/IB/4-CB depth bundle layout is unit-tested, including boundaries, but
is not used by the preflight. The ABI 7 renderer now uses the KMT depth and
shared color/flag/before (see the live-depth section); handle lifetime/reverse
sync, the live 3VB/4CB bundle and cross-frame caching remain. The ABI cap and
stale/bad-ABI fixtures moved to 7. 144 tests, CTest 3/3.
Limits are listed in `KNOWN_ISSUES.md` K-052f and `COMPATIBILITY.md`. Evidence:
`docs/benchmarks/2026-12-10-t109-depth-preflight/`.

## ABI 7 live depth-background wrapper (T-109 sixth increment)

The recurring depth draw is now rendered by
`VultraLiveRenderSharedFlaggedLiveDepth` into shared color/before/flag textures
with the live KMT depth. The helper transitions the depth from `GENERAL`, copies
both aspects into the internal attachment, renders with the captured invariant
BC3/3VB/IB/4CB data, and writes the GPU checksum/flag. The proxy reads the 1-byte
flag and keeps the color/flag textures alive for the existing post-draw
fullscreen pass; the real D3D11 draw still runs and the overwrite is gated on
`flag=1`.

Clean-build in-game run (11 frames): the per-frame matcher reached the depth
draw 8 times; all 8 logged `postdraw-live-depth=prepared`,
`postdraw-live-depth=applied flag=1`, `postdraw-frame=1` and `postdraw-applied`.
0 helper/depth failures and 0 Vulkan validation errors. A wrong-checksum control
reached 7 draws with 7 `flag=0`/`postdraw-flag=0` and 0 `flag=1`, so the shader
discarded the overwrite. `flag=1` means the four 32-bit GPU checksum sums of the
live-rendered color match the captured `rtv_after`; it does not prove a
visual/frame-capture comparison, byte-exact pixels, all frames, the live
3VB/4CB bundle, depth content/stencil, reverse synchronization or cross-vendor
behavior. Build `2026-12-10T09:26:08Z 7cc4f9ab1a33`; 144 tests, CTest 3/3.
Evidence: `docs/benchmarks/2026-12-10-t109-depth-live/`.

## ABI 8 live depth bundle and cross-frame depth cache (T-109 seventh increment)

ABI 8 `VultraLiveRenderSharedFlaggedLiveDepthResourcesStrided` binds live IA VB0-2, IB
and VS CB0-3 packed into one shared `R8_UINT` texture, using the 3-VB/IB/4-CB
depth layout. The proxy keeps the packed D3D11 objects in a dedicated
process-persistent cache and reuses the legacy shared depth texture/KMT handle
across frames.

Clean-build default path (ABI 7 captured replay, depth bundle opt-in off): 11
frames, 8 depth draws, 8 `flag=1`, depth cache 7 hits/1 miss, 8
validation-enabled/messenger lines, 0 errors. Opt-in ABI 8 run: 11 frames, 8
depth draws, 8 resources prepared, pack cache 7 hits/1 miss, 8 `flag=0`, 7 depth
cache hits, 8 validation-enabled/messenger lines, 0 errors. A test-only one-shot
dump showed live VB0/VB1/VB2/IB/CB1/CB3 identical to the capture but CB0 and CB2
different (camera/transform state), so the captured `rtv_after` checksum is
stale for the live frame; `flag=0` correctly refuses the overwrite. The default
remains the accepted ABI 7 captured replay until a live reference gate exists.
Build `2026-12-10T10:27:21Z ba946c1c5f5d`; 144 tests, CTest 3/3. Evidence:
`docs/benchmarks/2026-12-10-t109-depth-bundle/`.

## ABI 9 live depth reference gate (T-109 eighth increment)

The depth helper is deferred until after the real draw. The proxy copies the
real RTV into a shared reference texture; the helper imports it, computes the
same four 32-bit GPU sums for its live-bundle render and the reference, and
compares them in `image_flag_compare.comp`. No CPU image readback is used.

Clean-build run: 12 frames, 9 gate runs, 9 applied, 9 `flag=0`, 0 copy/helper
failures, 9 `live depth validation enabled=1 messenger=1` lines, 0 validation
errors. The gate is fail-closed. The apparent `flag=0` mismatch was later shown
to be a stale proxy flag log read after the keyed-mutex release; the helper
`flag_result` and both sum sets were already matching (see the ninth increment).
Build `2026-12-10T11:17:14Z 28b91f68db5d`; 144 tests, CTest 3/3. Evidence:
`docs/benchmarks/2026-12-10-t109-depth-reference/`.

## Positive ABI 9 live depth replacement (T-109 ninth increment)

The earlier reference-gate `flag=0` was a stale proxy log read after releasing
the keyed mutex; the helper `flag_result` and both four-word sums were already
identical. The flag log now reads while the mutex is held, and a test-only
16-byte readback logs both sum sets and the helper flag.

Clean-build positive run: 11 frames, 8 gate runs, 8 deferred/applied, 8 helper
`flag_result=1`, 8 reference `flag=1`, 8 `postdraw-flag=1`, 0 `flag=0`, 0
failures, 8 validation enabled+messenger lines, 0 errors; helper and reference
sums identical. This is the first positive ABI 9 live-depth replacement for the
tested draw/adapter: the live 3-VB/IB/4-CB bundle render matched the real
post-draw RTV and the post-draw pass overwrote it. Still opt-in because the gate
is a always-on four-sum equality; the test-only pixel diff is byte-exact, but there is no positive control; no
second game, AMD/Intel/WARP or GPU handle-leak measurement. Build
`2026-12-10T11:27:21Z b9a0c0528c34`; 144 tests, CTest 3/3. Evidence:
`docs/benchmarks/2026-12-10-t109-depth-positive/`.

## GPU flag and post-draw conditional overwrite (T-108 / T-107a)

ABI 4 adds `VultraLiveRenderSharedFlagged`; `image_flag.comp` compares the GPU
checksum sums with expected push constants and writes 1/0 into a shared 1x1
`R8_UINT` texture. The flag harness (`--translation-live-shared-flag`) read:

| Field | Value |
|---|---|
| Outcome | `validated` |
| Helper ABI | 4 |
| Full reference match | true |
| Mismatched bytes / `max_delta` | 0 / 0 |
| Validation | clean |
| Correct / wrong checksum flag | 1 / 0 |

The opt-in in-game post-draw mode ran the real `DrawIndexed`, logged
`postdraw-prepared` and `postdraw-applied`, and did not log `replace-skip`. A
test-only capture of the game RTV after the fullscreen conditional pass matched
`rtv_after.bin` exactly (8,294,400 bytes, SHA-256
`17705F08…3ED020`, 0 mismatched bytes, `max_delta=0`). Test-only poison
controls prove both branches: correct expected -> `postdraw-flag=1` and the
target becomes the exact snapshot; wrong expected -> `postdraw-flag=0` and all
2,073,600 pixels remain the poison color `(1,2,3,255)`. The production
post-draw path does not read the flag or checksum back; the default pre-draw
path still reads 16 checksum bytes. The pre-draw checksum gate under ABI 4 still
passes (`replace-shared-upload`/`replace-skip`, checksum `253801eb…`). The
post-draw RTV format is validated against the capture and the helper supports
UNORM/SRGB shared color; an sRGB-encoded harness target matches exactly, while
a real sRGB proxy target remains untested. The shared color texture has
render-target bind flags, the helper receives the D3D adapter LUID, and the
pass restores class instances/GS/HS/DS/predication/viewports. A second 20MTD
draw (index 4) matches the post-draw target, but this is ordinal/argument and
manifest-parsing coverage only: its RTV is unchanged, before/after match draw 1,
and the captured depth state is ALWAYS/no-write while the generic replay has no
depth attachment. An
sRGB-encoded copy of draw 1 (`rtv_format=29`) passed the ABI 4 flag harness
exactly (`dxgi_format=29`, `mismatched_bytes=0`, flag 1/0); the helper now
imports `VK_FORMAT_R8G8B8A8_SRGB`. A real sRGB proxy target is still untested:
Lethal Company uses an sRGB target but a BC3/12-mip texture that the generic
live path does not support. Post-draw remains opt-in per ADR-061. 141 unit
tests; CTest 3/3. Evidence:
`docs/benchmarks/2026-12-10-t108-postdraw-flag/`.

## Live in-process Vulkan draw replacement (T-098)

The proxy can render the captured draw on a Vulkan device created **inside the
game process**:

```powershell
$env:VULTRA_LIVE_RENDER = "1"
$env:VULTRA_LIVE_RENDERER = (Resolve-Path .\build\bin\vultra_live_render.dll).Path
$env:VULTRA_DRAW_REPLACE_DIR = "$env:TEMP\vultra-20mtd-draw1-final"
$env:VULTRA_DRAW_REPLACE_INDEX = "1"
$env:VULTRA_DXBC_CAPTURE_DIR = "$env:TEMP\vultra-live-dxbc"
$env:VULTRA_PROXY_CAPTURE = "$env:TEMP\frames.log"
$env:VULTRA_PROXY_CAPTURE_RAW = "$env:TEMP\present.bgra"
# launch the game through the staged proxies for 10-12 s
```

`vultra_live_render.dll` creates a Vulkan instance/device, loads the captured
snapshot (VB/IB/UBOs/texture/sampler/RTV-before from the capture directory),
runs the hand-written Unity sprite shaders and returns the rendered pixels. It
does **not** read the game's current bound state at draw time; this is live
Vulkan rendering of a captured snapshot, not live D3D11 state translation. The
proxy uploads the pixels through a CPU-write staging texture and `CopyResource`,
then skips the draw. Log:

```
live-render-checksum=0xd3bee66eb0f86325 size=8294400
live-render-status=ok
replace-upload
replace-skip
```

The proxy compares the live checksum with the captured `rtv_after.bin` before
uploading; a mismatch or live load/render failure logs
`live-render-status=fallback` and runs the real draw instead of skipping.
`live-render-checksum` plus `live-render-status=ok` are the mandatory live
success markers; `replace-upload`/`replace-skip` alone do not prove a live run.
The helper exports `VultraLiveRenderAbiVersion` (2) and the proxy rejects a
missing or unsupported ABI. A magenta capture without `VULTRA_LIVE_RENDER_CONTROL`
logged `live-render-mismatch`/`live-render-status=fallback` and ran the real
draw. The first live call measured about 323 ms in the reviewer ABI test
(device creation, file I/O, render, readback, teardown); this is diagnostic
one-draw latency, not frame-loop performance.

The live checksum is identical to the validated offline Vulkan replay
(`0xd3bee66eb0f86325`, 0 mismatched pixels). The normal Present is the same
uniform fade, so this comparison alone is non-diagnostic. A **live
distinct-texture control** changed the captured 4x4 texture to magenta and ran
with `VULTRA_LIVE_RENDER_CONTROL=1` (explicit gate bypass); the live path logged
`0x7da76a5755f46b25`, exactly the offline modified-capture render, and the next
Present changed from `(35,31,32)` to `(35,0,32)` at sampled pixels. The two raw
Presents differ in 2,074,176 channel bytes, max delta 31; this count is
run-specific (spinner phase), and the reviewer reproduced 2,086,010 bytes/max 32.

Evidence: `docs/benchmarks/2026-12-07-translation-game-live-render.json` and
`.txt`. This is live Vulkan in the game process, but the output path is CPU
readback + D3D11 staging upload: not shared-texture/GPU interop, not zero-copy,
not multi-frame and not a Vultra-presented frame. One immediate single-sample
full-target RGBA8 draw is covered; depth/MSAA/BC/mips, MRT, instancing, indirect
draws, non-full-target scissors and other games remain unimplemented.

## Shared-texture live upload (T-103)

Add `VULTRA_LIVE_RENDER_SHARED=1` to the live-render environment. The proxy
creates a keyed-mutex D3D11 shared texture matching the game RTV, passes the NT
handle and adapter LUID to helper ABI 2 (`VultraLiveRenderShared`), and skips its
staging upload. The helper imports the handle as `D3D11_TEXTURE`, selects the
matching Vulkan GPU, renders the captured draw into it, and returns the FNV-1a
checksum. On a gate pass the proxy acquires key 1, copies the shared texture to
the game RTV with `CopyResource`, waits for a D3D11 event query, releases key 0,
and skips the draw.

Normal run:

```
live-render-abi=2
live-render-shared-checksum=0xd3bee66eb0f86325 size=8294400
live-render-shared-status=ok luid=00000000000104dc keyed_mutex=used
replace-shared-upload
replace-skip
```

Magenta-texture control (`VULTRA_LIVE_RENDER_CONTROL=1`):

```
live-render-shared-checksum=0x7da76a5755f46b25 size=8294400
live-render-shared-status=control luid=00000000000104dc keyed_mutex=used
replace-shared-upload
replace-skip
```

The control reached Present: sampled pixels changed from `(35,31,32)` to
`(35,0,32)`; the two raw frames differ in 2,074,042 channel bytes, max delta 32.
The magenta capture **without** the control logged
`live-render-shared-mismatch`/`live-render-shared-status=mismatch` and then the
CPU live fallback, with no `replace-shared-upload`/`replace-skip`. A shared copy
that is issued but cannot be confirmed is reported as
`replace-shared-unverified` and skips the draw instead of running a fallback
over a possibly modified target.

The helper still reads the full frame back to compute the checksum, so this
removes the CPU **upload** and staging texture but is **not zero-readback**
(T-105). It is same-adapter/same-driver, one 1920x1080 RGBA8 draw with a typeless
D3D11 target, and requires `VK_KHR_external_memory_win32` and
`VK_KHR_win32_keyed_mutex`. `VULTRA_LIVE_RENDER_VALIDATION=1` enables the Vulkan
validation layer for this helper. Evidence:
`docs/benchmarks/2026-12-07-translation-game-live-shared.{json,txt}`; K-052.

The `--bridge-d3d11-texture-typeless` probe covers the live path's
`R8G8B8A8_TYPELESS` (27) D3D11 texture imported as Vulkan
`R8G8B8A8_UNORM` (28): all three GPUs report `mismatched_pixels=0`
(RTX 5060 139.68/1.94 ms, RTX 3050 119.64/2.63 ms, AMD iGPU 28.80/2.98 ms).
The in-game shared path is still validated on the RTX 5060 only. Evidence:
`docs/benchmarks/2026-12-07-d3d11-vulkan-typeless-shared-texture.{json,txt}`.

## GPU-side checksum reduction (T-105)

Helper ABI 3 adds `VultraLiveRenderSharedGpu`. After rendering the captured draw
to its internal image, the helper copies the image to a device-local buffer, runs
`shaders/image_checksum.comp` (four independent 32-bit sums over per-pixel
hashes), and reads back only 16 bytes. The proxy computes the same reduction over
`rtv_after.bin` with `ComputeGpuChecksum()` and compares it before the shared
`CopyResource`.

Normal run:

```
live-render-abi=3
live-render-shared-mode=gpu-checksum
live-render-shared-gpu-checksum=253801eb904e01153e44ac6396e10102
live-render-shared-helper-ms=141
live-render-shared-status=ok luid=00000000000104dc keyed_mutex=used
replace-shared-upload
replace-skip
```

The GPU checksum equals the CPU reduction of `rtv_after.bin` exactly
(`253801eb904e01153e44ac6396e10102`). The magenta control returns
`0a4179920aa445ddfc11de1171c3b61d` and reaches Present; the magenta capture
without control logs GPU mismatch, falls back to the CPU live path, and does not
upload/skip. There is **no full-frame CPU readback** in the GPU path; the 16-byte
gate readback remains, so a literal zero-readback claim still needs T-107. The
helper still uploads captured VB/IB/UBOs/texture/RTV-before through host-visible
buffers. `VULTRA_LIVE_RENDER_VALIDATION=1` enables validation for the helper;
`VULTRA_LIVE_RENDER_LOG=<path>` captures its log (validation messages go there
and to OutputDebugString, not the proxy capture log). Evidence:
`docs/benchmarks/2026-12-07-translation-game-live-gpu-checksum.{json,txt}`.

## Automated live-shared harness (T-106)

Command:

```powershell
.\build\bin\vultra_bench.exe --translation-live-shared `
  --draw-capture-dir "$env:TEMP\vultra-20mtd-draw1-final" --gpus 0
```

The harness is out-of-game: it creates a 1920x1080
`DXGI_FORMAT_R8G8B8A8_TYPELESS` texture with
`SHARED_NTHANDLE | SHARED_KEYEDMUTEX`, loads `vultra_live_render.dll`, calls
ABI-3 `VultraLiveRenderSharedGpu`, acquires key 1, reads the shared allocation
back through staging, and compares it byte-for-byte with `rtv_after.bin`. It
also recomputes `ComputeGpuChecksum()` over `rtv_after.bin` and compares it with
the helper result. Negative/fault cases exercise null/missing capture, bad
format, bad extent, null handle, wrong LUID, a real keyed-mutex timeout (the
harness holds key 0 while the helper tries to acquire it) and a valid
cross-adapter LUID. The JSON records the helper-selected Vulkan GPU and effective
validation state; `--validation` is propagated to the helper.

| GPU | Helper checksum | CPU checksum | Mismatched bytes | Max delta | Negative/fault cases |
|---|---|---|---:|---:|---|
| RTX 5060 | `253801eb...` | same | 0 | 0 | 8/8 rejected |
| RTX 3050 | `253801eb...` | same | 0 | 0 | 8/8 rejected |
| AMD iGPU | `253801eb...` | same | 0 | 0 | 8/8 rejected |

The 8/8 table is the historical T-106 matrix. T-102 extends it to 9 cases with
an unsupported-vertex-format capture that reaches a post-allocation cleanup
return; the T-102 evidence below records 9/9. The magenta capture is correctly
detected as a mismatch (`0a417992...` vs the normal `rtv_after.bin`, all pixels
differ). Query-timeout and device-loss injection remain out of scope. This is a
reproducibility and fault-injection base, not a replacement for the in-game
Present evidence.
Evidence: `docs/benchmarks/2026-12-07-live-shared-harness.{json,txt}`.

## Live-helper lifetime and latency (T-102)

Command:

```powershell
$env:VULTRA_LIVE_RENDERER = (Resolve-Path .\build\bin\vultra_live_render.dll).Path
$env:VULTRA_LIVE_RENDER_LOG = "docs\benchmarks\2026-12-09-live-shared-t102-helper.txt"
.\build\bin\vultra_bench.exe --translation-live-shared `
  --draw-capture-dir "$env:TEMP\vultra-20mtd-draw1-final" --gpus 0 --validation `
  --json docs\benchmarks\2026-12-09-live-shared-t102.json
```

The shared Vulkan replay now declares every resource before allocation and
releases it through one cleanup path on every post-allocation early return
(shader modules, images, buffers, sampler, shared import and checksum objects).
The harness records `helper_duration_ms` around the ABI-3 call. On the RTX 5060
the one-draw helper call took **161.1 ms**, with validation enabled, exact
helper/CPU checksum `253801eb904e01153e44ac6396e10102`, 0 mismatched bytes and
all 9 negative/fault cases rejected, including an unsupported-vertex-format
capture that fails after Vulkan resources are created. The archived helper log
(33 lines, produced with `VULTRA_LIVE_RENDER_LOG`) contains no ERROR/WARN/VUID
lines. This is a synchronous diagnostic latency, not frame-loop performance.

The proxy accepts only an absolute `VULTRA_LIVE_RENDERER` path named
`vultra_live_render.dll`, loads the module once and retains it for the process
lifetime; see ADR-054. The loader's `ready` flag is set only after ABI/export
validation, so a bad-ABI helper is rejected every time rather than invoked on a
later draw. A malformed-manifest test and a bad-ABI sticky-failure regression
test run without a GPU; 122 tests. Evidence:
`docs/benchmarks/2026-12-09-live-shared-t102.{json,txt}` and
`docs/benchmarks/2026-12-09-live-shared-t102-helper.txt`.

## In-process draw replacement (T-092)

The staged proxy can substitute the validated offline Vulkan result for one
immediate-context draw:

```powershell
$env:VULTRA_DRAW_REPLACE_DIR = "$env:TEMP\vultra-20mtd-draw1-final"
$env:VULTRA_DRAW_REPLACE_INDEX = "1"
$env:VULTRA_DXBC_CAPTURE_DIR = "$env:TEMP\vultra-replace-dxbc"
$env:VULTRA_PROXY_CAPTURE = "$env:TEMP\frames.log"
$env:VULTRA_PROXY_CAPTURE_RAW = "$env:TEMP\present.bgra"
# launch the game through the staged proxies for 10-12 s
```

At draw ordinal 1 the proxy verifies the draw signature (index count/start/base
vertex and captured VS/PS hashes), uploads `rtv_after.bin` to the bound D3D11
render target via a CPU-write staging texture and `CopyResource`, then skips the
real `DrawIndexed` (`replace-upload`, `replace-skip`). If load, signature or
upload fails, the real draw still runs. `VULTRA_DXBC_CAPTURE_DIR` is required so
the shader hashes are available.

The first Present-call backbuffer is a uniform `(35,31,32,255)` fade plus a
centered post-draw spinner. The game's own draw produces the same uniform
background, so a normal replacement cannot be distinguished from the game
drawing normally. Normal-run differences are confined to the spinner and are
**not** proof of substitution. Raw first-Present differences (1920×1080 RGBA8,
8,294,400 bytes):

| Comparison | Bytes differing | Max channel delta | Diagnostic? |
|---|---:|---:|---|
| reference 1 vs reference 2 | 25,713 | 1 | no (spinner phase) |
| reference 1 vs replacement | 24,933 | 1 | no (spinner phase) |
| reference 2 vs replacement | 780 | 1 | no (spinner phase) |
| wrong replacement (magenta) vs reference 2 | 6,220,800 | 223 | yes |

Diagnostic controls:

- The magenta replacement logs `replace-control`/`replace-skip` and changes all
  2,073,600 pixels, proving the upload reaches the Present.
- A distinct-image probe replaced `rtv_after.bin` in a temporary capture copy
  with a cyan top half and magenta bottom half, keeping the manifest. A normal
  replacement logged `replace-upload`/`replace-skip`; the Present sampled cyan
  at top-left/top-right and magenta at bottom-left/bottom-right, with 99.55% of
  pixels matching those values. The remaining 9,373 pixels are the spinner.
  This proves the normal file branch preserves row/color order and reaches the
  Present.

Evidence:
`docs/benchmarks/2026-12-07-translation-game-draw-replacement.json` and `.txt`.
Cleanup was verified with `scripts/verify-cleanup.ps1`; when intentionally
capturing a raw Present, `scripts/run-with-proxies.ps1 -KeepRawCapture` is
required to acknowledge that output. `scripts/compare-raw.ps1` reproduces byte
comparisons.

This is **precomputed-output substitution**, not live Vulkan rendering inside
the game, not D3D11 state translation and not GPU interop. Only one
single-sample, full-target RGBA8 immediate draw is replaced; the target must be
a single Texture2D mip-0/slice-0 view with one mip/one array slice, one RTV and
a full-target viewport. T-099 adds manifest/loader rejection tests (the real-draw fallback remains code-inspected) and a signature check
for topology and scissor state/rect; new manifests record `scissor_rect`, while
legacy manifests without `scissor`/`scissor_rect` are treated as full-target
scissor-disabled. Scissor-enabled captures with a partial rect are rejected
because the upload still writes the full target. Raw Present captures write a
`<path>.json` sidecar with format, dimensions and byte count;
`scripts/compare-raw.ps1` rejects cross-format pairs. `VULTRA_DRAW_REPLACE_PRELOAD=1` preloads synchronously at device creation; `async`/`2` starts a worker and the first draw waits. Shader hashes are attached to shader objects through private data; the pointer map remains a fallback for shaders without private data. Depth/MSAA/BC/mips,
multiple render targets, instancing, indirect draws, non-full-target scissors,
other games and a Vultra-presented frame remain unimplemented. No exact Present
checksum is claimed.

## Real-game draw replay (T-091)

The staged `d3d11.dll` proxy can capture one full draw when
`VULTRA_DRAW_FULL_DIR` and `VULTRA_DRAW_FULL_INDEX` are set. For the 20 Minutes
Till Dawn menu frame, draw ordinal 1 captured a full-screen indexed quad:

| Field | Captured value |
|---|---|
| Draw | `DrawIndexed`, 6 indices, start 6, base vertex 768 |
| Vertex buffer | stride 88, 1,048,576 bytes captured |
| Index buffer | `R16_UINT`, 131,072 bytes captured; triangle list (topology 4) |
| Render target | 1920x1080 `R8G8B8A8_UNORM`, 1 sample |
| Shaders | VS `0x6ac4a20eccdabf3f` (784 B), PS `0x376df559ebf1cde2` (396 B) |
| Constant buffers | VS cb0 48 B, cb1 176 B, cb2 368 B (declared views 48/64/336 B) |
| Texture / sampler | 4x4 `R8G8B8A8_UNORM`, 1 mip; MIN_MAG_LINEAR_MIP_POINT, wrap |
| Blend | SRC_ALPHA / INV_SRC_ALPHA, ADD; alpha ONE / ONE, ADD; write mask 15 |
| Raster | cull none, fill solid, viewport 1920x1080 |
| Depth | enabled, write disabled, comparison ALWAYS |

Command:

```powershell
$env:VULTRA_DRAW_FULL_DIR = "$env:TEMP\vultra-20mtd-draw1-final"
$env:VULTRA_DRAW_FULL_INDEX = "1"
$env:VULTRA_DXBC_CAPTURE_DIR = "$env:TEMP\vultra-20mtd-draw1-final-shaders"
# launch the game through the staged proxies for 15 s, then:
vultra_bench.exe --translation-draw-replay --validation `
  --draw-capture-dir "$env:TEMP\vultra-20mtd-draw1-final" `
  --json docs\benchmarks\2026-12-07-translation-game-draw-replay.json
```

The replay uploads the captured RTV-before, VB/IB, VS UBOs, texture and sampler,
runs `unity_sprite.vert`/`unity_sprite.frag`, and compares the 1920x1080 result
byte-for-byte with the captured RTV-after:

```
outcome=game-draw-replayed  success=true  validation_enabled=true
reference_checksum=0xd3bee66eb0f86325
rendered_checksum =0xd3bee66eb0f86325
max_delta=0  mismatched_pixels=0
```

A negative control uses `unity_sprite_control.frag`, which deliberately writes
magenta. It must mismatch every pixel, and it does:

```
outcome=control-detected  success=true  control_detected=true
rendered_checksum=0x943d4ba54321c325
max_delta=223  mismatched_pixels=2073600
```

A second resource-use control keeps `unity_sprite.frag` but replaces the
captured texture with magenta in memory. The output must change if the main
shader really samples the captured texture; it does:

```
outcome=perturbation-detected  success=true  perturbation_detected=true
rendered_checksum=0x7da76a5755f46b25
max_delta=31  mismatched_pixels=2073600
```

The first control proves the render/comparison path observes shader output; the
second proves the translated main shader consumes the captured texture rather
than hard-coding the uniform result.

A third resource-use control keeps both translated shaders but halves the
captured `CB2[17].x` matrix element, so the full-screen quad covers only the
left half if the captured VS constants are used:

```
outcome=ubo-perturbation-detected  success=true  ubo_perturbation_detected=true
rendered_checksum=0x7c4a05e1206ae325
max_delta=255  mismatched_pixels=1036800 (exactly half the frame)
```

The captured draw is a full-screen fade; its D3D11 RTV-after is a uniform
(35,31,32,255) frame. The exact match therefore proves the captured VS
transform/UBO path, texture sampling, fragment output and full-screen coverage,
but it is not a complex scene. Because the texture is uniform and the effective
source alpha is 1.0, sampler filtering and the blend equation are bound but not
independently observable; Y orientation is also indistinguishable on a
symmetric full-screen quad. Depth, mips and partial coverage are not exercised.

Evidence: `docs/benchmarks/2026-12-07-translation-game-draw-replay.json`,
`...-control.json`, `...-perturb-texture.json`, `...-perturb-ubo.json` and
`...txt`. The captured DXBC is external and is not tracked, embedded or
redistributed.

At the time of this T-091 run only immediate contexts were instrumented. The
fresh post-review capture log contains only `install immediate`;
deferred-context and device `CreateDeferredContext*` hooks had been removed
because global original function pointers were unsafe across context vtables
(review H1). T-095 later re-enabled them with per-vtable originals; see the
deferred-context section above. Post-capture cleanup is checked with
`scripts/verify-cleanup.ps1`, which reported no staged proxies, no game
processes, no tracked DXBC and no temporary BGRA files.

The independent review accepted the immediate-context result as experimental
and did not accept deferred-context capture:
`docs/reviews/2026-12-07-agent-10-game-draw-replay.md`; follow-up fixes are in
`...-followup.md`.

This is an **offline replay of one draw**, not an in-process replacement, not a
D3D11 writeback and not a game frame rendered through Vultra. Depth-enabled
draws, MSAA, BC textures/mips, multiple render targets, instancing and indirect
draws are not covered by this result (T-092, T-094, T-095).

## Real-game draw interception (T-090)

Command:

```powershell
$env:VULTRA_DRAW_CAPTURE = "$env:TEMP\draw.log"
vultra_bench.exe --translation-game-shaders --game-exe <game.exe> --game-args "<args>"
```

The staged `d3d11.dll` proxy now patches `Draw`, `DrawIndexed`,
`DrawInstanced` and `DrawIndexedInstanced` on immediate contexts and records
the bound VS/PS hashes, input layout, vertex/index buffer pointers, stride,
index format, topology and viewport. It is opt-in via `VULTRA_DRAW_CAPTURE`.

| Game | Immediate draws observed | Notes |
|---|---|---|
| Aperture Desk Job | 2 | `DrawIndexed` 6 indices, stride 28, format 57, 1280x720; and `Draw` 6 vertices, stride 52, offset 112. First pair is a simple POSITION/COLOR VS + pass-through PS |
| 20 Minutes Till Dawn | 0 before re-patch, 1,000 after | The runtime restores draw vtable slots; `VSSetShader`/`IASetVertexBuffers`/`OMSetRenderTargets` re-patching is required. Draw 0 is a 304x0 viewport; draw 1 is a 1920x1080 full-screen fade |

Aperture draw 0 uses `vs=0xc20a3a62817c1aa5`, `ps=0x6da054399edfdc49`,
topology 4, viewport 1280x720. This is a candidate for the first real draw
replay. Evidence: `docs/benchmarks/2026-12-07-translation-game-draws-aperture.txt`
and `.json`.

This is interception only: no vertex/index/constant/RTV contents are captured,
no Vulkan replay, no D3D11 writeback and no in-process replacement yet
(K-047).

## Translated render presentation (T-080)

Command: `vultra_bench.exe --translation-render-present --validation`

The T-077 chain (captured HLSL -> dxc -> spirv-val -> Vulkan offscreen render
-> D3D11 reference comparison) now hands the translated RGBA frame to Vultra's
existing Vulkan presenter. The presenter swizzles to the BGRA swapchain,
presents in a window titled "Vultra translated frame", reads the presented
image back and compares it to the composed frame. When the chosen swapchain is
`B8G8R8A8_UNORM`, the readback checksum also equals the D3D11 BGRA reference
checksum; `present_reference_checksum_match` reports this explicitly and is not
a success condition for other swapchain formats.

| Field | Value |
|---|---|
| Outcome | `translated-render-presented` |
| Tool | `vultra_translation_render_present` |
| D3D11 reference checksum | `0x3e909f32e8ba2325` |
| Vulkan offscreen RGBA checksum | `0x0cdfd7858b7a2325` |
| Pixel comparison | match, `max_delta=0` |
| Presented | yes |
| Present format / mode | `B8G8R8A8_UNORM` / `mailbox` |
| Window | `(512,1328)` 272x295 on the secondary 1280x800 display |
| Swapchain readback match / supported | yes / yes |
| Present validation attempted / validated | yes / yes |
| Reference checksum match | yes (BGRA swapchain) |
| Present readback checksum | `0x3e909f32e8ba2325` |
| Vulkan validation | requested/enabled, clean |

Report: `docs/benchmarks/2026-12-07-translation-render-present.json`, build
`2026-12-07T15:47:51Z a921156884c0`. The presenter and standalone-app windows
were placed on the secondary display; their reports record the rectangles. The
multi-game inventory reports above predate this placement change and remain
valid for build `db36ead58038`. The
presented scene and shaders are still the standalone synthetic app's; no game
shader is translated, the D3D11 draw is not replaced in-process, and this is
not a game presentation loop (K-045).

## Validation-layer smoke run

Command: `vultra_bench.exe --benchmark all --quick --validation`

Archived report:
`docs/benchmarks/2026-12-06-post-review-validation-quick.json`

The report records `validation_requested: true`, `validation_enabled: true`,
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
| Compute | single GPU (RTX 5060) | 0.22 | 0.31 | — | 0.64 | 1556.4 fps | 1.00x | checksum `0x81c061fa84190959` |
| Compute | 2 GPUs | 0.16 | 11.33 | 0.73 | 17.77 | 56.3 fps | 0.04x | same checksum, 0 mismatched bytes |
| Render | single GPU (RTX 5060) | 1.01 | 0.29 | — | 1.48 | 676.1 fps | 1.00x | checksum `0xc0bf72ab99d4366b` |
| Render | 2 GPUs | 0.77 | 0.37 | 0.54 | 1.85 | 539.8 fps | 0.80x | same checksum, 0 mismatched pixels |

The compute readback samples were 11.49, 0.41 and 11.33 ms; the median reported
is 11.33 ms. That spread matches the unstable PCIe link described above and is
not treated as a code result. The GPU phases were still faster with two GPUs
(compute 0.22 → 0.16 ms, render 1.01 → 0.77 ms). No game-performance claim is
made from this run.

## Real-game MSAA draw replay and single-draw VGIR (T-094/T-110/T-013)

Captured a second real-game draw from Aperture Desk Job (Source 2) with
`VULTRA_DRAW_FULL_DIR` + `VULTRA_DRAW_FULL_INDEX=0`. The proxy resolved the
game's 1280x720 4x MSAA `R8G8B8A8_UNORM_SRGB` render target before writing
`rtv_before.bin`/`rtv_after.bin`; `rtv_probe.txt` records `samples=4` and the
new manifest carries `rtv_samples=4`. The captured `vs_4_0`/`ps_4_0` DXBC
(`0xc20a3a62817c1aa5`/`0x6da054399edfdc49`) disassembles to a position/color
pass-through, translated instruction-for-instruction as
`shaders/game_color.vert`/`frag`.

Command:

```powershell
.\build\bin\vultra_bench.exe --translation-draw-replay `
  --draw-capture-dir <capture> --validation --json <report>
```

Archived reports:
`docs/benchmarks/2026-12-08-aperture-msaa-replay.json`,
`...-control.json`, `...-vgir.json`, build
`2026-12-08T00:40:32Z a2ac230bd507`.

| Field | Normal | Magenta-PS control |
|---|---:|---:|
| Outcome | `game-color-draw-replayed` | `control-detected` |
| RTV | 1280x720 R8G8B8A8_UNORM_SRGB | same |
| Source samples | 4 (resolved before capture) | 4 |
| Reference checksum | `0xd395e456e4e72325` | `0xd395e456e4e72325` |
| Rendered checksum | `0xd395e456e4e72325` | `0x9c3914b4bacca325` |
| `mismatched_pixels` / `max_delta` | 0 / 0 | 921600 / 255 |
| `rtv_changed` | false | false |

The exact match validates the resolved-MSAA replay mechanics and the negative
control proves the comparison observes output. **It is not a visible scene
draw:** `rtv_before.bin` and `rtv_after.bin` are identical (all-zero resolved
pixels) because the captured draw is a transparent fullscreen quad. A visible
MSAA draw from the same game (draw 10) is captured with 11,144 differing bytes
and BC1 sRGB/PS-CB state; T-110 below replays it exactly.

### T-110: visible BC1/MSAA sprite replay

Captured Aperture Desk Job draw 10 with `VULTRA_DRAW_FULL_INDEX=10`. The draw is
a 1280x720 4x MSAA target (resolved before capture), a 2048x1024
`BC1_UNORM_SRGB` texture with 9 mips, PS CB0 (32 bytes), source-alpha blending
and `vs`/`ps` `0x6fcd67ae46a8a71f`/`0x919ce09b6e36b718`. The proxy now writes
`texture_chain.bin` (1,398,096 bytes, all 9 mips) next to the top-mip
`texture.bin`; `shaders/aperture_sprite.vert/frag` are instruction-level
translations of the captured DXBC.

Archived reports: `docs/benchmarks/2026-12-08-aperture-sprite-*.json`, build
`2026-12-08T01:12:23Z 3711105f3435`.

| Case | Reference | Rendered | Mismatched / max delta | Outcome |
|---|---|---:|---:|---|
| Normal | `0x3f6f41105ca8d063` | `0x3f6f41105ca8d063` | 0 / 0 | `game-aperture-sprite-replayed` |
| Magenta PS | `0x3f6f41105ca8d063` | `0x1c29c60d1c2fa325` | 921,600 / 255 | `control-detected` |
| Texture chain zeroed | `0x3f6f41105ca8d063` | `0xd395e456e4e72325` | 11,607 / 255 | `failed` (expected) |
| PS CB0 aspect changed | `0x3f6f41105ca8d063` | `0x055b82ea7b18732d` | 32,123 / 255 | `failed` (expected) |
| Top mip only (`texture_mips=1`) | `0x3f6f41105ca8d063` | `0xc4f4d6976b27e260` | 6,430 / 102 | `failed` (expected) |
| Missing `texture_chain.bin` | — | — | — | `unsupported-capture` |

The normal replay matches the resolved 4x MSAA RTV byte-for-byte with
`rtv_changed=true` and validation enabled. The controls prove that the captured
texture, the full mip chain and PS CB0 affect the output; the missing-chain
capture is rejected rather than silently replayed with the top mip. The 20MTD
depth-always draw still replays exactly (`0xd3bee66eb0f86325`,
`rtv_changed=true`). Cross-vendor: byte-exact on RTX 5060 and RTX 3050; the AMD
iGPU differs by 2,568 pixels/max delta 4 (T-113).

### T-112: depth-stencil capture and exact depth-tested replay

The proxy now captures the bound depth-stencil view (`depth_before.bin`,
`depth_after.bin`, `depth_probe.txt`) and IA vertex slots 0-15
(`vb_slots.txt`, `vb0..N.bin`) in addition to the RTV. Replayed 20 Minutes Till
Dawn draw 2:

```
RTV:      1920x1080 R8G8B8A8_UNORM
Depth:    1920x1080 D32_FLOAT_S8X24, 1 sample
Texture:  2048x1024 BC3_UNORM, 12 mips (2,796,240-byte chain)
CB:       4 VS constant buffers (48/176/368/32 bytes)
VB:       slots 0/1/2 (stride 12/8/0), 3 attributes
State:    GREATER_EQUAL depth, no depth writes, ONE/INV_SRC_ALPHA, cull none
```

Replay directly with:

```powershell
.\build\bin\vultra_bench.exe --translation-depth-replay `
  --draw-capture-dir <capture> [--draw-replay-control] [--gpus n] [--validation]
```

Archived reports: `docs/benchmarks/2026-12-08-depth-background-*.json`, build
`2026-12-08T13:05:52Z a74001a40ffa` for the repacked controls and cross-GPU
reports; the original exact replay was build `3711105f3435`.

| Case | Reference | Rendered | Mismatched / max delta | Outcome |
|---|---|---:|---:|---|
| Normal | `0xf2c6d30f04050f96` | `0xf2c6d30f04050f96` | 0 / 0 | `game-depth-background-replayed` |
| Magenta PS | `0xf2c6d30f04050f96` | `0xb9c9d90484db16e5` | 91,592 / 223 | `control-detected` |
| Stencil/padding bytes set to 0xFF | `0xf2c6d30f04050f96` | `0xf2c6d30f04050f96` | 0 / 0 | `game-depth-background-replayed` |
| Depth forced to 1.0 | `0xf2c6d30f04050f96` | `0xd3bee66eb0f86325` | 9,901 / 2 | `failed` (expected) |

The D32_FLOAT_S8X24 capture is repacked from 8-byte texels to a tight 4-byte
depth plane before upload. An earlier copy used `bufferRowLength = width*2` on
the interleaved capture, which consumed the stencil/padding word as the next
depth sample; the old 4,911-pixel forced-fail result came from that copy. After
the repack, setting every stencil/padding byte to 0xFF leaves the replay exact,
while forcing the actual depth plane to 1.0 makes the GREATER_EQUAL test reject
the quad and reproduces `rtv_before`-equivalent output (9,901 pixels), proving
the depth attachment participates without stencil leakage. The **captured depth
plane itself is uniformly 0.0**, so the replay does not yet exercise varied
nonzero game depth values; the 1.0 control validates the import and compare
path, not a full scene depth distribution.
Cross-vendor: byte-exact on RTX 5060 and RTX 3050; the AMD iGPU differs by 59
pixels/max delta 1 (T-113).
`depth_before.bin` and `depth_after.bin` have identical checksums
(`0xf4c173429798a325`), matching the captured no-depth-write state. VGIR emits
`depth0` (`D32_FLOAT_S8X24_UINT`, 1920x1080, 16,588,800 bytes) and lists it as a
read.

### T-114/T-115: VGIR per-slot validation and automated depth gate

VGIR now requires every `vb_slots.txt` entry to provide `slot`, `stride`,
`bytes` and a safe `file`, and requires the referenced file to exist at exactly
the declared size; missing/truncated `vb1`/`vb2` makes `valid=false`. The
80-test suite includes `vgir_validates_each_vertex_slot_size` and
`captured_draw_gate_policy` (which now also rejects an `rtv_changed=false`
no-op).

The automated depth gate is:

```powershell
.\build\bin\vultra_bench.exe --translation-depth-replay-gate `
  --draw-capture-dir <capture> [--gpus n] [--json <report>]
```

It runs the depth replay with validation forced on and exits 0 only when the
RTV matches exactly, the RTV changed, and `validation_error_count == 0`;
mismatch exits 3 and an unsupported capture exits 2. Current evidence:

```
PASS: 0xf2c6d30f04050f96, 0/2,073,600, validation_error_count=0, exit 0
FAIL: 9,901 pixels, max delta 2, validation_error_count=0, exit 3
```

Archived reports: `docs/benchmarks/2026-12-08-depth-replay-gate-*.json`,
build `2026-12-08T13:05:52Z a74001a40ffa`. VGIR evidence for the earlier build:
`docs/benchmarks/2026-12-08-aperture-sprite-vgir.json` and
`...-depth-background-vgir.json`.

The new VGIR MVP parses the draw 10 capture into a single-pass dependency
graph:

```powershell
.\build\bin\vultra_bench.exe --translation-vgir `
  --draw-capture-dir <capture> --json <report>
```

The report lists `pass0` (draw type, topology, shader hashes, blend factors/ops,
cull/depth state, input layout, reads/writes) and resources `vb0..N`, `ib0`
(indexed only), `cb_*`, `srv0` (1,398,096-byte 9-mip BC1 chain) and `rtv0`
(format, dimensions, sample count, resolved flag, before/after checksums and
`changed`). For the depth draw it emits `vb0`/`vb1`/`vb2` (48/32/20 bytes,
strides 12/8/0) and `depth0` (`D32_FLOAT_S8X24_UINT`, 1920x1080, 16,588,800
bytes, read by `pass0`; no writes). Required binary sizes are validated exactly;
truncated or missing files make `valid=false`. It does not yet model frame
order, queues, barriers, aliasing or multiple passes. Archived draw-10 VGIR:
`docs/benchmarks/2026-12-08-aperture-sprite-vgir.json`; depth VGIR:
`docs/benchmarks/2026-12-08-depth-background-vgir.json`.

### T-117: More-than-four constant buffers — ATLYSS character preview

The next T-094 state class was a draw that genuinely consumes **more than four
constant buffers**. ATLYSS renders a 400x400 character preview with:

| Resource | Captured value |
|---|---|
| Shaders | VS `0xac94ec8c5c0ad3a0`, PS `0xdf385a048ecae266` |
| VS constant buffers | CB0 128 B, CB1 144 B, CB2 768 B, CB3 176 B, CB4 368 B, CB5 32 B |
| PS constant buffers | CB0 128 B, CB1 768 B, CB2 32 B |
| RTV | 400x400 `R8G8B8A8_UNORM`, 1 sample |
| Depth | 400x400 `D16_UNORM`, GREATER_EQUAL, depth writes on |
| Geometry | `DrawIndexed`, 144 indices, stride 48, second stride-0 constant-color stream |
| Texture / sampler | 4x4 `R8G8B8A8_UNORM`; MIN_MAG_LINEAR_MIP_POINT, wrap |
| Raster / blend | triangle list, cull back, no blending |

Capture selectors `VULTRA_DRAW_FULL_MIN_VS_CBS` / `MIN_PS_CBS` count **bound**
constant-buffer slots, not shader-consumed buffers; disassemble the DXBC or use a
CB perturbation control to prove consumption. `VULTRA_DRAW_CAPTURE_LIMIT` raises
the draw-log cap for scanning. The VS really reads six constant buffers: CB3 is the world matrix, CB4 the
view-projection matrix, CB5 the fog density, CB2 spherical-harmonic ambient,
CB1 the fog scale and CB0 the UV transform. The PS reads CB0-CB2 and t0. The
proxy captured all six VS CB files, all three PS CB files, both vertex streams,
the R16 index buffer and the D16 depth plane.

Replay:

```powershell
.\build\bin\vultra_bench.exe --translation-atlyss-preview `
  --draw-capture-dir <capture> [--draw-replay-control] [--gpus n] [--validation]
.\build\bin\vultra_bench.exe --translation-atlyss-preview-gate `
  --draw-capture-dir <capture> [--gpus n] [--json <report>]
```

Evidence:

```
RTX 5060: exact 0xcdcefe6aae8ae64e, 0/160,000, rtv_changed=true, validation_error_count=0
RTX 3050: exact 0xcdcefe6aae8ae64e, 0/160,000, rtv_changed=true, validation_error_count=0
AMD iGPU: 8 pixels, max delta 1 (T-113 cross-vendor difference)
Magenta PS control: 1,086 pixels, max delta 248
Zeroed CB5 (sixth VS CB): 777 pixels, max delta 1
Forced D16 depth 1.0: 1,086 pixels, max delta 255 (all shard fragments rejected)
Gate pass: exact 0xcdcefe6aae8ae64e, validation_error_count=0, exit 0
Gate fail (zeroed CB5 capture): 777 pixels, max delta 1, exit 3
```

The CB5 perturbation changes only a small part of the shard because the sixth
buffer controls fog; the fact that it changes the exact reference at all proves
CB5 is consumed, not merely bound. The captured D16 depth plane is not uniform:
it contains 307 distinct values and the draw changes 2,171 depth bytes. Zeroing
the depth plane leaves the color exact because every fragment still passes
GREATER_EQUAL; forcing every D16 sample to 1.0 rejects all 1,086 shard pixels,
proving the depth test and write path use varied nonzero depth. The purple regions in the captured RTV are
pre-existing menu content; only the shard is produced by this draw. The replay
expands the captured stride-0 constant-color stream into one RGBA value per
vertex to satisfy Vulkan. One draw only, with a hand-written shader pair; it is
not a general six-CB translator. Archived reports:
`docs/benchmarks/2026-12-08-atlyss-preview.json`,
`...-atlyss-preview-control.json`, `...-atlyss-preview-cb5.json`,
`...-atlyss-preview-rtx3050.json`, `...-atlyss-preview-amd.json`,
`...-atlyss-preview-depth-control.json`,
`...-atlyss-preview-gate-pass.json` and `...-atlyss-preview-gate-fail.json`,
build `2026-12-08T14:04:24Z da2e8ea25832`. The fail-closed loader test is
`atlyss_preview_replay_rejects_missing_sixth_cb` (81 tests).

### T-116: Additional-SRV two-texture UI text replay

The next T-094 gap was an **additional SRV**: a real-game draw whose pixel
shader samples more than one PS texture. The 20MTD menu UI text shader
`ps_4_0 0xc0e1e2447ccea77e` samples two textures:

| Resource | Captured value |
|---|---|
| t0 (alpha atlas) | 1024x1024 `A8_UNORM`, 1 mip, 1,048,576 bytes |
| t1 (RGB texture) | 4x4 `R8G8B8A8_UNORM`, 1 mip, 64 bytes, all-white texels |
| Draw | `DrawIndexed`, 132 indices, start 204, base 136, stride 60 |
| Shaders | VS `0x330ecd09407e1d6d` (1,748 B), PS `0xc0e1e2447ccea77e` (520 B) |
| RTV | 1600x900 `R8G8B8A8_UNORM`, 1 sample |
| Depth / stencil | 1600x900 `D32_FLOAT_S8X24_UINT`; GREATER_EQUAL depth, no writes; stencil enabled ALWAYS/KEEP |
| Blend | SRC_ALPHA / INV_SRC_ALPHA, ADD; write mask 15 |
| Constant buffers | VS cb0 112 B, cb1 144 B, cb2 176 B, cb3 368 B |
| Sample filter / address | MIN_MAG_MIP_POINT; wrap |

The proxy now writes `texture_slots.txt` describing every capturable PS SRV
(slot, format, extent, mip count, SRV mip range, file/chain) and records the
stencil comparison and pass/fail/depth-fail operations in `manifest.txt`.
Additional capture filters can select a draw by stencil state, minimum SRV
count, exact VS/PS hash pair and a trigger file; `VULTRA_DRAW_FULL_MATCH_SKIP`
selects a later match. The captured shaders were disassembled and translated in
`ui_atlas.vert`/`ui_atlas.frag`: the VS snaps the transformed position to a
half-pixel grid and computes the atlas UV from TEXCOORD1, the PS takes RGB from
t1 and alpha from t0. The replay uses the captured slot-0 sampler address modes
(point/wrap) for both textures; t1 is solid white, so only t0's sampling is
material to the result. The captured `D32_FLOAT_S8X24` depth plane is repacked
from 8-byte texels to a tight 4-byte depth plane before upload; the stencil and
padding bytes are not read as depth.

Replay commands:

```powershell
.\build\bin\vultra_bench.exe --translation-atlas-replay `
  --draw-capture-dir <capture> --validation [--draw-replay-control] [--gpus n]
.\build\bin\vultra_bench.exe --translation-atlas-replay-gate `
  --draw-capture-dir <capture> [--gpus n] [--json <report>]
```

The gate forces validation and exits 0 only for an exact, **non-empty** RTV
(`rtv_changed=true`) and `validation_error_count == 0`; mismatch exits 3,
unsupported capture exits 2. A before/after-identical no-op draw is rejected.

Evidence:

```
RTX 5060: exact 0x3a89b85613395525, 0/1,440,000, rtv_changed=true, validation_error_count=0
RTX 3050: exact 0x3a89b85613395525, 0/1,440,000, rtv_changed=true, validation_error_count=0
AMD iGPU: exact 0x3a89b85613395525, 0/1,440,000, rtv_changed=true, validation_error_count=0
Magenta PS control: 2,008 pixels, max delta 216, checksum 0xbe2125036dc6ff55
Zeroed t1 (second SRV) control: 656 pixels, max delta 253, checksum 0x1fa6f48cb4700c85
Stencil/padding bytes set to 0xFF: exact 0x3a89b85613395525, 0/1,440,000
Depth plane set to 1.0: 656 pixels, max delta 214 (expected mismatch)
Gate pass: exact 0x3a89b85613395525, validation_error_count=0, exit 0
Gate fail (one altered reference byte): 1 pixel, max delta 1, exit 3
```

Unlike the earlier UI text captures, this draw changes the captured RTV
(`rtv_changed=true`) and the control covers 2,008 pixels, so the comparison
observes a visible draw. It remains one draw from one game with a hand-written
shader pair; it is not a general two-texture translator. Because t1 is solid
white, the zeroed-t1 control is what proves its content is consumed; arbitrary
t1 texel data is not exercised. The stencil comparison in this draw is
ALWAYS/KEEP, so non-trivial stencil comparisons are still open. Archived reports:
`docs/benchmarks/2026-12-08-atlas-text-replay.json`,
`...-atlas-text-replay-rtx3050.json`, `...-atlas-text-replay-amd.json`,
`...-atlas-text-replay-control.json`,
`...-atlas-text-replay-perturb-srv1.json`,
`...-atlas-text-replay-stencil-control.json`,
`...-atlas-text-replay-depth-control.json`,
`...-atlas-replay-gate-pass.json` and `...-atlas-replay-gate-fail.json`,
build `2026-12-08T13:05:52Z a74001a40ffa`. The fail-closed loader test is
`atlas_text_replay_rejects_missing_texture_slots` (80 tests).

### T-118: Seeded stencil-state replay

The Lethal Company stencil-only fullscreen draw was captured from the
boot/terminal scene: 3 vertices, no VB/IB/input layout, 1920x1200
`D32_FLOAT_S8X24` array slice 0, no color RTV, depth ALWAYS/no write, stencil
read/write mask `0x12`, reference 16, front/back EQUAL, pass ZERO, fail/zfail
KEEP. The stencil-before and stencil-after planes are byte-identical (all zero),
so the draw cannot change the captured buffer and an exact replay would be
non-diagnostic; the loader rejects it without an explicit opt-in.

`--stencil-replay-seed` opts into a deterministic state probe: the captured
state and a synthetic fullscreen triangle at the captured full-target viewport
run against seeded 16/17/1 bands. With read mask `0x12`, reference 16 and write
mask `0x12`, the expected result is:

| Seed | Test | Pass op ZERO + write mask 0x12 | Expected |
|---|---|---|---|
| 16 | `16 & 0x12 == 16 & 0x12` | clears bits 4 and 1 | 0 |
| 17 | `17 & 0x12 == 16 & 0x12` (bit 0 ignored) | clears bit 4, preserves bit 0 | 1 |
| 1 | `1 & 0x12 != 16 & 0x12` | fail -> KEEP | 1 |

The internal NEVER control must leave all three bands unchanged. The exact
captured pass is still run and compared; an altered `stencil_after.bin` fails
the gate.

The loader pins the captured state: the 1920x1200 target, triangle-list
topology, no scissor, the exact full-target viewport, the Lethal Company VS/PS
hashes, read/write mask `0x12` with reference 16, writable stencil
(`stencil_read_only=0`), the full sample mask (`0xFFFFFFFF`) and an
`rtv_probe.txt` that reports `no_render_target`. Mutating any
of these in a copy of the manifest is rejected as `unsupported-capture`
(exit 2): a 2x2 target, topology 5, scissor 1, a 100x100 viewport, a foreign VS
hash, read mask 0x13, reference 15, read-only stencil and a zero sample mask
all fail with a specific reason. The JSON records the captured masks,
reference, comparison/ops, topology, scissor flag, read-only flag, sample mask
and viewport, and the note is generated from those values rather than
hard-coded. Follow-up review:
`docs/reviews/2026-12-08-agent-10-stencil-state-followup.md`.

Replay commands:

```powershell
.\build\bin\vultra_bench.exe --translation-stencil-replay `
  --draw-capture-dir <capture> --stencil-replay-seed --validation [--gpus n]
.\build\bin\vultra_bench.exe --translation-stencil-replay-gate `
  --draw-capture-dir <capture> --stencil-replay-seed [--gpus n] [--json <report>]
```

Evidence:

```
RTX 5060 / RTX 3050 / AMD iGPU: seeded exact 0x5b9d714f89dab325,
  0/2,304,000 bytes, seeded_control_match=true, validation_error_count=0
Gate pass: seeded exact, validation_error_count=0, exit 0
Unseeded static capture: unsupported-capture ("did not change"), exit 2
Altered stencil_after byte: 1 byte, max delta 1, gate exit 3
Synthetic changing capture, unseeded: 100 bytes, max delta 16, exit 3
Synthetic changing capture, forced NEVER: 100 bytes, max delta 16,
  control-detected, exit 0
Mutated captures (2x2 target, topology 5, scissor 1, 100x100 viewport,
  foreign VS, read mask 0x13, reference 15, read-only stencil, zero
  sample mask): unsupported-capture, exit 2
```

The result is exact on all three GPUs because the seeded bands exercise only
integer stencil comparisons and writes, not color or filtered texture sampling.
This validates the captured EQUAL/ZERO state, read mask, write mask and
fullscreen coverage; it does **not** demonstrate a game-authored stencil change.
All scanned captures (Lethal Company, Fallout Shelter, Subnautica) had all-zero
stencil at the captured draw; T-119 verifies the D3D11 readback path sees a
synthetic nonzero uniform stencil, but a game-authored nonzero value is still
unobserved. A 2026-12-08 scan of ten pending Lethal Company captures (draws
837/890/893/908/926/950/1243/1716) found zero changed stencil bytes in every
original capture; the one-byte `badref` difference is a disposable test
mutation. A 2026-12-09 menu retry at draw 1298 also had zero changed bytes.
`scripts/scan-stencil-capture.ps1` and
`docs/STENCIL_CAPTURE.md` record the screening procedure; a gameplay capture
where a draw actually writes stencil is still required. One draw, one state.
Archived reports:
`docs/benchmarks/2026-12-08-stencil-seeded-rtx5060.json`,
`...-stencil-seeded-rtx3050.json`, `...-stencil-seeded-amd.json`,
`...-stencil-gate-rtx5060.json`, `...-stencil-gate-rtx3050.json`,
`...-stencil-gate-amd.json`, `...-stencil-static-unseeded-reject.json`,
`...-stencil-badref-gate-fail.json`, `...-stencil-synthetic-control.json`,
`...-stencil-synthetic-mismatch.json` and the `...-stencil-reject-*.json`
mutation reports. New tests: `stencil_replay_gate_policy`,
`seeded_stencil_bands` and `stencil_replay_rejects_unsupported_capture`
(84 tests).

Capture selector: the proxy was staged over the game's `d3d11.dll`/`dxgi.dll`
with `VULTRA_DRAW_FULL_DIR` and `VULTRA_DXBC_CAPTURE_DIR` set, then filtered
with `VULTRA_DRAW_FULL_REQUIRE_STENCIL=1` and
`VULTRA_DRAW_FULL_REQUIRE_STENCIL_COMPARE=1` (read mask nonzero and a
non-ALWAYS compare on at least one face). `VULTRA_DRAW_FULL_MATCH_SKIP` selects
a later matching draw. The captured draw index is recorded in the manifest; it
varied between runs (e.g. 908/966/1243) because the terminal animation is not
deterministic. The refreshed capture used draw 926 and records
`stencil_read_only=0 sample_mask=4294967295`; the original DXBC files remain
external and are not archived.

### T-119: D3D11 stencil readback self-test

T-118 left one doubt: the game captures were all-zero stencil, so the proxy's
readback path had not been shown to expose a nonzero stencil byte. The new
`--stencil-readback-probe` creates a synthetic `D32_FLOAT_S8X24` texture, clears
depth to 1.0 and stencil to a chosen value, binds the DSV on an immediate
context, and calls the same `CaptureDepthStencil` copy/staging helper used by
the draw proxy. It then checks every texel's stencil byte (offset 4) and depth
word.

```powershell
.\build\bin\vultra_bench.exe --stencil-readback-probe `
  [--stencil-readback-value 0x5A] [--stencil-readback-warp] `
  [--width 1920 --height 1080] [--json <report>]
```

Evidence:

```
0x5A, RTX 5060 hardware: 0 mismatched texels, 0 depth mismatches,
  checksum 0x5488907c86ddc325
0xA5, RTX 5060 hardware: 0 mismatched texels, 0 depth mismatches
0x3C, WARP (Microsoft Basic Render Driver): 0 mismatched texels,
  0 depth mismatches
0x7E, 640x360, RTX 5060: 0 mismatched texels, 0 depth mismatches
```

The probe uses a uniform clear, so it validates the byte offset and the staging
copy, not a game's partial stencil writes. A nonzero stencil change authored by
a game remains the open T-094 gap. Archived reports:
`docs/benchmarks/2026-12-08-stencil-readback-5a.json`,
`...-stencil-readback-a5.json`, `...-stencil-readback-warp.json`,
`...-stencil-readback-640x360.json`.

### T-120: DSV read-only-stencil and sample-mask capture

The T-118 follow-up noted that the proxy recorded the depth read-only flag but
not `D3D11_DSV_READ_ONLY_STENCIL` or the OM sample mask. A read-only stencil
capture would otherwise be replayed as if writes were enabled. The full-draw
manifest and `depth_probe.txt` now record both; `CaptureDepthStencil` reads the
DSV flags and the existing full-draw blend query provides `OMGetBlendState`'s
sample mask. The stencil loader requires `stencil_read_only=0` and
`sample_mask=0xFFFFFFFF`, and the JSON reports both.

A fresh Lethal Company capture (draw 926) records
`read_only_stencil=0 sample_mask=4294967295`; the stencil planes remain
identical and all-zero, and the seeded replay/gate is unchanged. Mutating
`stencil_read_only=1` or `sample_mask=0` is rejected with a specific reason by
`stencil_replay_rejects_unsupported_capture`; 84 tests. This closes the capture
gap for this draw. A multi-sample target is rejected by the loader
(`depth_samples` must be 1); a real game draw with a partial stencil write
remains untested.

### T-121: Synthetic two- to four-target MRT capture and replay

The MRT path uses a controlled probe rather than a game G-buffer. The modified
`vultra_d3d11_app --mrt --mrt-count N` creates N 640x360 `R8G8B8A8_UNORM`
offscreen targets, clears all, binds them together and draws one fullscreen
triangle with an N-output pixel shader:

- target0 = red `(1, 0, 0, 1)`
- target1 = blue `(0, 0, 1, 1)`
- target2 = green `(0, 1, 0, 1)` (3/4 targets)
- target3 = white `(1, 1, 1, 1)` (4 targets)

The proxy captures N slots with `VULTRA_DRAW_FULL_MRT=1`/`2` (two targets),
`=3` or `=4`: `rtv_count=N`, `rtv_before/after.bin`, `rtv1_*` through
`rtv3_*`, per-slot probes and per-slot blend metadata. A mismatched bound count
is refused. The captured after images match the app's own staging readbacks
byte-for-byte. The Vulkan replay creates N color attachments in one render
pass, uploads every before image, draws the matching `mrt_probe.vert/frag`
(two targets) or `mrt_probe_multi.frag` (three/four), copies every attachment
back and compares each independently.

Replay commands:

```powershell
.\build\bin\vultra_bench.exe --translation-mrt-replay `
  --draw-capture-dir <capture> --validation [--draw-replay-control] [--gpus n]
.\build\bin\vultra_bench.exe --translation-mrt-replay-gate `
  --draw-capture-dir <capture> [--gpus n] [--json <report>]
```

Evidence:

```
RTX 5060: 2 targets target0 0x9d121f29b37f2b25, target1 0x459a5e98ca69cb25
          3 targets + target2 0x24ec3681a1754325
          4 targets + target3 0xb3f01229fd7df325
          all 0/230,400 each, every target changed, validation_error_count=0
RTX 3050: same checksums and counts, validation_error_count=0
AMD iGPU: same checksums and counts, validation_error_count=0
Control: 230,400 pixels/target, max delta 255 for 2/3/4 targets
One altered target2 byte (3 targets): 1 pixel, max delta 255, gate exit 3
Missing rtv2 file or slot state: unsupported-capture, gate exit 2
Mismatched capture filter (app 3 targets, MRT=2; app 2 targets, MRT=3): no capture
```

The outputs are pure 0/1 constants so UNORM conversion is exact on all three
GPUs; an earlier 0.25/0.5/0.75 gradient differed by 1 on the AMD iGPU and was
replaced before this evidence. This validates slot-aware capture, per-slot
metadata, N-attachment Vulkan rendering and independent comparison for 2, 3 and
4 targets. It is **not** a real G-buffer translator: no depth, MSAA, per-slot
blending, encoded outputs or game shaders. Next steps and risks are in
`docs/MRT_REPLAY.md`.

A 2026-12-09 search found no existing real-game MRT capture. Subnautica logged
577 draws over 25 seconds with `rtv=1` only; Dying Light exited 53 under direct
launch; Aperture Desk Job (`-dx11`) and Generation Zero stayed alive but
produced no D3D11 log, window or capture. The `VULTRA_DRAW_CAPTURE` log now
includes the bound `rtv=N` count for screening. Real-game MRT remains blocked
on a qualifying 2–4 target capture or approval to hand-translate the game
shader. Derived evidence:
`docs/benchmarks/2026-12-09-real-mrt-capture-search.json`.

Archived reports: `docs/benchmarks/2026-12-08-mrt-replay-rtx5060.json`,
`...-mrt-gate-rtx5060.json`, `...-mrt-gate-rtx3050.json`,
`...-mrt-gate-amd.json`, `...-mrt-replay-control.json`,
`...-mrt-gate-badref-fail.json`, `...-mrt-gate-missing-slot-fail.json`,
`...-mrt-capture-manifest.txt`, the slot probe texts,
`...-mrt-direct-check.txt` (capture-vs-app SHA-256 for both slots),
`...-mrt3-replay-{rtx5060,rtx3050,amd}.json`,
`...-mrt3-gate-{rtx5060,rtx3050,amd}.json`,
`...-mrt3-replay-control.json`, `...-mrt3-gate-badref.json`,
`...-mrt3-gate-missing-slot-fail.json`,
`...-mrt4-replay-{rtx5060,rtx3050,amd}.json`,
`...-mrt4-gate-{rtx5060,rtx3050,amd}.json`,
`...-mrt4-replay-control.json`, `...-mrt4-gate-badref.json`,
`...-mrt3-capture-manifest.txt`, `...-mrt4-capture-manifest.txt`,
`...-mrt3-direct-check.txt`, `...-mrt4-direct-check.txt`,
`...-mrt-filter-controls.json` (app/filter count mismatch rejections),
`...-mrt-synthetic-vs.dxbc`, `...-mrt-synthetic-ps.dxbc`,
`...-mrt-synthetic-multi-ps.dxbc`,
`...-mrt-synthetic-dxbc-manifest.txt` and
`...-mrt-synthetic-multi-dxbc-manifest.txt`. The synthetic DXBC is generated
from the in-repo HLSL and its manifest hashes match the pinned loader pairs.
New tests `mrt_replay_gate_policy`, `mrt_multi_target_gate_policy`,
`mrt_multi_target_report_shape` and
`mrt_replay_rejects_unsupported_capture` (115 tests, 111 at MRT acceptance; the latter also covers
scissor, sample mask, fill, cull, independent-blend, missing slot state and
identical-target mutations).

Review fixes: the before-image transition now includes
`VK_ACCESS_COLOR_ATTACHMENT_READ_BIT`, the proxy filter requires the requested
2/3/4 target count (a mismatched count is not captured), the loader pins
scissor 0 / full sample mask / SOLID fill / no culling / distinct targets, and
slot-1 blend state respects `IndependentBlendEnable`. Review:
`docs/reviews/2026-12-08-agent-10-mrt-replay.md`.

### T-012: Checked external DXBC-to-SPIR-V backend

`vultra_dxbc_spirv` and `vultra::translate::TranslateDxbcToSpirv` wrap an
external `vkd3d-compiler`, `dxbc_compiler`/`dxbc-spirv` process. A backend is
selected from `VULTRA_DXBC_SPIRV_BACKEND` or PATH; a configured missing path
fails closed. Default argument shapes match upstream:
`vkd3d-compiler -b spirv-binary -o <output> <input>` and
`dxbc_compiler <input> --spv <output>`. `VULTRA_DXBC_SPIRV_ARGS` overrides the
arguments with `{input}`, `{output}` and `{profile}` placeholders. Runs use a
configurable timeout (30 s default), a uniquely created temp directory, and
SPIR-V magic/size/version/bound/schema checks.

No backend is installed on this machine. The archived proxy-captured synthetic
DXBC (`0xc24cda9fb6e606e2`) reports `unsupported-backend` (exit 2). The
test-only mock backend reports `translated` with a checked 20-byte SPIR-V
header (exit 0), and a garbage output is rejected as `invalid-output` (exit 3).
The mock results validate process/argument/output plumbing only, not shader
translation. Tests also assert the exact default vkd3d/dxbc argument shapes,
discover each backend name from an isolated PATH, cover timeout, bad SPIR-V
headers, empty output, nonzero exits, CLI output/report writes and colliding
paths; 120 tests. CLI `--output`/`--json` collisions are rejected with exit 2.
Design `docs/DXBC_SPIRV.md`; K-060; evidence
`docs/benchmarks/2026-12-09-dxbc-spirv-*`. Real-game DXBC translation,
semantic validation, pipeline creation, a shader cache and replay integration
remain open. This is not a general bundled translator.

### T-122: Deterministic AFR presentation probe

The first AFR mode is a precomputed, deterministic probe. `--present-afr`
renders a small set of unique frames on alternating GPUs with the existing
integer render shader and a frame-specific seed. Every frame assigned to a
secondary GPU is compared byte-for-byte with the same seed rendered on the
primary GPU; a mismatch or render failure substitutes the primary frame and
counts a fallback. The frame sequence is then presented through the primary
GPU's paced swapchain, and every presented image is read back and validated.
With one usable GPU the probe explicitly reports `single_gpu_fallback=true`.

Commands:

```powershell
.\build\bin\vultra_bench.exe --present-afr --gpus 0,1 `
  --width 1280 --height 720 --frames 60 --fps 30 `
  --afr-unique-frames 4 --json <report>
.\build\bin\vultra_bench.exe --present-afr --gpus 0,1 `
  --frames 15 --fps 30 --afr-unique-frames 3 --afr-force-fallback `
  --json <fallback-report>
```

Evidence:

```
RTX 5060 + RTX 3050: 60/60 presented and validated, 0 readback mismatches,
  unique frame GPUs 0,1,0,1, 0 fallbacks, 30.00 fps, p95 paced 33.084 ms
RTX 5060 + AMD iGPU: 30/30, 0 mismatches, 0 fallbacks
RTX 3050 + AMD iGPU: 30/30, 0 mismatches, 0 fallbacks
Single RTX 5060: 30/30, single_gpu_fallback=true, outcome
  afr-loop-validated-single-gpu
Forced fallback, RTX 5060+3050: 15/15 validated, 1 fallback,
  assigned GPUs 0,1,0, effective GPUs 0,0,0, outcome
  afr-loop-validated-with-fallback
```

The probe validates alternating-GPU execution, primary-reference equivalence,
fallback substitution, frame ordering, paced presentation and per-frame
readback validation. It is **not** live game AFR: frames are precomputed
before presentation, cross-GPU output is host-staged through the primary
swapchain, and there is no temporal-effect detection, concurrent submission,
zero-copy interop or in-game integration. SFR remains the existing synthetic
distributed-render benchmark. Archived reports:
`docs/benchmarks/2026-12-08-afr-rtx5060-rtx3050.json`,
`...-afr-rtx5060-amd.json`, `...-afr-rtx3050-amd.json`,
`...-afr-single-gpu-fallback.json` and `...-afr-forced-fallback.json`. The
assignment is `frame % gpu_count`, so N GPUs are accepted by construction, but
only two-GPU pairs are validated. The forced control requires at least two GPUs
and two unique frames. `base_checksum` is the first unique frame; all unique
frame checksums are in `afr_frame_checksums`, assigned GPUs in
`afr_frame_gpu`/`afr_frame_assigned_gpu`, and post-fallback GPUs in
`afr_frame_effective_gpu`. New test `afr_frame_assignment` (87 tests). Review:
`docs/reviews/2026-12-08-agent-10-afr-probe.md`; the forced-fallback control
closes its Medium.

### T-123: Captured-frame AFR with a temporal guard

T-123 moves AFR from synthetic frames to real consecutive Present frames. The
DXGI swapchain proxy writes a bounded sequence when
`VULTRA_PROXY_CAPTURE_DIR` is set (with `VULTRA_PROXY_CAPTURE_FRAMES`, default
8) while preserving the existing per-Present checksum log. Frames are stored as
packed RGBA8/BGRA8 and the original game frames remain external.

Capture setup:

```powershell
$env:VULTRA_PROXY_CAPTURE_DIR = "$env:TEMP\vultra-frames-20mtd"
$env:VULTRA_PROXY_CAPTURE_FRAMES = "16"
# stage vultra_d3d11_proxy.dll as d3d11.dll and vultra_dxgi_proxy.dll as dxgi.dll,
# launch the game, then remove the staged proxies
```

The 20MTD sequence used here is 16 frames of 1920x1080 RGBA8. Pairwise
statistics: maximum 0.68% of pixels changed, maximum channel delta 178, mean
channel delta 0.056. The conservative temporal guard (defaults: 25% changed
pixels, 192 max delta) therefore accepts the sequence. A detector-triggering
threshold (`--captured-afr-max-delta 100`) and a forced control both select the
primary-only fallback.

Replay commands:

```powershell
.\build\bin\vultra_bench.exe --present-captured-afr `
  --frame-capture-dir <capture> --gpus 0,1 --frames 16 --fps 30 --json <report>
.\build\bin\vultra_bench.exe --present-captured-afr `
  --frame-capture-dir <capture> --gpus 0,1 --frames 16 --fps 30 `
  --captured-afr-force-fallback --json <fallback-report>
```

Evidence:

```
RTX 5060 + RTX 3050: 16/16 presented and validated, alternating GPUs 0,1,
  0 readback mismatches, 30.00 fps, p95 paced 32.793 ms
RTX 5060 + AMD iGPU: 16/16, 0 mismatches, temporal-compatible
Forced temporal fallback: 16/16, effective GPU 0 only, 0 mismatches
Max-delta 100 threshold: 16/16, temporal fallback, 0 mismatches
Forced GPU round-trip fallback: 8/16 frames substituted, effective GPU 0,
  16/16 validated, 0 mismatches
Single RTX 5060: 16/16, outcome captured-afr-single-gpu
```

p95 pacing is a single-run value; the archived controls varied from 32.8 to
38.8 ms.

The loader requires contiguous frame indices from zero, `frame_NNNN.bin` names
matching the index and nonzero manifest checksums that match the stored bytes;
malformed lines, missing files and partial loads are rejected. A `0,2`
manifest, a `0xdeadbeef` checksum and a two-frame manifest whose second
checksum is wrong all exit 3 with a specific error. A one-frame sequence reports
`captured-afr-single-gpu` instead of claiming AFR. `--captured-afr-force-gpu-fallback`
fails every secondary round-trip: 8/16 frames are substituted, effective GPU 0,
16/16 validated, outcome `captured-afr-gpu-fallback`. The control refuses a
single-GPU run (exit 3, `captured-afr-failed`) instead of silently doing nothing.

`CapturedAfrToJson`/the loop report records the temporal metrics and thresholds,
capture directory, force flags, single-GPU fallback reason, assigned and
effective GPU per frame, fallback flags and frame checksums. The capture manifest (metadata and checksums only) is archived as
`docs/benchmarks/2026-12-08-captured-afr-real-frames-manifest.txt`; the raw
game frames are not committed. New tests `captured_frame_temporal_metrics` and
`captured_frame_sequence_load` (89 tests).

Scope: offline captured-frame AFR with host-staged uploads. The per-GPU
"execution" is an upload/copy/readback round-trip, not a shader re-render; the
temporal guard is a pixel-change heuristic, not TAA/motion-vector or game-state
analysis. It is not live in-game AFR and does not cover concurrent submission or
zero-copy interop.

### T-016: Scheduler cost model and hysteresis

`vultra_bench --scheduler-plan` evaluates the transfer-aware model without
executing GPU work. Calibration comes from the archived 1080p render benchmark
and Bridge host-transfer reports: RTX 5060 1065 rows/ms and 15031 MiB/s
readback; RTX 3050 419 rows/ms and 5425 MiB/s readback. Link latency is
0.15/0.25 ms and distributed composition is 0.33 ms.

| Case | Target | Single (ms) | Distributed (ms) | Improvement | Selected |
|---|---|---:|---:|---:|---|
| 1080p, 1080 rows | balanced | 1.740 | 1.773 | -1.9% | single GPU |
| 4K-scale, 2160 rows, 2x work | max-fps | 5.798 | 4.674 | +19.4% | distributed |
| 4K-scale, 2160 rows, 2x work | low-power | 6.361 | 5.144 | +19.1% | single GPU |
| 4K-scale, RTX 5060 + AMD iGPU (inferred) | balanced | 6.361 | 7.670 | -20.6% | single GPU |

The 1080p result agrees in direction with the measured distributed render
benchmark, which was slower than single GPU (0.88x): the model predicts a small
loss and keeps the single-GPU plan. The 4K rows are a synthetic scaling of the
measured 1080p rates, not a measured 4K run. The low-power target rejects the
same 19.1% gain because its policy threshold is 25%.

The AMD iGPU throughput of 27.4 rows/ms is inferred from the three-GPU
quick-run weights after removing the 5% `WeightsFromThroughput` floor (the
weights are post-floor outputs, not raw shares; anchoring to the RTX 3050 gives
~26.5). With that calibration the AMD tile is the critical path: 93 rows take
7.340 ms (6.788 compute + 0.501 transfer + 0.05 sync), already slower than the
6.361 ms single-GPU plan. Composition adds 0.33 ms; without it the plan is still
15.4% slower. The model selects single GPU (6.361 vs 7.670 ms, -20.6%). An
explicit-primary control with `--gpus 2,0` keeps the RTX 5060 primary
(`--scheduler-primary 0`, 6.361 ms single) instead of letting the first
calibration entry silently choose the AMD iGPU (163.803 ms single).

A 120-frame simulated workload trace with +/-90% work variation, a 25-frame
cooldown and a 3-frame confirmation requirement switches four times (frames 4,
37, 65, 97), always after three confirmations, with 25-evaluation cooldowns
after each switch (22 for the final switch before the trace ends).

Evidence: `docs/benchmarks/2026-12-08-scheduler-plan-{1080p-measured,4k-max-fps,4k-low-power,4k-rtx5060-amd,hysteresis,primary-reorder-5060,primary-reorder-amd}.json`.
The reproduction commands write to `%TEMP%`; the archived files are references,
not overwrite targets.

```powershell
# 1080p balanced
.\build\bin\vultra_bench.exe --scheduler-plan --gpus 0,1 --scheduler-throughput 1065,419 --scheduler-link 15031,5425 --scheduler-latency 0.15,0.25 --scheduler-total-rows 1080 --scheduler-output-mib-per-row 0.0073242 --scheduler-work-per-row 1 --scheduler-compose-ms 0.33 --scheduler-frames 60 --scheduler-work-variation 0.15 --scheduler-target balanced --json "$env:TEMP\scheduler-plan-1080p-measured.json"
# 4K-scale max-fps
.\build\bin\vultra_bench.exe --scheduler-plan --gpus 0,1 --scheduler-throughput 1065,419 --scheduler-link 15031,5425 --scheduler-latency 0.15,0.25 --scheduler-total-rows 2160 --scheduler-output-mib-per-row 0.014648 --scheduler-work-per-row 2 --scheduler-compose-ms 0.33 --scheduler-frames 120 --scheduler-work-variation 0.6 --scheduler-target max-fps --json "$env:TEMP\scheduler-plan-4k-max-fps.json"
# 4K-scale low-power
.\build\bin\vultra_bench.exe --scheduler-plan --gpus 0,1 --scheduler-throughput 1065,419 --scheduler-link 15031,5425 --scheduler-latency 0.15,0.25 --scheduler-total-rows 2160 --scheduler-output-mib-per-row 0.014648 --scheduler-work-per-row 2 --scheduler-compose-ms 0.33 --scheduler-frames 30 --scheduler-work-variation 0.1 --scheduler-target low-power --json "$env:TEMP\scheduler-plan-4k-low-power.json"
# 4K-scale RTX 5060 + AMD (inferred 27.4 rows/ms)
.\build\bin\vultra_bench.exe --scheduler-plan --gpus 0,2 --scheduler-throughput 1065,27.4 --scheduler-link 15031,5419 --scheduler-latency 0.15,0.25 --scheduler-total-rows 2160 --scheduler-output-mib-per-row 0.014648 --scheduler-work-per-row 2 --scheduler-compose-ms 0.33 --scheduler-frames 120 --scheduler-work-variation 0.3 --scheduler-target balanced --json "$env:TEMP\scheduler-plan-4k-rtx5060-amd.json"
# hysteresis
.\build\bin\vultra_bench.exe --scheduler-plan --gpus 0,1 --scheduler-throughput 1065,419 --scheduler-link 15031,5425 --scheduler-latency 0.15,0.25 --scheduler-total-rows 2160 --scheduler-output-mib-per-row 0.001 --scheduler-work-per-row 2 --scheduler-compose-ms 0.8 --scheduler-frames 120 --scheduler-work-variation 0.9 --scheduler-target max-fps --scheduler-cooldown 25 --scheduler-confirm-frames 3 --json "$env:TEMP\scheduler-plan-hysteresis.json"
```

Design: `docs/SCHEDULER_COST_MODEL.md`. New tests
`scheduler_transfer_aware_weights`, `scheduler_cost_model_distributes_compute_bound`,
`scheduler_cost_model_transfer_bound_single_gpu`, `scheduler_targets_change_threshold`,
`scheduler_explicit_primary`, `scheduler_assignments_use_device_labels`,
`scheduler_target_scales`, `scheduler_zero_output_charges_latency`,
`scheduler_adaptive_hysteresis_and_cooldown`,
`scheduler_cost_model_rejects_invalid`, `scheduler_plan_is_deterministic` and
`scheduler_target_names`, `report_scheduler_json_and_enforced_skip`, `benchmark_gpu_index_validation` and `cli_rejects_out_of_range_scheduler_gpu` (104 tests).

Scope: deterministic planning only. Throughput and link rates are supplied
inputs; no GPU work is executed. The simulator uses a sine workload, not a game
trace. T-016a adds opt-in render-benchmark integration; the compute benchmark and
runtime do not use the model. It does not consume live frame times, deadlines,
utilization, VRAM, queue availability, power or temperature.

### T-016a: Render-benchmark scheduler integration (experimental)

`--benchmark render --scheduler-cost-model` calibrates compute at the actual
layer/pass depth, measures each GPU's GPU-to-host-visible copy rate for the
calibration tile, and evaluates the scheduler before distributing. `--scheduler-link`
can override the measured rates; `--scheduler-enforce` skips distribution when
the model selects single. The render JSON records a `scheduler` object with the
predicted single/distributed times, improvement, reason, primary GPU, GPU
indices, link rates and measured latencies.

| Case | Model single | Model distributed | Predicted | Actual single | Actual multi | Speedup | Result |
|---|---:|---:|---:|---:|---:|---:|---|
| 1080p, measured links | 6.138 ms | 5.067 ms | +17.5% | 6.453 ms | 7.251 ms | 0.89x | distributed selected, measured slower |
| 4K, measured links | 25.084 ms | 18.563 ms | +26.0% | 25.662 ms | 27.610 ms | 0.93x | distributed selected, measured slower |
| 1080p, forced 50 MiB/s link | 6.363 ms | 8.845 ms | -39.0% | 6.677 ms | skipped | 1.00x | enforced single, exit 0 |

Single-GPU predictions were close (1080p -4.9%, 4K -2.3%); distributed estimates
were low by 30.1% and 32.8%, so the model overstated the benefit and selected
distribution in both cases even though both measured runs were slower. Earlier
runs varied with the measured link state, which is exactly why enforcement stays
opt-in. The default is **off**; `--scheduler-enforce` is an explicit experiment.
Composition/serialization is a fixed 0.33 ms input and is not yet calibrated
(T-016b).

```powershell
.\build\bin\vultra_bench.exe --benchmark render --width 1920 --height 1080 --iterations 3 --gpus 0,1 --scheduler-cost-model --scheduler-target balanced --json "$env:TEMP\render-scheduler-1080p.json"
.\build\bin\vultra_bench.exe --benchmark render --width 3840 --height 2160 --iterations 3 --gpus 0,1 --scheduler-cost-model --scheduler-target balanced --json "$env:TEMP\render-scheduler-4k.json"
.\build\bin\vultra_bench.exe --benchmark render --width 1920 --height 1080 --iterations 3 --gpus 0,1 --scheduler-cost-model --scheduler-enforce --scheduler-link 15031,50 --scheduler-latency 0.15,0.25 --json "$env:TEMP\render-scheduler-enforce.json"
```

Evidence: `docs/benchmarks/2026-12-08-render-scheduler-{1080p-measured,4k-measured,1080p-enforce-slow-link}.json`.
Render only; the compute benchmark and runtime do not use the model. The
enforced single result is `distributed-skipped-scheduler` with exact single-GPU
output validation and exit 0.

### T-014: Steam library discovery

`vultra_bench --scan-steam` reads the Steam root from
`HKCU\Software\Valve\Steam\SteamPath` (HKLM fallback), parses
`steamapps/libraryfolders.vdf`, and enumerates `appmanifest_*.acf` entries. It
skips manifests without `appid`/`name`/`installdir`, entries whose `StateFlags`
does not include installed (4), unsafe/empty install directories, missing
install directories and installs without a launchable executable. Executable
selection combines game-name/substring/acronym matching, Windows version
`ProductName`, utility-name penalties and a mild size preference; unrelated
helpers and installers are rejected when no plausible game binary remains.

Real scan on this machine: **3 libraries, 66 manifests, 61 apps with an
executable, 56 unique executable candidates, 5 shared executables and 10 warnings**.
20 Minutes Till Dawn, ATLYSS and Aperture (`game/bin/win64/deskjob.exe`, depth 3)
resolved correctly, as did the previously wrong Black Mesa (`bms.exe`), Portal 2
Community Edition (`p2ce.exe`), Subnautica: Below Zero (`SubnauticaZero.exe`),
Wallpaper Engine (`wallpaper64.exe`), SteamVR (`vrmonitor.exe`) and Satisfactory
(`FactoryGameSteam.exe` instead of its 28 MB crash reporter). Warnings are
3 missing install directories, 5 apps sharing an executable with another app
(HL2 episodes/Lost Coast, VR mods) and 2 installs with no launchable game binary
(Steamworks redistributable, tModLoader's .NET-only install).

The launcher adds a "Scan Steam library" button that discovers, imports as
profiles idempotently, refreshes the library and reports the count. The raw scan
report is written to `%TEMP%`; the archived
`docs/benchmarks/2026-12-08-steam-library-scan-summary.json` omits local paths.

Synthetic tests cover two library roots, installed/uninstalled manifests, missing
executables, unsafe/empty install dirs, invalid StateFlags, shared executables,
a Unicode install path, a forward-slash duplicate profile and malformed VDF;
105 tests.

Scope: Steam only. GOG/Epic manifests, storefront launch URIs, artwork,
automatic profile regeneration and launcher UI automation remain T-014a. The
executable heuristic can still import a non-game application that ships a
plausible `.exe`; users can remove or edit profiles.

### T-124: Instanced draw capture and replay

The immediate `DrawInstanced`, `DrawIndexedInstanced`,
`DrawIndexedInstancedIndirect` and `DrawInstancedIndirect` hooks capture full
draws. The non-indexed manifest records `type=DrawInstanced`, six vertices,
three instances and a 640x360 RGBA8 RTV; the indexed mode records
`type=DrawIndexedInstanced`, six R16 indices (`ib.bin`, 12 bytes) and the same
six vertices/three instances; the indexed indirect mode records
`type=DrawIndexedInstancedIndirect`, the same indices and a 20-byte
`indirect_args.bin` (`{6,3,0,0,0}`); the non-indexed indirect mode records
`type=DrawInstancedIndirect` and a 16-byte `indirect_args.bin` (`{6,3,0,0}`),
both with `indirect=1`. All app modes produce three non-overlapping quads with
`SV_InstanceID` offsets and flat red/green/blue output; no constant buffer,
texture, depth or blending is involved. `VULTRA_DRAW_FULL_MIN_INSTANCES` filters
captures by the instance count read from the argument buffer for indirect
draws.

`--translation-instanced-replay` maps them to `vkCmdDraw(6,3,0,0)`,
`vkCmdDrawIndexed(6,3,0,0,0)`, `vkCmdDrawIndexedIndirect(...,20)` or
`vkCmdDrawIndirect(...,16)` with a zero-based instance index. All are byte-exact
on every GPU:

| Mode / Replay GPU | Checksum | Mismatched pixels | Max delta |
|---|---|---:|---:|
| DrawInstanced: RTX 5060 / 3050 / AMD | `0xb4475d7c25a9e625` | 0 / 230,400 | 0 |
| DrawIndexedInstanced: RTX 5060 / 3050 / AMD | `0xb4475d7c25a9e625` | 0 / 230,400 | 0 |
| DrawIndexedInstancedIndirect: RTX 5060 / 3050 / AMD | `0xb4475d7c25a9e625` | 0 / 230,400 | 0 |
| DrawInstancedIndirect: RTX 5060 / 3050 / AMD | `0xb4475d7c25a9e625` | 0 / 230,400 | 0 |

Controls: instance count 2 mismatches 43,200 pixels (max 255, exit 3) in all
four modes; for indirect modes the override patches the uploaded argument
buffer. Mutating `indexCount` to 3 in the indexed indirect args mismatches
64,800 pixels; mutating `vertexCount` to 3 in the non-indexed indirect args also
mismatches 64,800 pixels (both max 255, exit 3). Starting at instance 1 is an
equivalence control (0 mismatches, exit 0): D3D `SV_InstanceID` is zero-based
and the probe has no per-instance inputs, so the Vulkan shader subtracts a
push-constant base from `gl_InstanceIndex`; for indirect draws
`drawIndirectFirstInstance` is enabled where supported so the test also checks
`firstInstance`.

Evidence: `docs/benchmarks/2026-12-08-instanced-replay-{5060,3050,amd,control-instances2,control-start-equivalence}.json`,
`...-indexed-{5060,3050,amd,control-instances2,control-start-equivalence}.json`,
`...-indirect-{5060,3050,amd,control-instances2,control-index3,control-start-equivalence}.json`,
`...-indirect-vertices-{5060,3050,amd,control-instances2,control-vertices3,control-start-equivalence}.json`,
and the synthetic manifests `...-manifest.txt` / `...-indexed-manifest.txt` /
`...-indirect-manifest.txt` / `...-indirect-vertices-manifest.txt`.
Design `docs/INSTANCED_REPLAY.md`. Scope: synthetic instanced probes only;
multiple indirect argument records, arbitrary/per-instance index buffers,
depth/blend/MSAA and real-game captures remain open (T-094/T-095).

## Deferred-context draw capture (T-095)

Status: experimental, accepted by independent review
(`docs/reviews/2026-12-09-agent-10-deferred-context-t095.md`); synthetic probe
only. Run on 2026-12-09 on the installed
NVIDIA GeForce RTX 5060 (feature level 11_1) with the staged opt-in D3D11/DXGI
proxies. No game process was involved.

Command:

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\verify-deferred-capture.ps1 `
  -EvidenceDir docs\benchmarks\2026-12-09-t095-deferred-capture
```

The standalone app records a `DrawIndexed` (3 indices, stride 28, 64x64 RGBA8,
one 4x4 RGBA8 SRV) on a deferred context, finishes the command list,
executes an unrelated decoy command list first, then executes the recording
list. The capture uses blend-factor state `src_blend=14`, `dest_blend=15`,
operations ADD, `src_blend_alpha=2`, `dest_blend_alpha=1`, blend factor
`0.25,0.5,0.75,1.0`, write mask 15 and no depth.

Results:

- 65/65 assertions passed in the verification script; app exit code 0. The
  probe releases the app's deferred-context reference after
  `FinishCommandList` and before `ExecuteCommandList`; the capture keeps the
  context alive and still completes, covering the context-lifetime case.
- The decoy command list did not create `manifest.txt` or
  `deferred_status.txt`; only the recording list did. This validates the
  `FinishCommandList`/`ExecuteCommandList` association.
- `deferred_status.txt`:
  `draw_index=0 finished=1 executed=1 blend=1 src_blend=14 dest_blend=15 blend_op=1 blend_factor=0.250,0.500,0.750,1.000 constant_buffers=2`.
- `vs_cb0.bin` and `ps_cb0.bin` are 16 bytes each and byte-equal to the expected
  tint `{1.0, 0.0, 1.0, 1.0}` (little-endian `00 00 80 3F 00 00 00 00
  00 00 80 3F 00 00 80 3F`).
- `vb.bin` is 84 bytes, `ib.bin` 6 bytes, `texture.bin` 64 bytes,
  `rtv_before.bin` and `rtv_after.bin` 16,384 bytes each.
- Centre pixel: `rtv_before=(0,0,0,255)`, `rtv_after=(64,0,191,255)`,
  target readback `(64,0,191,255)`. This is the expected per-channel
  `BLEND_FACTOR`/`INV_BLEND_FACTOR` result on the black clear.
- Manifest records the full blend state, including the independent-blend flag
  (0), second-target fields, sample mask `4294967295`, scissor state, sampler
  and input-layout elements.
- `vultra_bench --translation-vgir` loads the deferred capture with
  `valid=true` and emits `pass0` reading `vb0`, `ib0`, `cb_vs_0`, `cb_ps_0`,
  `srv0` and `rtv0`. This proves structural compatibility with the existing
  manifest/loader; it is not a Vulkan replay.

Evidence: `docs/benchmarks/2026-12-09-t095-deferred-capture/` (`summary.txt`,
`capture/`, `out/`, `draw.log`). Unit tests: 126/126; CTest 1/1.

Immediate-path regression sanity after the per-vtable refactor: running the
default 256x256 `vultra_d3d11_app` through the same staged proxies captured
`Draw` (3 vertices, stride 12) with `manifest.txt`, `vb.bin`, `vs_cb0.bin`,
`ps_cb0.bin`, `rtv_before.bin` and `rtv_after.bin`; the draw log shows
`install immediate`, five immediate draws and a `draw-hooks-repatched` event
when the runtime restored an entry.

Not measured or supported: real-game deferred captures, more than vertex-buffer
slot 0, deferred instanced/indirect draws, depth/stencil resource replay, a
command list discarded without execution, a context destroyed before
`FinishCommandList`, or non-NVIDIA runtimes. A deferred capture is not yet
replayed through the Vulkan path. See `docs/DEFERRED_CAPTURE.md` and K-062.

## Portable package (T-019)

`scripts/package.ps1 -Configuration Release` builds and stages a portable
Windows x64 zip. Verified output:

```
package=artifacts\Vultra-0.1.0-win64.zip
version=0.1.0
bytes=2402321
sha256=67C8167EDAC6B6117DD99EB427A4E0B93369397B7625E0A3E002DB8A18BD318E
files=12
```

The archive contains the launcher, benchmark CLI, DXBC-to-SPIR-V CLI, live
helper, three opt-in proxy DLLs, synthetic D3D11 test app, README, licenses,
CHANGELOG, packaging doc and a `package-manifest.json` with per-file SHA-256
hashes (12 payload files plus the manifest itself). All packaged targets use the
static MSVC runtime; `dumpbin /dependents` shows no MSVCP/VCRUNTIME imports. The
extracted `vultra_bench --list-gpus` ran successfully. No MSI, code
signing, auto-update, uninstaller or runtime version management is implemented;
see `docs/PACKAGING.md` and T-019.

## How to reproduce

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\build.ps1 -Configuration Release
.\build\bin\vultra_tests.exe
.\build\bin\vultra_bench.exe --list-gpus
.\build\bin\vultra_bench.exe --translation-draw-replay --draw-capture-dir <capture> --validation
.\build\bin\vultra_bench.exe --translation-depth-replay-gate --draw-capture-dir <capture>
.\build\bin\vultra_bench.exe --translation-stencil-replay --draw-capture-dir <capture> --stencil-replay-seed --validation
.\build\bin\vultra_bench.exe --translation-stencil-replay-gate --draw-capture-dir <capture> --stencil-replay-seed
.\build\bin\vultra_bench.exe --stencil-readback-probe --stencil-readback-value 0x5A
.\build\bin\vultra_bench.exe --translation-vgir --draw-capture-dir <capture>
.\build\bin\vultra_bench.exe --benchmark all --width 1920 --height 1080 --iterations 5
.\build\bin\vultra_bench.exe --benchmark all --width 3840 --height 2160 --iterations 5
.\build\bin\vultra_bench.exe --bridge-host --gpus 1,2 --iterations 5 --validation
.\build\bin\vultra_bench.exe --bridge-host-memory --gpus 1,2 --iterations 5 --validation
.\build\bin\vultra_bench.exe --bridge-peer-d3d12 --gpus 1,2 --iterations 5 --validation
.\build\bin\vultra_bench.exe --bridge-peer-vram --gpus 1,0 --iterations 5
powershell -ExecutionPolicy Bypass -File .\scripts\verify-deferred-capture.ps1 -EvidenceDir <dir>
.\build\bin\Vultra.exe
```

Benchmark reports are written under `%LOCALAPPDATA%\Vultra\benchmarks\` when
`--json` is not supplied. Reports archived here are unmodified copies of those
files; they include host name, GPU UUIDs, driver versions, build ID, workload
identity, GPU usability/participation and per-iteration samples.

`ctest` is bundled with Visual Studio's CMake and may not be on `PATH`; use
`"C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe" --test-dir .\build --output-on-failure -C Release`.

## Not measured yet

- True peer-VRAM transfer. CUDA reports no peer access between the installed
  NVIDIA GPUs and there is no NVLink; D3D12 cross-adapter sharing is
  system-memory-backed. No peer-VRAM path is available on this machine (T-045).
- Presenting translated game frames or intercepting a game's swapchain.
- Exact cross-vendor replay. The BC1 sprite and depth-tested background are
  byte-exact on RTX 5060 and RTX 3050, but the AMD iGPU differs by 2,568
  pixels/max 4 and 5,731 pixels/max 1 (T-113). A real-game stencil change is
  still unobserved; T-118 validates the captured EQUAL/ZERO state with seeded
  bands, not game-authored stencil contents. T-119 verifies the D3D11 readback
  sees a synthetic nonzero uniform stencil. Depth-write replay is exercised by
  T-117.
- Live in-game AFR, TAA/motion-vector temporal detection, concurrent GPU
  submission and zero-copy cross-GPU presentation. T-122 covers deterministic
  synthetic frames; T-123 covers offline captured real frames with a
  conservative pixel-change guard.
- Transfer-aware scheduling is not integrated: the benchmark planner still uses
  compute-only weights. The T-016 model exists; T-016a tracks wiring it in.
- Real-game MRT/G-buffer replay. T-121 covers only the synthetic 2/3/4-target
  probe; per-slot blending, MSAA, depth, encoded outputs and game shaders are
  untested.
- Any game or translation layer.
- 4K/full-suite cross-vendor validation; only the quick 3-GPU run is measured.
- 4+ GPUs, discrete AMD/Intel, eGPU or hybrid laptop configurations.
- Power, clocks, temperature and fan data.

## Launcher GPU selection (T-134, 2026-12-10)

The launcher now exposes a persisted per-device selection so an integrated GPU
can be excluded from Vultra work. On this machine (RTX 5060, RTX 3050, AMD
Radeon iGPU), `--gpus 0,1 --quick` with GPU 2 excluded produced
`all_valid=true`, `distributed_validated=true`, compute
`0x81c061fa84190959`, render `0xc0bf72ab99d4366b` and zero mismatched pixels;
the report marks GPU 2 `selected=false`/`participated=false`. A single selected
GPU (`--gpus 1 --single-only`) reports `single-gpu-only` for both workloads with
only GPU 1 participating; a stale `selected_gpus=[99]` selects nothing, shows
"No GPU selected", and the bridge button refuses with "Select at least two
usable GPUs" without launching a child. A seeded real launcher smoke reported
`3 Vulkan device(s), 3 usable for benchmarking, 2 selected` and
`gpu_selected=[0,1]`. 145 unit tests, CTest 3/3. This controls
benchmark/bridge child processes only; games still launch unmodified. Evidence:
`docs/benchmarks/2026-12-10-gpu-selection/`.

## Aperture Desk Job 4x MSAA sRGB capture/preflight (T-135, 2026-12-10)

Aperture's swapchain is 4x MSAA `R8G8B8A8_UNORM_SRGB` (format 29). The old
capture path created a multisampled staging texture and failed with
`E_INVALIDARG`; the proxy now resolves into a single-sample texture first.
Clean build `2026-12-10T13:42:04Z 26a05ec9144c` captured 12 frames at 1280x720
with 0 capture errors, first/last checksums
`0xd395e456e4e72325`/`0x3f6f41105ca8d063`. A full draw-10 capture has
`rtv_samples=4`, full-target scissor and the expected VS/PS pair. The opt-in
live preflight calls `ResolveSubresource` on the 4x sRGB RTV and obtains a
shared handle; resolved contents are not read back or validated. This game's
device rejects NT-handle + keyed-mutex texture creation at create-texture, so the legacy KMT handle path succeeds
(`resolved-legacy width=1280 height=720 format=29 samples=4`, RTX 5060 LUID
`00000000:000104dd`). The non-MSAA synthetic app capture still validates. The
test-only preflight uses global draw ordinal 10; normal per-frame replacement
is unchanged. No Vulkan import, sprite replacement, final presented-frame
comparison, cross-vendor coverage or synthetic MSAA regression test. 146 tests;
CTest 2/3 in this environment because Smart App Control blocks an unsigned addon
test DLL. Evidence:
`docs/benchmarks/2026-12-10-aperture-msaa-preflight/`.

ABI 10 adds `VultraLiveRenderProbeColorKmt`. The preflight reads the resolved
D3D11 sRGB texture back, imports the legacy KMT color into Vulkan, copies it to
a host-visible buffer and compares the four-word checksum:
`match=1`, `56bf7d97,36a2a9e2,166ed019,983f19f9`, 0 Vulkan validation errors.
This proves Vulkan import/readback of the live resolve; the Aperture sprite is
not yet rendered into the imported image or written back. Clean build
`acc052391138`; the helper was staged next to the game because Smart App Control
blocks loading the new unsigned helper from the repository path. The clean test
binary is blocked by the same policy. 146 unit tests pass; the live-shared
harness validates ABI 10 with validation enabled (checksum/reference match,
0 errors). Evidence:
`docs/benchmarks/2026-12-10-aperture-color-import/`.

Increment 3 adds live sprite replacement. The helper replays the captured
Aperture sprite, uploads the rendered sRGB pixels into the KMT texture, and the
proxy resolves the real post-draw 4x MSAA RTV as a reference. On clean-build
code (dirty id `e05c0d8f2880`, source `cb04161`) the log shows
`aperture-sprite=match=1` with identical checksums
`56bf7d97,36a2a9e2,166ed019,983f19f9`, then `aperture-sprite=replaced`, with 0
Vulkan validation errors. Mismatch/helper/readback/blit failures discard the
replacement. The original increment did not read the final RTV after the blit;
one draw/title/adapter. Evidence:
`docs/benchmarks/2026-12-10-aperture-sprite-replace/`.

The review-fix verification resolves and reads the target after the blit. With
the real 4x MSAA target cleared to magenta, the poison readback confirms the
clear changed the checksum (`poison=1 changed=1
checksum=58cb8c61,f8316c25,aa753065,1b69edd2`), and the post-blit resolve
matches the sprite checksum (`post-blit-match=1`, post=sprite=
`56bf7d97,36a2a9e2,166ed019,983f19f9`), proving the blit wrote the target; a
forced wrong-sprite run logs `match=0`/`discarded-mismatch`. The executed
`4d24f50` build restored the state it changed (RTVs/DSV, VS/PS/GS/HS/DS
shaders and class instances, predication, IA/OM/RS state, PS SRV slot 0,
viewports/scissors) and preserved UAV slots at or above the new RTV count with
`D3D11_KEEP_UNORDERED_ACCESS_VIEWS`; round-2 review found that KEEP does not
preserve UAV slots below `NumRTVs`. The final source therefore removes both
`OMSetRenderTargetsAndUnorderedAccessViews` calls: `BlitColorTextureToRtv`
requires the target to be the sole bound RTV and fails closed otherwise, draws
with the existing OM state, and disables depth with a temporary depth-stencil
state. The post-blit sentinel is selected from eight solid colors so its CPU
checksum differs from the sprite checksum; `post_match` also requires
`post_checksum != verify_checksum`, and the helper logs
`discarded-verify-sentinel-ambiguous` if every candidate collides. The
post-blit resolve uses a pre-cleared verification texture (reused, not freshly
allocated), and the first KMT barrier uses `UNDEFINED`. Replay validation is
gated and logged, non-coherent uploads are flushed, and replay/import require
the same adapter LUID. The last clean-build execution of these controls was
`2026-12-10T16:20:33Z 403bec4a53d4`; the H1 follow-up was re-run on a
source-identical build (`2026-12-10T16:55:10Z 273459ebb2fd-dirty`, source
`4d24f50`) because Smart App Control blocked executing the clean `4d24f50`
rebuild. 149 tests passed on that same-source build; both runs had 0 Vulkan
validation errors. The final round-2 source has 153 tests. The live-run build
passed 151/151, including the FL11.0, 0-RTV/UAV-slot-0 and zero-viewport/scissor
WARP checks; the later `aperture_sprite_blit_rejects_non_slot_zero_states` test
adds multiple-RTV, sole-RTV-at-slot-1 and UAV-slot-3 coverage. Every Aperture
test passes. The truth-table build runs 149/153 because Smart App Control blocks
four freshly linked binaries (`vultra_dxbc_spirv.exe` for two CLI tests,
`vultra_d3d11_proxy.dll`/staged copy for two proxy tests); the pre-truth-table
binary passed 152/0 on a rerun. These are environment blocks, not assertion
failures.

The no-rebind/sentinel path was then executed live on the same source (build
`2026-12-10T18:08:07Z 23acff5e58cc-dirty`; the working-tree changes were
committed unchanged as `4743784` immediately after link). Normal and poison
runs both reported `match=1`/`replaced` with `post-blit-match=1`; the poison
clear changed the target (`poison=1 changed=1
checksum=58cb8c61,f8316c25,aa753065,1b69edd2`) and the post-blit resolve
returned `56bf7d97,36a2a9e2,166ed019,983f19f9`; a forced wrong-sprite run
reported `match=0`/`discarded-mismatch`. All three helper logs show
`control=0/1 validation_enabled=1 messenger=1 validation_errors=0`, and all
three benchmark reports show 0 capture errors with the same frame checksums.
The sprite draw logs one non-null RTV (`rtv=1`); the successful `replaced`
outcome confirms the blit's slot-0 sole-RTV check passed, and the
next draw is index 11 (the blit adds no draw ordinal). This run does not bind a
live OM UAV, so UAV preservation is structural plus the WARP 0-RTV/UAV-slot-0
test, not observed live; one title/draw/adapter, no cross-vendor coverage.
Evidence: `docs/benchmarks/2026-12-10-aperture-sprite-verify/` (historical
`4d24f50` contract) and
`docs/benchmarks/2026-12-10-aperture-sprite-norebind/` (current contract);
round-3 review `docs/reviews/2026-12-10-agent-10-t135-sprite-blit-r3.md`
accepted with Low findings only.

The per-frame increment adds
`VULTRA_LIVE_RENDER_APERTURE_SPRITE_PERFRAME=1`: the Aperture sprite match uses
the within-frame draw ordinal instead of the global ordinal, while the default
sprite path and the preflight keep the global match. A 12-second investigation
with frame logging and DXBC capture logged 8,859 lines, 80 frame resets, 8,775
draws and 48 hits of the sprite shader pair, one in each of the 48 frames where
the pair appeared, at within-frame ordinal 0 (80 resets total). The live run (build `2026-12-10T19:08:57Z ef111cb27d01-dirty`,
`VULTRA_DRAW_REPLACE_INDEX=0`) captured 11 frames with 0 capture errors and
prepared 6 sprite matches: 4 `match=1`/`replaced` with `post-blit-match=1` and
0 validation errors, and 2 `match=0`/`discarded-mismatch` because the live
reference was `522d282b,eab9d591,8d65f21c,b15a7d11` rather than the captured
`56bf7d97,36a2a9e2,166ed019,983f19f9`. This is four successful replacements
in one run, not one; the helper still creates a Vulkan device per replacement.
Evidence: `docs/benchmarks/2026-12-10-aperture-sprite-perframe/`.

The frame-range capture increment adds
`VULTRA_DRAW_FULL_RANGE=<start>-<end>`: each draw in the range is captured into
`base\draw_<ordinal>` and appended to `frame.txt`. The new
`vultra_bench --translation-frame-validate --draw-capture-dir <dir>` parses
each manifest, groups draws by render-target format/extent/samples and verifies
`rtv_after[N] == rtv_before[N+1]` for consecutive draws on the same target. A
live 20 Minutes Till Dawn run (build
`2026-12-10T20:10:46Z 75e7b15040df-dirty`, source `6f6f1b4`) captured range
0-2: 3 draws, 1920x1080 RGBA8, one target group, 2 chained pairs, 0
mismatches, `valid=true`. A wider 0-4 range captured 5 draws but failed at the
2-3 pair with `draw chain mismatch`; the cause may be an intervening
clear/copy or a same-format resource switch, which the draw-only capture
cannot distinguish. This is capture coverage
and chain validation, not a Vulkan replay/composition of the frame; the 162 MB
binary capture is not committed. 154 tests; the final full rerun passed 154/0, the latest rebuild blocked four freshly linked proxy/CLI binaries under Smart App Control, and the frame test passes. Evidence:
`docs/benchmarks/2026-12-10-frame-range-capture/`.

The two-draw frame-sequence replay adds
`vultra_bench --translation-frame-sequence --draw-capture-dir <dir>`. It runs
the frame validator, then replays each draw through the existing per-draw
Vulkan paths, writing the previous rendered image as the next draw's
`rtv_before`; the final image is compared with the last captured `rtv_after`.
An opt-in test replayed an existing 20MTD draw-1 Unity sprite and draw-2
depth-background chain: draw 1 `game-draw-replayed` with `match=1`,
`max_delta=0`, 0 mismatched pixels; draw 2 `game-depth-background-replayed`
with `match=1`, `max_delta=0`, 0 mismatched pixels; final
`frame-sequence-replayed`. The chain is byte-identical (`17705F08...`). The
The sequence CLI executed with `--validation` (exit 0, `validation_clean=true`,
0 errors); the proxy DLL remains Smart App Control-blocked for new game
capture. 156
tests, 2 failures (SAC proxy-DLL blocks); both sequence tests pass, including
the perturbed-feed control (inverting the first replay's RGB makes draw 2's
final comparison fail on all 2,073,600 pixels). This is a
two-draw host-memory composite, not a general full-frame replay; clears,
copies, resolves and a stable target identity are not captured; T-138 later
added clear/copy/resolve capture and stable IDs, and T-139 applies clears.
Evidence:
`docs/benchmarks/2026-12-10-frame-sequence-replay/`.

The frame-event increment hooks `ClearRenderTargetView`, `CopyResource`,
`CopySubresourceRegion` and `ResolveSubresource`, writing `at_draw`, stable
RTV/resource IDs and clear colors to `VULTRA_FRAME_EVENTS` (or the frame
directory). The full-draw manifest now carries `rtv_id`/`rtv_resource_id`. A
WARP test covers clear, copy, copy-subresource, resolve and RTV ID stability;
the live 20 Minutes Till Dawn range 0-2 produced 3,216 process-wide events
(33 in range, one clear at `at_draw=0`), and all three manifests report
`rtv_id=1 rtv_resource_id=14 rtv_format=28`; the frame validator reports
`valid=true` with 2 chained pairs. 158 tests, 0 failures on the executed build.
`RunCapturedFrameSequence` applies between-draw `clear` events to the
intermediate image, requiring `rtv_id` on every draw manifest and matching the
event's `rtv_id`. The clear test executed with a magenta clear at `at_draw=2`:
`applied=1`, final mismatch 2,073,600 pixels. The captured 0-2 clear is before
the first draw, so its sequence is unchanged. The 162.9 MB capture and full
event log are not committed. Evidence:
`docs/benchmarks/2026-12-10-frame-events-capture/`.

## Frame-sequence event guards (T-140, 2026-12-10)

`RunCapturedFrameSequence` now classifies every event in the replay window.
Clears at the first captured ordinal or with a non-matching `rtv_id` are
skipped and counted in `skipped_clears`; matching clears require single-sample
`R8G8B8A8_UNORM` (28) and otherwise fail `unsupported-format`; copy/resolve
events that write the replayed resource fail `unsupported-event` and increment
`unhandled_events`; read-only copies/resolves are left to the per-draw capture. Missing
`rtv_resource_id`, malformed event lines, unknown event types and disagreeing
stable resource IDs fail closed. The JSON carries the new counters.

Executed on the synthetic two-draw fixture: matching clear `applied=1`/2,073,600
pixel mismatch; non-matching and pre-first clears `applied=0`/`skipped=1` with
an exact final match; read-only copy `unhandled=0`/match; writing copy and
resolve `unsupported-event`/`unhandled=1`; format 87 `unsupported-format`;
missing resource ID `unsupported-capture`. The review-fix build executed 163
tests, 0 failures; an earlier build was intermittently Smart App Control-
blocked, and the malformed-event, mixed-resource-ID and MSAA cases were also
executed through `vultra_bench` CLI (same `RunCapturedFrameSequence`
implementation). Test-only evidence; no live replay. Evidence:
`docs/benchmarks/2026-12-10-frame-sequence-guards/`.

## Live 806-810 capture assessment (T-141, 2026-12-10)

A live 20 Minutes Till Dawn run targeted `VULTRA_DRAW_FULL_RANGE=806-810` to
place the earlier `at_draw=808` clear between draws. The run captured 5 draws,
17 shaders and 3,207 events (48 in range) but no in-window clear; draw ordinals
shift between runs. The frame validator accepted the capture as one target
group with 4 chained pairs, yet the manifests alternate two 1920x1080 RGBA8
resources (29 and 32). The T-140 unconditional resource-ID guard rejects it
with `draw manifests disagree on rtv_resource_id` before replay. Two draws use
the supported Unity sprite pair and three use an unsupported pair. The ~260 MB
draw binaries are not committed; no replay was attempted. Evidence:
`docs/benchmarks/2026-12-10-live-806-810-assessment/`.

## Resource-aware frame validation (T-142, 2026-12-10)

`ValidateCapturedFrame` now groups draws by stable `rtv_resource_id` when the
manifest carries one, falling back to format/extent/samples only when IDs are
absent. The live 806-810 capture, which previously looked like one target group,
now reports `target_groups=2`, `chained_pairs=3`, `chain_mismatches=0`; the
sequence rejects it at the one-target-group preflight instead of replaying a
mixed-resource chain. `frame_capture_groups_by_resource_id` builds three
same-shape draws on resources 32/29/32, checks two groups and one
intra-resource chain, then perturbs the second 32 draw and expects a chain
mismatch; it also covers mixed ID coverage and malformed IDs failing closed.
`frame_sequence_rejects_multi_group_capture` uses distinct RTV IDs (10/11/12)
with the same resources and asserts the sequence one-group rejection. 164
tests, 0 failures. Evidence:
`docs/benchmarks/2026-12-10-live-806-810-assessment/`.

## Frame-sequence image export (T-143, 2026-12-10)

`WriteBmp32` writes the final replayed RGBA image as a 32-bit bottom-up BMP
(BGRA, `BITMAPINFOHEADER`, `BI_RGB`). `--frame-sequence-image <bmp>` exports it
and the JSON reports `image_exported`, `image_path`, `image_width`,
`image_height`, `image_checksum` (FNV-1a over RGBA) and `image_error`. The
1920x1080 synthetic two-draw image is 8,294,454 bytes, SHA-256
`B7AAD88AC4367EC104929563BDDC8F776081FEE52F8ADBEF810081D1BB9ECCAC`; its
`image_checksum=0xf2c6d30f04050f96` matches the final rendered checksum. 165
tests, 0 failures; the 8.3 MB image and fixture binaries are not committed.
`WriteBmp32` flushes and closes before reporting success and removes partial
files; a failed final draw exports its own attempted image, never the previous
draw's (verified by corrupting draw 2's reference); an early copy/setup failure
exports no image and sets `image_error` (verified by locking draw 2's
`texture_chain.bin`). Evidence:
`docs/benchmarks/2026-12-10-frame-image-export/`.
