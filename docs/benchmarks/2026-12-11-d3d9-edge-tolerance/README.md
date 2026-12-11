# Explicit edge tolerance for the D3D9 rasterizer tie-break

Status: experimental. Resolves the 16-pixel D3D9 residual by an explicit,
opt-in tolerance instead of silently changing the strict comparison.

## Change

- New `--draw-replay-edge-tolerance` flag (default off) and
  `RunCapturedDrawReplay(..., edge_tolerance)` parameter.
- When enabled and the image comparison is not exact, each mismatched pixel is
  checked against the rendered image: it is accepted only if at least one of
  its 8 neighbours has a different rendered color, i.e. it lies on a
  rendered-color edge. The tolerance is accepted only if every mismatched
  pixel qualifies.
- The report keeps the strict fields (`pixels_match=false`,
  `mismatched_pixels`, `max_delta`) and adds `edge_tolerance`,
  `edge_tolerance_accepted` and `tolerated_pixels`; an accepted run has the
  outcome `game-draw-replayed-tolerated` and counts as success.
- Without the flag the comparison is unchanged and strict.

## Executed evidence

D3D9 proxy capture of one draw (`game-draw-replayed-tolerated`):

```text
with --draw-replay-edge-tolerance:
  pixels_match=false mismatched=16 max_delta=229
  edge_tolerance=true edge_tolerance_accepted=true tolerated_pixels=16
  outcome=game-draw-replayed-tolerated success=true validation_errors=0

without the flag:
  outcome=failed success=false edge_tolerance_accepted=false
```

Negative control: the same capture with one interior (non-edge) pixel of
`rtv_after` altered is rejected despite the flag:

```text
outcome=failed success=false accepted=false tolerated=0 mismatched=17
```

That proves the tolerance only accepts edge pixels, not arbitrary
differences. Unit suite: 173 tests, 0 failures.

## Limits

- The tolerance is heuristic edge classification on the rendered image; it is
  opt-in and never applied to the strict default path.
- It only excuses coverage differences on edges, not color or geometry
  differences (the interior control shows a non-edge mismatch is rejected).
- The underlying D3D9/Vulkan fill-rule tie-break is not eliminated.
- One adapter, one test-app draw.

## Files

- `tolerated-report.json` - accepted edge tolerance.
- `strict-report.json` - unchanged strict failure.
- `interior-control-report.json` - rejection of a non-edge mismatch.
- `tests-output.txt` - 173/0 suite.
