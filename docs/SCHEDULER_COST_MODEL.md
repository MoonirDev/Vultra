# Scheduler cost model and hysteresis (T-016)

Status: implemented and unit-tested. T-016a adds opt-in render-benchmark
integration; the compute benchmark and runtime are not wired. This is a
deterministic planning model, not an in-game adaptive scheduler.

## Purpose

Goal.md section 9 requires a scheduler that estimates local execution, remote
execution, transfer and synchronization cost, and only distributes work when the
predicted benefit exceeds those costs. It also requires hysteresis, confidence
thresholds and cooldowns so measurement noise cannot make the runtime flap
between strategies.

This module (`vultra::sched`) provides that planning layer:

- `TransferAwareWeights` converts measured compute and link calibration into
  normalized weights for `PlanWeightedRows`.
- `EvaluateSchedule` builds a row partition, estimates per-GPU compute,
  transfer and synchronization time, estimates single-GPU time, and selects a
  strategy for a target.
- `UpdateAdaptiveSchedule` applies confirmation and cooldown hysteresis to a
  stream of evaluations.

No GPU work is executed by the planner. The caller must supply measured
calibration; the model never guesses a link rate or a device capability.

## Units and formulas

| Input | Unit |
|---|---|
| `compute_units_per_ms` | workload units per millisecond |
| `work_units_per_row` | workload units per row |
| `output_mib_per_row` | MiB transferred per row |
| `link_mib_per_s` | measured host-staged transfer rate |
| `link_latency_ms` | fixed per-device link latency |
| `sync_ms`, `compose_ms` | milliseconds |

Per-row cost for weighting:

```
compute_ms_per_row = work_units_per_row / compute_units_per_ms
transfer_ms_per_row = output_mib_per_row / link_mib_per_s * 1000
weight = 1 / (compute_ms_per_row + transfer_ms_per_row)
```

A zero `link_mib_per_s` means "unknown" and removes both the transfer and
fixed-latency terms rather than inventing a bandwidth. The weights are
normalized and passed to the existing minimum-row/largest-remainder partitioner.
Fixed link latency is a per-frame cost, so it is excluded from the per-row
weight and charged once per GPU in the frame estimate.

Per-GPU estimate for a tile of `rows`:

```
compute_ms  = rows * work_units_per_row / compute_units_per_ms
transfer_ms = (rows * output_mib_per_row / link_mib_per_s * 1000
               + link_latency_ms) * transfer_scale
sync_ms     = workload.sync_ms * sync_scale
total_ms    = compute_ms + transfer_ms + sync_ms
```

Distributed frame time is `max(total_ms) + compose_ms`; single-GPU frame time is
the same formula with all rows on the primary GPU and no composition. The
reported `improvement` is `1 - distributed_ms / single_gpu_ms`; positive means
distribution is predicted faster.

The primary is explicit: `CostModelConfig::primary_gpu` names the device used
for the single-GPU plan and as the distributed primary; `kAutoPrimaryGpu` uses
the first calibration entry. The CLI exposes this as `--scheduler-primary`.
Calibration arrays follow the selected `--gpus` order, so the primary is not
inferred from a device name.

`PartitionPlan::Tile::gpu_index` is a slot into the calibration span.
`ScheduleEvaluation::assignments` provides the unambiguous binding: each entry
carries the device label (`gpu_index`), the calibration slot, and the row range.
`costs[].gpu_index` is also a device label.

## Targets

| Target | Transfer scale | Sync scale | Minimum predicted gain |
|---|---:|---:|---:|
| `balanced` | 1.0 | 1.0 | 3% |
| `max-fps` | 0.75 | 1.0 | 1% |
| `lowest-latency` | 2.0 | 1.5 | 10% |
| `low-power` | 1.0 | 1.0 | 25% |
| `max-utilization` | 0.5 | 0.5 | 0% |

The scales express policy, not measured constants: latency-sensitive and
power-sensitive targets demand a larger predicted win before using another GPU.

## Hysteresis

`AdaptiveState` starts from a single-GPU strategy. For each evaluation:

1. If a cooldown is active, hold for that evaluation and decrement it
   (`cooldown N frame(s)`). A cooldown of N holds exactly N evaluations; the
   next evaluation may start confirming again.
2. If the candidate strategy equals the active one, hold and clear the
   confirmation streak (`hold-current`).
3. If the predicted improvement toward the candidate is below `switch_margin`,
   hold and clear the streak.
4. Otherwise increment the confirmation streak. A switch occurs only after
   `confirm_frames` consecutive evaluations above the margin.
5. A switch sets `cooldown_frames`; the next switch cannot happen until the
   cooldown expires and a new confirmation streak completes. The CLI requires
   at least 2 confirmation frames and a cooldown of at least 1 so the anti-flap
   protection cannot be disabled by accident; the library keeps these values
   caller-controlled for tests.

This is deliberately explainable. There is no machine learning, no hidden
state, and every decision carries a reason string.

## CLI

`vultra_bench --scheduler-plan` runs the model without GPU work. Calibration is
supplied by the caller:

