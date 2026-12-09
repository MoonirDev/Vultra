# Agent 10 review - T-027 split graphics/compute queue-family support

- Date: 2026-12-09
- Reviewer: Agent 10 (independent security, compatibility and review)
- Reviewed state: HEAD `e079e02` ("Archive T-027 compute queue evidence");
  implementation `03879b8` ("Add split graphics/compute queue-family support").
  `git diff 03879b8..HEAD -- src tests CMakeLists.txt` is empty; `e079e02` only
  adds the archived evidence.
- Archived build: `Vultra 0.1.0 (Release, build 2026-12-09T17:43:18Z 03879b8eb2f9)`.
  Independent review build: `Vultra 0.1.0 (Release, build 2026-12-09T17:46:25Z e079e023f5c9)`.
- Scope: `src/vulkan/device.cpp`, `src/include/vultra/vulkan/device.hpp`,
  `src/benchmark/compute_bench.cpp`, `src/gpu/gpu_info.cpp`,
  `tests/vultra_tests.cpp`, and the T-027 documentation/evidence in
  `ARCHITECTURE.md`, `BENCHMARKS.md`, `CHANGELOG.md`, `DECISIONS.md` (ADR-057),
  `KNOWN_ISSUES.md` (K-017/K-061), `PROJECT_STATE.md`, `TASKS.md`, and
  `docs/benchmarks/2026-12-09-t027-compute-queue-quick.{json,txt}`.
- Verdict: **Accept as an experimental device capability, but do not mark T-027
  complete. No Critical or High findings. Two Medium findings require follow-up:
  the new usability predicate has a no-compute false positive, and production
  `GpuInfo` enumeration never selects the dedicated compute families that this
  hardware actually exposes. The Device-level split queue/pool path itself is
  correct and was independently hardware-exercised on all three GPUs.**

I did not modify any implementation, test, build-script, or evidence file. This
review adds only this document. Temporary out-of-tree probes were built and run
under `%TEMP%\vultra-t027-split-probe`; none are part of the repository.

## Scope and claim boundary

The reviewed change adds a second queue and command pool to `vk::Device` when
`GpuInfo.compute_family` is distinct from the graphics family and the compute
family reports timestamp-valid bits. Compute benchmark workers allocate from the
compute pool, submit to `compute_queue()`, and convert timestamps with the
compute family's valid-bit count. If the distinct family has no timestamps, the
device falls back to the graphics queue and `usable_for_benchmark` requires that
family to advertise compute.

The review covers queue-create lifetime and family selection, pool/queue
destruction and aliasing, command-buffer pool pairing, timestamp-bit selection,
the usability gate, the production benchmark run, and the documentation claims.
It does not add cross-family resource ownership, concurrent graphics/compute
execution, multiple compute queues, or async-compute scheduling to T-027.

## Findings

No Critical or High findings.

