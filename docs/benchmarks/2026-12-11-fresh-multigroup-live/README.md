# Fresh live range: multi-group replay with a real between-draw clear

Status: experimental, executed on 3 GPUs (AMD RX 6500 XT, NVIDIA RTX 5060,
NVIDIA RTX 3050). Build `2026-12-11T00:33:07Z eb006199b778` plus the
working-tree changes.

## Capture

20 Minutes Till Dawn, staged proxies, 18 s run:

- `VULTRA_DRAW_FULL_RANGE=814-820` (7 draws, ~292 MB)
- `VULTRA_FRAME_EVENTS` (4,285 event lines), `VULTRA_DXBC_CAPTURE_DIR`
  (17-shader inventory) and `VULTRA_DRAW_CAPTURE` (1,003-line draw log)
- Proxies removed afterwards (`staged-proxies=0`)

The range interleaves three targets: resource 20 (1600x900, rtv 3, draws
814/817-820), resource 32 (1920x1080, rtv 4, draw 815) and resource 36
(1920x1080, rtv 1, draw 816). The validator reports `valid=true`,
`target_groups=3`, `chained_pairs=4`, `chain_mismatches=0`.

## Executed evidence

Full interleaved range with `--frame-sequence-multi-group --gpus 0,1,3
--validation`:

```text
outcome=frame-sequence-replayed success=True matched=7
applied_clears=1 skipped_clears=0 unhandled_events=0 validation_errors=0
814 gpu=0 AMD Radeon RX 6500 XT        match=True carried=False
815 gpu=1 NVIDIA GeForce RTX 5060      match=True carried=False
816 gpu=3 NVIDIA GeForce RTX 3050      match=True carried=False
817 gpu=0 AMD Radeon RX 6500 XT        match=True carried=True
818 gpu=1 NVIDIA GeForce RTX 5060      match=True carried=True
819 gpu=3 NVIDIA GeForce RTX 3050      match=True carried=True
820 gpu=0 AMD Radeon RX 6500 XT        match=True carried=True
```

`applied_clears=1` is the first **live** between-draw clear: the capture's
clear of rtv 3 at `at_draw=817` is applied to group 20's carried feed (group 20
started at draw 814), and draw 817 still matches its captured output exactly.
Depth is carried per group from 817 onward.

Single-target run 817-820 replayed alone also matches 4/4 across the three
GPUs (`skipped_clears=1` for the clear at the range start).

The remaining draws, replayed individually on the RTX 5060, all match
exactly: 814 (`0x09bb.../0x9ca6...` pair), 815 (`0xc7c3.../0x5785...`) and 816
(`0xcb29.../0xf63f...`). The latter two shader pairs had not been replayed
before.

No unsupported feature or fidelity mismatch was exposed by this fresh range.

## Limits

- One title and one 7-draw range; the multi-group fixture is now a live
  capture, but only one between-draw clear occurred in it.
- The clear is applied in host memory to the carried feed, not by a GPU clear
  command.
- Tiles are not used here; each draw runs on one GPU, sequentially.
- Cross-vendor exactness was observed for these draws; it is not a general
  guarantee.

## Files

- `full-range-validate.txt` - validator output for the 7-draw capture.
- `multigroup-live-report.json` - 7/7 multi-group replay with one applied clear.
- `trimmed-817-820-report.json` - single-target 4/4 replay.
- `draw-814-report.json`, `draw-815-report.json`, `draw-816-report.json` -
  individual exact replays including two new shader pairs.
