# Scheduler cost model and hysteresis (T-016)

Status: implemented and unit-tested; **not yet wired into the distributed
benchmark planner or the runtime**. This is a deterministic planning model, not
an in-game adaptive scheduler.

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

A zero `link_mib_per_s` means "unknown" and removes the transfer term rather
than inventing a bandwidth. The weights are normalized and passed to the
existing minimum-row/largest-remainder partitioner.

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

1. If the candidate strategy equals the active one, hold and clear the
   confirmation streak (`hold-current`).
2. If a cooldown is active, hold and decrement it (`cooldown N frame(s)`).
3. If the predicted improvement toward the candidate is below `switch_margin`,
   hold and clear the streak.
4. Otherwise increment the confirmation streak. A switch occurs only after
   `confirm_frames` consecutive evaluations above the margin.
5. A switch sets `cooldown_frames`; the next switch cannot happen until the
   cooldown expires and a new confirmation streak completes.

This is deliberately explainable. There is no machine learning, no hidden
state, and every decision carries a reason string.

## CLI

`vultra_bench --scheduler-plan` runs the model without GPU work. Calibration is
supplied by the caller:

```
vultra_bench --scheduler-plan --gpus 0,1 \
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

The report records calibration arrays, the initial partition, per-GPU costs,
the initial and final strategies, and one decision per simulated frame
(candidate, active strategy, predicted milliseconds, improvement, held/switched
and reason). Simulated work scales as `1 + variation * sin(...)`; this exercises
hysteresis but is not a game workload trace.

## Evidence summary

Measured inputs from the archived 1080p render benchmark and Bridge transfer
reports: RTX 5060 throughput 1065 rows/ms with 15031 MiB/s readback; RTX 3050
throughput 419 rows/ms with 5425 MiB/s readback.

- 1080p, 1080 rows, composition 0.33 ms: single 1.740 ms vs distributed
  1.773 ms, so the model selects single GPU (-1.9%). This matches the measured
  distributed render benchmark being slower than single GPU (0.88x speedup).
- 4K-scale compute, 2160 rows and double work: distributed 4.674 ms vs single
  5.798 ms (19.4%), selected `max-fps` distributed after three confirmations.
- The same 4K workload under `low-power` selects single GPU because the 19.1%
  gain is below the 25% policy threshold.
- RTX 5060 + AMD iGPU: distributed 5.446 ms vs single 6.382 ms (14.7%).
- A 120-frame variation trace with a 25-frame cooldown switches four times only
  after three confirmations, with explicit `cooldown 4..1` holds.

Raw reports are in `docs/benchmarks/2026-12-08-scheduler-plan-*.json`.

## Limitations

- No GPU work is measured or executed by the planner; throughput and link values
  are inputs.
- Transfer is modeled as output bytes per row. Input broadcast, per-draw
  resources, uploads of captured assets and compression are not modeled.
- Composition is a fixed per-frame cost supplied by the caller.
- The model does not yet consume live per-frame GPU timings, frame deadlines,
  utilization, VRAM residency, queue availability, power or temperature.
- Benchmark and runtime integration are not done. T-016a tracks wiring the model
  into the distributed benchmark planner with a measured transfer calibration.
- The simulated sine workload is a hysteresis exercise, not a game trace.
