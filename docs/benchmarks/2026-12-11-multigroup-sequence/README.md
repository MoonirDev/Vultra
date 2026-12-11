# Multi-group frame sequence (interleaved targets)

Status: experimental, executed on the RX 6500 XT + RTX 5060. Build
`2026-12-11T00:33:07Z eb006199b778` plus the working-tree changes.

## Change

- `RunCapturedFrameSequence` keeps an independent color/depth feed per target
  resource (`rtv_resource_id`) instead of one shared feed, so interleaved
  render targets each receive their own previous image, depth and clears.
- `--frame-sequence-multi-group` enables the mode. Without it the existing
  one-target-group preflight is unchanged. In multi-group mode every draw must
  have `rtv_resource_id`; the per-group chains are already enforced by
  `ValidateCapturedFrame`.
- `FrameDrawSummary` records the captured `depth` flag so depth is only
  carried into draws that use a depth attachment.
- A stencil-enabled draw with no captured depth-stencil attachment now fails
  closed ("stencil state requires a captured depth-stencil attachment").
- The CLI argument chain was flattened at the top (independent `if` +
  `continue` instead of a 120-deep `else if` chain) to stay under MSVC's block
  nesting limit after adding the new flag.

## Executed evidence

Fixture built from live draws (interleaved groups, 2 GPUs):

- group A: draw 2598 (`rtv_resource_id=6`, output `0x31112d700f9cd55d`), then a
  no-op 2594 whose before/after are group A's captured output;
- group B: draw 2602 (`rtv_resource_id=17`, output `0x062c7872e145356d`), then a
  no-op 2594 whose before/after are group B's captured output.

```text
validator: target_groups=2 chained_pairs=2 chain_mismatches=0 valid=true

single-group mode: outcome=unsupported-capture
  error=frame sequence requires one target group with every consecutive draw chained

multi-group mode --gpus 0,1:
  outcome=frame-sequence-replayed success=True matched=4 final=True validation_errors=0
  0 gpu=0 rendered=0x31112d700f9cd55d reference=0x31112d700f9cd55d
  1 gpu=1 rendered=0x062c7872e145356d reference=0x062c7872e145356d
  2 gpu=0 rendered=0x31112d700f9cd55d reference=0x31112d700f9cd55d
  3 gpu=1 rendered=0x062c7872e145356d reference=0x062c7872e145356d
```

Draws 2 and 3 are no-ops fed by their group's previous image; a single shared
feed would have handed draw 2 group B's image (`0x062c7872e145356d`) and failed
its comparison.

Regression: live 2593-2602 chain 10/10 (2 GPUs, 0 validation errors);
`scripts/verify-synthetic-clear.py` 11/11 checks; unit suite 169 tests,
0 failures.

## Limits

- The multi-group fixture is synthetic (interleaved live draws with a no-op
  second draw per group), not a fresh interleaved live capture.
- Copies that write a replayed resource still fail closed; such ranges cannot
  be replayed.
- The final image is the last draw's output; per-group images are not exported.
- One title range, two GPUs for this run.

## Files

- `multigroup-report.json` - 4/4 exact interleaved replay.
- `single-group-rejection.json` - unchanged one-group preflight.
- `chain-regression.json` - live 10-draw chain.