| ID | Severity | Finding | Recommendation |
|----|----------|---------|----------------|
| M1 | Medium | `GpuInfo::usable_for_benchmark` now accepts a device whose graphics family does **not** support compute and that has no compute family at all. `EnumerateGpus` aliases `compute_family` to `graphics_family` when no compute family exists (`src/gpu/gpu_info.cpp:295`); the new split check only compares the family index and `timestamp_valid_bits > 0` and does not require `VK_QUEUE_COMPUTE_BIT` or `compute_family != graphics_family` (`src/gpu/gpu_info.cpp:104-117`). The old predicate correctly rejected this case through `graphics_supports_compute`. An independent predicate probe reproduced `no_compute_family=1` (expected `0`). | Require `VK_QUEUE_COMPUTE_BIT` in the split check and apply the split branch only when `compute_family != graphics_family`; add a no-compute regression test. Consider also making `Device::Create` refuse to alias `compute_queue()` to a graphics family that lacks compute. |
| M2 | Medium | Production enumeration never selects the dedicated compute-only families that exist on this machine. `EnumerateGpus` picks the first compute-capable family (`src/gpu/gpu_info.cpp:288-290`), which is family 0 (graphics+compute) on all three GPUs. The hardware also exposes compute-only family 2 on both NVIDIA GPUs and family 1 on the AMD integrated GPU (64-bit timestamps, transfer support). Consequently `Device::Create`'s `split_compute` branch is false in every production run, and the archived `--benchmark compute --quick` evidence exercises only the aliased path. An independent probe forced `compute_family` to the dedicated family and ran the real `RunComputeBenchmark` on all three GPUs: split status `validated`, single and distributed checksums `0x81c061fa84190959`, 0 mismatches, 0 validation errors. The split queue/pool path is therefore hardware-capable and working when selected; it is not merely code-inspected. | Prefer a compute-only family with timestamps (for example, select a family whose flags contain `VK_QUEUE_COMPUTE_BIT` and not `VK_QUEUE_GRAPHICS_BIT` before falling back to the first compute family), or add a separate `dedicated_compute_family` field and selection policy. Re-run the archived compute evidence with split active and update K-061/TASKS to distinguish "not exercised by the production selector" from "hardware cannot exercise it". |
| L1 | Low | The documents say the "split queue/pool path is unit-tested" (`docs/benchmarks/2026-12-09-t027-compute-queue-quick.txt:27-28`, `ARCHITECTURE.md:95`, `BENCHMARKS.md:78-79`, `DECISIONS.md:498`, `KNOWN_ISSUES.md:641`, `TASKS.md:123`), but `gpu_split_compute_family_is_usable` only calls `GpuInfo::usable_for_benchmark` (`tests/vultra_tests.cpp:1818-1846`). It does not create a `Device`, queue, pool, command buffer, or timestamp query. | Say "usability predicate unit-tested; split queue/pool path code-inspected" until a device-level test exists, or extract the split decision into a pure helper and test queue/pool creation where a Vulkan device is available. |
| L2 | Low | `KNOWN_ISSUES.md:43-46` (K-017) still says the harness submits compute on the graphics queue and that "split graphics/compute queue families are not supported yet". This directly contradicts ADR-057 and K-061. | Mark K-017 as superseded by T-027/K-061, or rewrite it to describe the remaining selection/coverage limitation rather than missing support. |
| L3 | Low | The `vk::Device` class comment still says "Owns one VkDevice, one queue and one command pool" (`src/include/vultra/vulkan/device.hpp:31-32`). The class now owns up to two queues and pools and aliases `compute_queue()`/`compute_command_pool_` when no split is selected. | Update the comment and document the aliasing contract for `compute_queue()` and `FreeComputeCommandBuffer`. |
| L4 | Low | Evidence observability is incomplete for the new path. `Device::Create` logs only the effective compute family, not whether the split branch was taken or the compute timestamp bits (`src/vulkan/device.cpp:156-159`). `queue_summary` omits the effective compute family when it equals graphics (`src/benchmark/report.cpp:148-161`), so the archived JSON cannot show whether a split, an alias, or a split-family timestamp fallback was used. The archived run also has `validation_enabled=false` (`docs/benchmarks/2026-12-09-t027-compute-queue-quick.json:226-228`). | Log `split_compute`, `compute_queue_family`, and `compute_timestamp_valid_bits`; record the effective compute queue in the report; include `--validation` in queue-path evidence. |
| L5 | Low | The gate still requires the graphics family's `timestamp_valid_bits > 0` even when a distinct compute family has valid timestamps. A compute-only run could work on a device whose graphics family reports zero timestamp bits, but `usable_for_benchmark` rejects it before the compute workload runs. | Document this as a shared suite-wide gate, or split the usability check by workload (compute only needs compute-family timestamps). |
| L6 | Low | There is no automated test for the new device-level behavior: duplicate-family avoidance, compute pool aliasing, the destructor double-destroy guard, allocation/free pool pairing, and timestamp-bit selection are only code-inspected (and were exercised by the temporary probes in this review). | Add a mock/recorded Vulkan-layer test or a hardware smoke test that creates both a split device and an aliased device, allocates/frees from both pools, submits on the compute queue, and checks timestamps. |
| L7 | Low | `Device::Create` can silently alias `compute_queue_` to the graphics queue when `compute_family == graphics_family` even if that family does not advertise compute. The public `compute_queue()` contract then implies compute capability that the queue does not have; only `usable_for_benchmark` currently prevents the benchmark path from using it. | Return an explicit `compute_capable` flag or fail `Device::Create` when a caller requests compute but no compute-capable queue family is available. |
| L8 | Low | `BENCHMARKS.md:83` says "0 mismatched bytes"; the report field and the txt use pixels (`mismatched_pixels`). The compute check is a pixel/word comparison over the composed frame, not a byte-diff. | Use "0 mismatched pixels" consistently. |

### M1 reproduction

A temporary predicate probe constructed a `GpuInfo` with graphics family 0
(timestamp bits 64, no `VK_QUEUE_COMPUTE_BIT`) and `compute_family = 0`, which is
exactly what `EnumerateGpus` produces when no compute family exists. The result
was:

```text
no_compute_family=1 (expected 0)
alias=1 (expected 1)
split_with_timestamps=1 (expected 1)
split_no_timestamps=0 (expected 0)
```

The first line is the regression. Vulkan requires a graphics+compute family
somewhere in the implementation, not necessarily on every physical device, and
the Vultra enumeration code explicitly handles a missing compute family by
aliasing to graphics. A direct `Device::Create` on such a `GpuInfo` would set
`compute_queue_ = queue_` and `compute_command_pool_ = command_pool_`; submitting
a compute command buffer to that queue would be invalid. No such hardware was
available to execute the invalid submission, so this is a predicate-level
reproduction.

