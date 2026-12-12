# D3D9 comparison tolerance policy

Status: experimental, opt-in. The strict comparison remains the default; two
independent tolerances can be requested and each accepted pixel is still
reported.

## Policy

`--draw-replay-edge-tolerance` (coverage ties): a mismatched pixel is accepted
only when

- the reference still equals the captured before value (the draw did not cover
  it there),
- the replay changed it, and
- the replayed pixel sits on a rendered-color edge (a neighbour has a different
  rendered color).

`--draw-replay-interpolation-tolerance` (interpolation ties): a mismatched
pixel is accepted only when both colors are adjacent to it - the reference
color appears in the rendered 8-neighbourhood and the rendered color appears
in the reference 8-neighbourhood. This is the case where a sub-texel
interpolation difference flips which texel a pixel samples.

A run is tolerated only if every mismatched pixel falls into one of the
requested categories. The strict fields (`pixels_match=false`,
`mismatched_pixels`, `max_delta`) are preserved, `tolerated_pixels` counts the
accepted ones, and an accepted run has the outcome
`game-draw-replayed-tolerated` and counts as success.

## Executed evidence

Textured D3D9 proxy capture with both tolerances:

```text
outcome=game-draw-replayed-tolerated success=True
mismatched=32 tolerated=32 edge_tolerance=true interpolation_tolerance=true
```

Interior control (one interior pixel of `rtv_after` altered) with both
tolerances:

```text
outcome=failed success=False tolerated=0 mismatched=17
```

The control shows the policy does not excuse arbitrary differences: a wrong
color away from a boundary is still rejected.

Unit suite: 176 tests, 0 failures.

## Limits

- Heuristic classification; it is opt-in and never used by the default strict
  path.
- It documents rather than removes the D3D9 fill-rule and fixed-point
  interpolation differences.
- One test-app capture, one adapter family.

## Files

- `textured-with-policy.json` - accepted run (32 tolerated pixels).
- `interior-control.json` - rejected control.
- `tests-output.txt` - 176/0 suite.
