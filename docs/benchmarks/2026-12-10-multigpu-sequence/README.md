# Multi-GPU captured-draw sequence

Status: experimental, executed on the RTX 3050 + RTX 5060 pair. Backend:
`%TEMP%\dxbc-spirv-src\build\tools\dxbc_compiler.exe`. Build
`2026-12-11T00:33:07Z eb006199b778` plus the working-tree changes.

## Change

- `RenderCapturedDrawVulkan` now honors the replay GPU index through
  `SelectReplayGpu` (previously the generic path always used the first usable
  device, so `--gpus` had no effect on it).
- `RunCapturedFrameSequence` accepts a GPU assignment list; the CLI passes all
  `--gpus` indices and each draw uses `gpu_assignment[i % count]` (round
  robin). The per-draw JSON now reports `gpu_index` and `vulkan_gpu`.
- Color and depth are handed between draws through host memory (the existing
  sequence chaining plus T-151 depth carry), so consecutive draws can execute
  on different Vulkan devices.

## Executed evidence

Live 2593-2602 chain with `--gpus 0,1` (validation enabled):

```text
chain: outcome=frame-sequence-replayed success=True matched=10 final=True val=0
2593 gpu=0 NVIDIA GeForce RTX 3050 match=True val=0
2594 gpu=1 NVIDIA GeForce RTX 5060 match=True val=0
2595 gpu=0 NVIDIA GeForce RTX 3050 match=True val=0
2596 gpu=1 NVIDIA GeForce RTX 5060 match=True val=0
2597 gpu=0 NVIDIA GeForce RTX 3050 match=True val=0
2598 gpu=1 NVIDIA GeForce RTX 5060 match=True val=0
2599 gpu=0 NVIDIA GeForce RTX 3050 match=True val=0
2600 gpu=1 NVIDIA GeForce RTX 5060 match=True val=0
2601 gpu=0 NVIDIA GeForce RTX 3050 match=True val=0
2602 gpu=1 NVIDIA GeForce RTX 5060 match=True val=0
```

A single-GPU run (`--gpus` omitted) also reports 10/10 matched with 0
validation errors on the RTX 3050. The multi-stream + R32-index fixture still
replays exactly (`0x062c7872e145356d`) on the RTX 3050. Unit suite: 169 tests,
0 failures.

## Limits

- This distributes *captured* draws of a dependent chain; because each draw
  consumes the previous image, execution is sequential and gives no parallel
  speedup. It is a correctness/handoff foundation for AFR/SFR-style
  distribution, not live game rendering.
- Handoff uses host memory (copy through the CPU), not peer VRAM or shared
  device memory.
- Two NVIDIA GPUs; the AMD iGPU was not enumerated in these runs. Cross-vendor
  exactness is not established.
- One title/adapter range.

## Files

- `multigpu-chain-report.json` - two-GPU chain report.
- `single-gpu-chain-report.json` - single-GPU baseline.
- `tests-output.txt` - 169/0 suite.