### M2 reproduction and hardware families

`vulkaninfo` and the repository's own `GpuInfo` enumeration agree on the queue
families:

| GPU | Graphics family | Dedicated compute family | Timestamps |
|---|---:|---:|---|
| NVIDIA RTX 5060 | 0 (graphics+compute) | 2 (compute+transfer) | 64-bit |
| NVIDIA RTX 3050 | 0 (graphics+compute) | 2 (compute+transfer) | 64-bit |
| AMD Radeon integrated | 0 (graphics+compute) | 1 (compute+transfer) | 64-bit |

`GpuInfo.compute_family` is 0 on all three because it chooses the first
compute-capable family. The archived production run therefore requested only the
graphics queue on family 0 and aliased the compute queue and pool to it; the log
reads `created logical device ... (graphics family 0, compute family 0)` for all
three GPUs.

The independent device probe forced `GpuInfo.compute_family` to family 2/2/1 and
created a real `Device` for each GPU. Every case reported `split=yes`,
`queue_alias=no`, an exact copy submitted to `compute_queue()`, strictly
increasing compute-queue timestamps with the expected 64 valid bits, and
`validation_errors=0`; the aliased control cases reported `split=no`,
`queue_alias=yes` and were also exact.

The independent benchmark probe then called the real
`vultra::bench::RunComputeBenchmark` with `compute_family` forced to the
dedicated family on all three GPUs:

```text
enumerated=3 forced_split=3 validation_enabled=1
split: status=validated success=1 distributed=1 validated=1 mismatches=0
       single=81c061fa84190959 multi=81c061fa84190959
alias: status=validated success=1 distributed=1 validated=1 mismatches=0
       single=81c061fa84190959 multi=81c061fa84190959
cross_path_checksums=equal validation_errors=0
```

This shows the split path works on the reviewed hardware and produces the same
byte-exact result as the production alias path. The remaining gap is selection,
not device-level correctness.

## Accepted residuals

- Cross-family resource ownership is not exercised. Compute buffers are created
  exclusive and used only on the compute queue; there are no shared buffers,
  semaphores, queue-owner transfers, or concurrent graphics+compute overlap.
- Only one compute queue per family is requested. Queue priorities, multiple
  compute queues, async-compute saturation, and overlap with graphics work are
  outside T-027.
- The "distinct compute family has zero timestamp bits" fallback is unit-tested
  at the predicate level only. No reviewed GPU has such a family, so the actual
  fallback device was not hardware-exercised.
- The no-compute false positive (M1) was reproduced at the predicate level. No
  real device without compute was available, so no invalid compute submission
  was executed.
- The archived evidence run was not validation-enabled. The fresh
  `--benchmark compute --quick --validation` run, the device probe and the
  end-to-end benchmark probe were validation-enabled and reported zero
  validation errors.
- No discrete AMD or Intel split-family hardware was available. The AMD result
  is an integrated GPU; NVIDIA results are two different discrete GPUs.
- The split probe used a forced `GpuInfo.compute_family`. It validates the
  Device-level path but does not prove the production selector will choose the
  dedicated family.

## Verification

### Tree, build and provenance

- `git status --short` was clean before this review. `git diff
  03879b8..HEAD -- src tests CMakeLists.txt` is empty; the only later commit is
  documentation/evidence (`e079e02`).
- `scripts/build.ps1 -Configuration Release` completed with MSVC `/W4 /WX`
  (62 objects rebuilt). The resulting binary reports build ID
  `e079e023f5c9`, the HEAD commit. The archived evidence build
  `03879b8eb2f9` is source-equivalent.
- No source, test, or evidence file was modified by this review; only build
  artifacts under `build/` were regenerated.

### Unit tests and CTest

```text
vultra_tests.exe: 126 test(s), 0 failure(s)
ctest --test-dir build --output-on-failure: 1/1 passed
```

`ctest` was invoked from the Visual Studio-bundled CMake directory because it is
not on this shell's PATH.

### Production compute benchmark

Command:

```text
.\build\bin\vultra_bench.exe --benchmark compute --quick --validation \
  --json %TEMP%\vultra-t027-review-compute-quick.json
```

Result: exit 0, `Validation: enabled`, distributed validation across 3 GPUs,
reference GPU NVIDIA RTX 5060, single and distributed checksum
`0x81c061fa84190959`, 0 mismatched pixels, 354.1 fps distributed. The log
(`%LOCALAPPDATA%\Vultra\logs\benchmark-20261209-114703.log`) contains the three
`created logical device ... (graphics family 0, compute family 0)` lines and no
validation error/warning messages.

