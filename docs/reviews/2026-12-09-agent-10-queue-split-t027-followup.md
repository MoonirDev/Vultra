# Agent 10 follow-up review - T-027 split graphics/compute queue-family support

- Date: 2026-12-09
- Reviewer: Agent 10 (independent security, compatibility and review)
- Reviewed state: HEAD `4bb58ec` ("Refresh T-027 evidence with split compute
  queues"); fix commit `d2a622c` ("Select dedicated compute family and fix
  usability gate"), evidence commit `4bb58ec`.
- Archived build: `Vultra 0.1.0 (Release, build 2026-12-09T18:01:13Z d2a622ca2281)`.
  Independent review build: `Vultra 0.1.0 (Release, build 2026-12-09T18:03:03Z 4bb58ecea6d3)`.
- Scope: `src/gpu/gpu_info.cpp`, `src/include/vultra/gpu/gpu_info.hpp`,
  `src/benchmark/report.cpp`, `src/include/vultra/vulkan/device.hpp`,
  `src/vulkan/device.cpp`, `src/benchmark/compute_bench.cpp`,
  `tests/vultra_tests.cpp`, and the T-027 documentation/evidence in
  `ARCHITECTURE.md`, `BENCHMARKS.md`, `CHANGELOG.md`, `DECISIONS.md` (ADR-057),
  `KNOWN_ISSUES.md` (K-017/K-061), `PROJECT_STATE.md`, `TASKS.md`, and
  `docs/benchmarks/2026-12-09-t027-compute-queue-quick.{json,txt}`.
- Verdict: **The two Medium findings from the first review (M1/M2) are closed.
  No Critical, High or Medium findings remain. T-027 is accepted as an
  experimental queue split: the production selector now chooses dedicated
  compute families 2/2/1 and the split path is hardware-exercised with exact
  output and zero validation errors. Remaining Low findings concern fallback
  reporting, test/evidence precision, and residual untested scenarios.**

I did not modify any implementation, test, or evidence file. This review adds
only this document. Temporary out-of-tree probes were built and run under
`%TEMP%\vultra-t027-split-probe`; none are part of the repository.

## Scope and claim boundary

This follow-up verifies the fixes for the first review's two Medium findings:

- M1: a graphics-only, timestamp-valid `GpuInfo` with `compute_family` aliased
  to graphics must be rejected.
- M2: production enumeration must actually select the dedicated compute-only
  families and the compute benchmark must allocate, submit, timestamp and free
  on the split queue/pool.

It also rechecks queue/pool lifetime, compute timestamp bits, the
timestamp-less fallback, the report summary, the fresh evidence, and the
documentation claims. It does not add cross-family resource ownership,
concurrent graphics/compute execution, multiple compute queues, or async
compute scheduling to T-027.

## Findings

### Closed findings

| ID | Status | Verification |
|----|--------|--------------|
| M1 (first review) | **Fixed** | `usable_for_benchmark` now requires a distinct compute family with `VK_QUEUE_COMPUTE_BIT` and timestamps; aliased graphics cannot satisfy the split branch (`src/gpu/gpu_info.cpp:115-134`). The new graphics-only test passes (`tests/vultra_tests.cpp:1848-1861`). An independent realistic two-family probe returned `no_compute_family=0` (expected 0), while alias, split-with-timestamps and split-without-timestamps returned 1, 1 and 0 respectively. |
| M2 (first review) | **Fixed** | `SelectComputeQueueFamily` prefers a distinct compute-only family with timestamps and enumeration uses it (`src/gpu/gpu_info.cpp:97-113`, `:311-312`). Production enumeration now reports NVIDIA compute family 2 and AMD iGPU family 1. The validation-enabled compute run logs `created logical device ... (graphics family 0, compute family 2)` for both NVIDIA GPUs and `... compute family 1` for AMD, with exact output. |
| L1 (first review) | **Fixed** | The documents no longer call the queue/pool path unit-tested; they say unit tests cover selection, split usability and graphics-only rejection, and that the split path is hardware-exercised. That matches the tests and the evidence. |
| L2 (first review) | **Fixed** | K-017 now describes dedicated compute queues and the graphics fallback; it no longer claims split families are unsupported. |
| L3 (first review) | **Fixed** | The `vk::Device` comment now says graphics plus optional distinct compute queue/pool (`src/include/vultra/vulkan/device.hpp:31-34`). |
| L4 (first review) | **Fixed for the split path** | `queue_summary` records the compute family and its timestamp bits; the archived JSON has `validation_enabled=true`. The remaining nominal-vs-effective fallback detail is N1 below. |

### Remaining and new Low findings

| ID | Severity | Finding | Recommendation |
|----|----------|---------|----------------|
| N1 | Low | The selector's timestamp-less fallback can return a nominal compute family that `Device` does not actually use, and the report prints that nominal family. For example, with a compute-only family 0 (timestamps 0) before a graphics+compute family 1 (timestamps 64), `SelectComputeQueueFamily` returns 0, `usable_for_benchmark` accepts via the graphics family, `Device::Create` falls back to graphics family 1 because compute family 0 has no timestamps, and `queue_summary` says `compute family 0 (0-bit timestamps)` while the compute queue is actually graphics family 1. A temporary probe reproduced `summary=graphics family 1 (1 queues), compute family 0 (0-bit timestamps), timestamps 64-bit`. No current GPU has this family order. | In the fallback, prefer a compute-capable family with timestamps (the graphics family when it supports compute) or record the effective compute queue family/timestamp bits in the report. Add a selector/report regression for this ordering. |
| N2 | Low | `usable_for_benchmark` still requires the graphics family's `timestamp_valid_bits > 0` even when a distinct compute family has valid timestamps. A compute-only run could work on a device whose graphics family reports zero timestamp bits, but the shared gate rejects it (`src/gpu/gpu_info.cpp:134`). | Document this as a suite-wide gate, or split usability by workload so compute only needs compute-family timestamps. |
| N3 | Low | There is still no automated device-level test for the split queue/pool lifetime, command-buffer pool pairing, or compute timestamp bits. The new tests cover selection/usability only; the production benchmark and the temporary probes exercised the device path. The selector test also leaves the dedicated family's `queue_count` at its default of 0, which is not a valid physical queue family (the spec requires at least one queue), although the selector does not currently use that field. | Add a device smoke test (or a recorded/mock Vulkan layer test) that creates split and aliased devices, allocates/frees from both pools, submits on the compute queue, and checks timestamps. Set `queue_count=1` in selector tests. |
| N4 | Low | `Device::Create` can still silently alias `compute_queue_` to the graphics queue when `compute_family == graphics_family` even if that family does not advertise compute. `usable_for_benchmark` now rejects such a `GpuInfo`, but the public `Device` API has no `compute_capable` flag and direct callers are not protected. | Return an explicit compute-capability flag or fail `Device::Create` when compute is requested but no compute-capable family exists. |
| N5 | Low | The benchmark report records `validation_enabled`/`validation_note` but not `validation_error_count`. The T-027 text claims "0 validation errors"; the claim is supported by the absence of validation messages and by an independent probe that printed `validation_errors=0`, but it is not machine-recorded in the archived JSON. | Add `validation_error_count` to the schema/report and require it to be zero for validation-enabled evidence. |
| N6 | Low | `BENCHMARKS.md:84` says "0 mismatched bytes"; the compute report field is `mismatched_pixels`, and the comparison is pixel/word-based. The same "bytes" wording exists in older compute result tables, but the new T-027 paragraph repeats it. | Use "0 mismatched pixels" consistently for compute results. |
| N7 | Low | Minor hygiene: `src/gpu/gpu_info.cpp:115` has the explanatory comment glued to the opening brace of `usable_for_benchmark`, and the new report summary formatting has no direct test. No functional impact. | Split the comment onto its own line and add a small `MakeGpuRunInfo` test for split/alias queue summaries. |

### Accepted residuals

- The timestamp-less split-family fallback remains code-inspected. No reviewed
  GPU exposes a distinct compute family with zero timestamp bits in the relevant
  position; the fallback is only reachable on a device with that unusual family
  order or through a hand-built `GpuInfo`.
- Cross-family resource ownership is not exercised. Compute buffers remain
  exclusive to the compute queue; there are no shared buffers, semaphores,
  queue-owner transfers, or concurrent graphics+compute overlap.
- Only one compute queue is requested. Multiple compute queues, queue
  priorities, async-compute saturation, and overlap with graphics work are
  outside T-027.
- No discrete AMD or Intel split-family hardware was available. The AMD result
  is an integrated GPU; NVIDIA results are two different discrete GPUs.
- The validation error count is not in the report schema (N5); the independent
  probe is the direct evidence for zero errors.
- The selector fallback/report nominal-family edge case (N1) and the direct
  `Device` alias defense (N4) remain Low follow-ups, not functional failures on
  the reviewed GPUs.

## Verification

### Tree, build and provenance

- `git status --short` was clean before this review. `git diff
  d2a622c..HEAD -- src tests CMakeLists.txt` is empty; `4bb58ec` only refreshes
  the two evidence files.
- `scripts/build.ps1 -Configuration Release` completed with MSVC `/W4 /WX`
  (62 objects rebuilt). The resulting binary reports
  `Vultra 0.1.0 (Release, build 2026-12-09T18:03:03Z 4bb58ecea6d3)`. The
  archived evidence build `d2a622ca2281` is source-equivalent.
- No source, test, or evidence file was modified; only build artifacts under
  `build/` were regenerated.

### Unit tests and CTest

```text
vultra_tests.exe: 126 test(s), 0 failure(s)
ctest --test-dir build --output-on-failure: 1/1 passed
```

The tests were run sequentially. An initial concurrent invocation of the test
binary and CTest collided on two unrelated tests that share temporary
directories (`staged_proxy_rejects_directory_source`,
`shader_inventory_manifest`); both pass when run sequentially. That is a
pre-existing test-isolation issue, not a T-027 failure.

### Production compute benchmark

Command:

```text
.\build\bin\vultra_bench.exe --benchmark compute --quick --validation \
  --json %TEMP%\vultra-t027-followup-compute-quick.json
```

Result: exit 0, `Validation: enabled`, 3 GPUs selected, distributed validation
passed. Single and distributed checksums are both `0x81c061fa84190959`, with 0
mismatched pixels. Log
`%LOCALAPPDATA%\Vultra\logs\benchmark-20261209-120346.log` contains:

```text
created logical device for NVIDIA GeForce RTX 5060 (graphics family 0, compute family 2)
created logical device for NVIDIA GeForce RTX 3050 (graphics family 0, compute family 2)
created logical device for AMD Radeon(TM) Graphics (graphics family 0, compute family 1)
```

There are no validation error/warning messages in the log. The archived JSON
has `validation_enabled=true`, `validation_note="validation layer enabled"`,
and `queue_summary` entries with compute family 2/2/1 and 64-bit timestamps.

An independent out-of-tree probe called the real `RunComputeBenchmark` with the
production `GpuInfo` values and printed:

```text
GPU 0 NVIDIA GeForce RTX 5060: graphics=0 compute=2
GPU 1 NVIDIA GeForce RTX 3050: graphics=0 compute=2
GPU 2 AMD Radeon(TM) Graphics: graphics=0 compute=1
status=validated success=1 distributed=1 validated=1 mismatches=0
single=81c061fa84190959 multi=81c061fa84190959 validation_errors=0
```

### M1 predicate probe

A temporary probe constructed a realistic graphics-only device (graphics family
0 without `VK_QUEUE_COMPUTE_BIT`, plus a transfer-only family 1) with
`compute_family=0` and timestamp bits 64, and the split/alias variants. Output:

```text
no_compute_family=0 (expected 0)
alias=1 (expected 1)
split_with_timestamps=1 (expected 1)
split_no_timestamps=0 (expected 0)
```

The no-compute alias is now rejected. The alias and split acceptance paths
remain correct.

### Queue/pool lifetime and timestamps

The prior review's device probe was rebuilt against the new library and rerun.
For all three GPUs with the production selector:

- `compute_queue_family()` is the dedicated family (2/2/1), distinct from
  graphics family 0; `compute_queue() != queue()`.
- `AllocateComputeCommandBuffer` succeeds and `FreeComputeCommandBuffer` frees
  the buffer from the compute pool.
- A copy submitted on `compute_queue()` is exact; timestamp queries produce
  strictly increasing values with 64 valid bits.
- Device destruction (compute pool then graphics pool) completes with zero
  validation errors.
- The aliased control (`compute_family = graphics_family`) still reports no
  split, aliases the queue, and completes without validation errors.

The production benchmark also exercised the real split path for compute shader
dispatch, timestamps, readback and distributed composition across all three
GPUs.

### Graphics-path regression check

A validation-enabled `--benchmark render --quick` run on the same build also
created split devices (compute family 2/2/1), reported `status=validated`, 0
mismatched pixels, checksum `0xc0bf72ab99d4366b`, and no validation messages.
The unused compute queue/pool did not disturb the graphics path.

### Source inspection

- `SelectComputeQueueFamily` scans for a distinct compute-only family with
  timestamps, then falls back to the first compute family and finally the
  graphics family (`src/gpu/gpu_info.cpp:97-113`).
- `usable_for_benchmark` requires a real graphics-compute family or a distinct
  compute family with `VK_QUEUE_COMPUTE_BIT` and timestamps; the no-compute
  alias no longer passes (`src/gpu/gpu_info.cpp:115-136`).
- `Device::Create` still uses the compute family only when it is distinct and
  timestamp-valid; command-pool aliasing and the destructor double-destroy
  guard are unchanged from the first review and were exercised by the probes
  and the production runs (`src/vulkan/device.cpp:41-55`, `:163-178`,
  `:408-432`).
- Compute benchmark timings use `compute_timestamp_valid_bits()`
  (`src/benchmark/compute_bench.cpp:317-320`, `:600-605`).
- `queue_summary` now records the compute family and its timestamp bits
  (`src/benchmark/report.cpp:155-166`); the nominal-vs-effective fallback detail
  is N1.

### Documentation and evidence

- `ARCHITECTURE.md`, `BENCHMARKS.md`, ADR-057, K-017, K-061, `PROJECT_STATE.md`,
  `TASKS.md` and `CHANGELOG.md` now distinguish the hardware-exercised split
  path from the timestamp-less fallback and state that the fallback remains
  code-inspected.
- The archived quick-compute evidence has validation enabled, exact checksums,
  0 mismatched pixels, and queue summaries with compute family 2/2/1.
- Remaining documentation/evidence precision: N5 (`validation_error_count` is
  not recorded) and N6 ("0 mismatched bytes" should be pixels).

## Decision

**M1 and M2 are closed. T-027 is accepted as an experimental queue split, not
as a complete production split-family implementation.**

The split queue/pool path is now exercised by the production compute benchmark
on all three reviewed GPUs, with exact single and distributed checksums, 0
mismatches, and zero validation errors. The graphics path also remains exact
with split devices present. No Critical, High or Medium findings remain.

The remaining Low findings do not block experimental acceptance:

- N1: make the timestamp-less selector fallback and its report summary describe
  the effective compute queue family.
- N2: document or relax the graphics-family timestamp requirement for
  compute-only usability.
- N3: add a device-level automated test for split/alias pool lifetime and
  command-buffer pairing; set realistic `queue_count` values in selector tests.
- N4: protect direct `Device::Create` callers from a compute alias on a
  graphics-only family.
- N5: record `validation_error_count` in reports.
- N6: use "pixels" instead of "bytes" for compute mismatches.
- N7: minor formatting/test hygiene.

What remains before a broader split-family claim:

- Hardware exercise of the timestamp-less split-family fallback (no such GPU is
  present here).
- Cross-queue synchronization and ownership-transfer tests if compute buffers
  are ever shared with graphics work; T-027 deliberately keeps them exclusive.
- Multiple compute queues, queue priorities, async-compute overlap, and
  concurrent graphics+compute execution.
- Discrete AMD/Intel and additional vendor split-family hardware; the current
  AMD result is an integrated GPU.
- A production selector/report path for the fallback ordering described in N1.