```
vultra_bench --scheduler-plan --gpus 0,1 --scheduler-primary 0 \
  --scheduler-throughput 1065,419 \
  --scheduler-link 15031,5425 \
  --scheduler-latency 0.15,0.25 \
  --scheduler-total-rows 2160 \
  --scheduler-output-mib-per-row 0.014648 \
  --scheduler-work-per-row 2 \
  --scheduler-compose-ms 0.33 \
  --scheduler-target max-fps \
  --scheduler-frames 120 \
  --scheduler-work-variation 0.6 \
  --json report.json
```

The report (schema 2) records calibration arrays in `--gpus` order, the primary
device and slot, the partition, per-GPU costs and labelled assignments, the
recommended and final strategies, and one decision per simulated frame
(candidate, active strategy, predicted milliseconds, improvement, held/switched
and reason). Simulated work scales as `1 + variation * sin(...)`; this exercises
hysteresis but is not a game workload trace.

## Render-benchmark integration (T-016a)

`--benchmark render --scheduler-cost-model` is the first integration. It:

- calibrates per-GPU compute at the actual layer/pass depth (reduced-depth
  calibration was not linear and overestimated secondary compute);
- measures a per-run link rate from the calibration tile's GPU-to-host-visible
  copy, with latency estimated from `wall - gpu_busy - transfer`;
- accepts `--scheduler-link` / `--scheduler-latency` overrides per selected GPU;
- evaluates the model before distribution and writes a `scheduler` object into
  the render report (predicted single/distributed milliseconds, improvement,
  reason, primary GPU, GPU indices, link rates and measured latencies);
- with `--scheduler-enforce`, returns `distributed-skipped-scheduler` and exits 0
  with exact single-GPU output when the model selects single.

This is opt-in and not a validated automatic optimizer. In the archived run the
model selected distribution for both cases but both measured runs were slower:
1080p predicted +4.3% and measured 0.92x; 4K predicted +22.2% and measured
0.85x. Distributed times were under-predicted by 18.9% and 40.2%. Earlier runs
varied with the measured link state (a previous 4K run measured 1.15x).
Composition/serialization is a fixed 0.33 ms input, not a calibrated distributed
cost. Enforcement is therefore a manual experiment (T-016b).

## Evidence summary

Measured inputs from the archived 1080p render benchmark and Bridge transfer
reports: RTX 5060 throughput 1065 rows/ms with 15031 MiB/s readback; RTX 3050
throughput 419 rows/ms with 5425 MiB/s readback.

- 1080p, 1080 rows, composition 0.33 ms: single 1.740 ms vs distributed
  1.773 ms, so the model selects single GPU (-1.9%). This agrees in direction
  with the measured distributed render benchmark being slower than single GPU
  (0.88x); the model predicts a smaller penalty.
- 4K-scale compute, 2160 rows and double work (a synthetic scaling of the
  measured 1080p rates, not a measured 4K run): distributed 4.674 ms vs single
  5.798 ms (19.4%), selected `max-fps` distributed after three confirmations.
- The same 4K workload under `low-power` selects single GPU because the 19.1%
  gain is below the 25% policy threshold.
- RTX 5060 + AMD iGPU: AMD throughput 27.4 rows/ms is inferred from the
  three-GPU quick-run weights after removing the 5% floor (the weights are
  `WeightsFromThroughput` outputs, not raw shares; anchoring to the RTX 3050
  instead gives ~26.5). With this calibration the model selects single GPU:
  6.361 ms vs distributed 7.670 ms (-20.6%). The AMD tile is the critical path
  (7.340 ms for 93 rows: 6.788 compute + 0.501 transfer + 0.05 sync), already
  slower than the single-GPU plan; composition adds 0.33 ms, so even without it
  the plan is 15.4% slower.
- Explicit primary control: with `--gpus 2,0`, `--scheduler-primary 0` uses the
  RTX 5060 (slot 1) and predicts 6.361 ms single; `--scheduler-primary 2` uses
  the AMD iGPU (slot 0) and predicts 163.803 ms single, so it distributes. This
  proves the primary is no longer implicit.
- A 120-frame variation trace with a 25-frame cooldown switches four times
  (frames 4/37/65/97) only after three confirmations, with 25-evaluation
  cooldowns after each switch (22 for the final switch before the trace ends).

Raw reports are in `docs/benchmarks/2026-12-08-scheduler-plan-*.json`.

## Limitations

- No GPU work is measured or executed by the planner; throughput and link values
  are inputs.
- The CLI still enumerates Vulkan GPUs for labels/indices even though the model
  executes no GPU work; a machine without a Vulkan loader cannot run it.
- Calibration arrays and `--gpus` must be in the same order. The primary is
  explicit, but a caller that reorders devices without reordering calibration
  will compute the wrong costs.
- Transfer is modeled as output bytes per row. Input broadcast, per-draw
  resources, uploads of captured assets and compression are not modeled.
- Composition is a fixed per-frame cost supplied by the caller.
- The model does not yet consume live per-frame GPU timings, frame deadlines,
  utilization, VRAM residency, queue availability, power or temperature.
- T-016a adds opt-in render-benchmark integration with per-run compute/link
  calibration; the compute benchmark and runtime remain unwired (T-016b).
- The simulated sine workload is a hysteresis exercise, not a game trace.
