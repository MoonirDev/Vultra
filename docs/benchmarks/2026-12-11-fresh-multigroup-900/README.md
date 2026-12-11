# Fresh live multi-group range 900-905

Status: experimental, executed on 3 GPUs (AMD RX 6500 XT, NVIDIA RTX 5060,
NVIDIA RTX 3050). Build `2026-12-11T00:33:07Z eb006199b778` plus the
working-tree changes.

## Capture

20 Minutes Till Dawn, staged proxies, 18 s run, range `900-905` (~258 MB) with
frame events, a 17-shader inventory and the draw log. Three interleaved
targets (resources 23 / 24 / 25) use three shader pairs.

Validator: `valid=true`, `target_groups=3`, `chained_pairs=3`,
`chain_mismatches=0`, `draw_count=6`.

## Executed evidence

Multi-group replay with `--gpus 0,1,3 --validation` (parallel chains):

```text
outcome=frame-sequence-replayed success=True matched=6
target_groups=3 applied_clears=1 skipped_clears=0 unhandled_events=0
validation_errors=0
900 gpu=0 AMD Radeon RX 6500 XT   match=True
901 gpu=1 NVIDIA GeForce RTX 5060 match=True
902 gpu=3 NVIDIA GeForce RTX 3050 match=True
903 gpu=0 AMD Radeon RX 6500 XT   match=True
904 gpu=0 AMD Radeon RX 6500 XT   match=True
905 gpu=0 AMD Radeon RX 6500 XT   match=True
```

Each chain runs on one GPU: resource 23 on the RX 6500 XT, 24 on the RTX 5060
and 25 on the RTX 3050. The second live between-draw clear instance is applied
(`applied_clears=1`) and every draw still matches its captured RTV exactly.

The six draws also replay individually across GPUs 0/1/3 with exact matches.

Unit suite: 172 tests, 0 failures.

## Limits

- One title and a 6-draw range; clears are applied in host memory.
- Chains run concurrently but each draw still creates its own device and
  uploads all resources, so the wall-time gain is bounded.
- Cross-vendor exactness is content-specific (draw 502 differs by 1 ULP on the
  AMD card).

## Files

- `validate-output.txt` - validator output.
- `multigroup-report.json` - 6/6 multi-group, 3-GPU replay.
- `draw-900..905-report.json` - individual exact replays.
- `tests-output.txt` - 172/0 suite.