### Device-level split probe

Temporary probe `%TEMP%\vultra-t027-split-probe\main.cpp` (not in the repository)
enumerated the GPUs, forced `compute_family` to the dedicated compute-only
family, and created a real `vk::Device` with validation enabled. For all three
GPUs it verified:

- `compute_queue_family()` equals the forced dedicated family and
  `compute_queue() != queue()`;
- `AllocateComputeCommandBuffer` succeeds and `FreeComputeCommandBuffer` frees
  it;
- a 4096-byte copy recorded and submitted on `compute_queue()` is exact;
- `CreateTimestampQueryPool`/`vkCmdWriteTimestamp` produce strictly increasing
  timestamps on the compute queue with 64 valid bits;
- device destruction (split pool then graphics pool) produces no validation
  errors;
- the aliased control (`compute_family = graphics_family`) reports no split,
  aliases the queue, and also completes without validation errors.

### End-to-end split benchmark probe

Temporary probe `%TEMP%\vultra-t027-split-probe\bench_probe.cpp` called the real
`RunComputeBenchmark` with the dedicated compute family forced on all three GPUs
and compared it with the production alias path. Both sides returned
`status=validated`, `distributed_validated`, 0 mismatches, and identical
checksums `0x81c061fa84190959`; `validation_errors=0`.

### Source inspection

- `VkDeviceQueueCreateInfo`: a two-element zero-initialized array is used, with
  `queueCount=1` for graphics and, only when `split_compute`, a second distinct
  family with `queueCount=1`; `pQueuePriorities` points at a function-local
  `const float` that outlives `vkCreateDevice`. The family equality check at
  `src/vulkan/device.cpp:48-51` prevents a duplicate family create. Creation
  flags are zero for both queue infos and the device; no protected/global
  priority flags are set.
- Destruction: `Device::~Device` destroys the compute pool only when it is
  non-null and different from `command_pool_`, then destroys the graphics pool,
  then the device (`src/vulkan/device.cpp:163-178`). The split and alias probes
  both exercised this without validation errors. Queues are implicitly
  destroyed with the device.
- Command buffers: `AllocateComputeCommandBuffer` and
  `FreeComputeCommandBuffer` use `compute_command_pool_` when set and otherwise
  the graphics pool (`src/vulkan/device.cpp:408-432`); the only production
  compute allocation/free pair is in `compute_bench.cpp:271` and `:42`.
- Timestamps: split selection uses the compute family's
  `timestampValidBits` (`src/vulkan/device.cpp:41-55`); the alias/fallback path
  uses the graphics bits. Compute timings use
  `compute_timestamp_valid_bits()` in both single and distributed paths
  (`src/benchmark/compute_bench.cpp:317-320`, `:600-605`), while render timings
  still use the graphics bits.
- Queue usability: the split-with-timestamps and graphics-compute fallback
  cases are accepted; the no-compute false positive in M1 is not covered by
  `gpu_split_compute_family_is_usable`.

## Decision

**T-027 is acceptable as an experimental device capability, not as completed
split-family support.** The split queue creation, command-pool lifetime, command
buffer pairing, and compute timestamp handling are correct; no Critical or High
findings were found. The Device-level path was independently hardware-exercised
on all three reviewed GPUs (exact compute checksums and zero validation errors)
by forcing the dedicated compute family.

Two Medium findings must be resolved before T-027 is marked complete:

1. **M1** - make `usable_for_benchmark` reject a device with no compute-capable
   queue family; the current predicate accepts it when `compute_family` aliases
   graphics. Add the missing regression test.
2. **M2** - make production enumeration select a dedicated compute-only family
   when one is available, or explicitly document that T-027 remains dormant by
   choice. Re-run the archived compute evidence with the split path active.

Before claiming the split path is hardware-validated in the repository, the
following still need dedicated work:

- A production run that actually selects the dedicated compute family
  (NVIDIA family 2 / AMD family 1 here) and records `split_compute=yes`,
  `compute_queue_family`, and compute-family timestamp bits.
- A hardware exercise of the "split family lacks timestamps, graphics family
  provides compute" fallback; no reviewed GPU exposes that combination.
- Cross-queue synchronization and ownership-transfer tests if compute buffers
  ever become shared with graphics work; T-027 deliberately keeps them exclusive.
- Multiple compute queues, queue priorities, and concurrent graphics+compute
  overlap, which are outside this change.
- Discrete AMD/Intel and additional vendor split-family hardware; the current
  AMD result is an integrated GPU.

Documentation corrections are also required: K-017 is stale and contradicts
T-027, the "split queue/pool path is unit-tested" wording overstates the actual
predicate test, the report/log should expose the effective split state and
compute timestamp bits, and the compute mismatch unit should be pixels, not
bytes.
