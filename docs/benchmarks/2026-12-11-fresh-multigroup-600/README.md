# Fresh live multi-group range 600-605

Status: experimental, executed on 3 GPUs (AMD RX 6500 XT, NVIDIA RTX 5060,
NVIDIA RTX 3050). Build `2026-12-11T00:33:07Z eb006199b778` plus the
working-tree changes.

## Capture

20 Minutes Till Dawn, staged proxies, 18 s run, range `600-605` (~298 MB) with
frame events, a 17-shader inventory and the draw log. Two interleaved targets
(resource 17 / rtv 2 and resource 5 / rtv 1) alternate two shader pairs
(`0xcb29…/0xf63f…` and the Unity `0x6ac4…/0x376d…`).

Validator: `valid=true`, `target_groups=2`, `chained_pairs=4`,
`chain_mismatches=0`, `draw_count=6`.

## Executed evidence

Multi-group replay with `--gpus 0,1,3 --validation`:

```text
outcome=frame-sequence-replayed success=True matched=6
applied_clears=0 skipped_clears=0 unhandled_events=0 validation_errors=0
600 gpu=0 AMD Radeon RX 6500 XT   match=True carried=False
601 gpu=1 NVIDIA GeForce RTX 5060 match=True carried=False
602 gpu=3 NVIDIA GeForce RTX 3050 match=True carried=False
603 gpu=0 AMD Radeon RX 6500 XT   match=True carried=True
604 gpu=1 NVIDIA GeForce RTX 5060 match=True carried=False
605 gpu=3 NVIDIA GeForce RTX 3050 match=True carried=True
```

Depth is carried only for the resource-5 group: the resource-17 draws have no
depth-stencil view (`dsv_ok=0`), so there is no depth attachment to carry,
which is correct. All six draws match their captured RTV exactly.

Unit suite: 169 tests, 0 failures.

## Limits

- One title and a 6-draw range; no clears occurred in it.
- Draws execute sequentially, one GPU each; the interleaved chain gives no
  parallel speedup.
- Cross-vendor exactness was observed for this content; it is not a general
  guarantee (draw 502 differs by 1 ULP on the AMD card).

## Files

- `validate-output.txt` - validator output for the capture.
- `multigroup-report.json` - 6/6 multi-GPU multi-group replay.
- `tests-output.txt` - 169/0 suite.
