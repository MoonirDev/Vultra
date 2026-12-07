# Agent 10 review — translated SPIR-V render comparison (T-077)

Date: 2026-12-07
Reviewer: Agent 10 (independent)
Scope: `70ae63d` translated-render comparison and `a7d284a` archived evidence.
Verdict: **accepted (experimental)** — no Critical/High/Medium findings; Low
capture/reporting/bookkeeping items fixed.

## What was verified

- The proxy writes the first D3D11 frame as tightly packed BGRA when requested;
  the harness sets/clears the variable, reads and size-validates the file, and
  computes a reference checksum.
- The shader probe compares the Vulkan/SPIR-V RGBA readback channel-wise to the
  D3D11 BGRA reference; success requires `reference_available` and
  `pixels_match`; the old hardcoded-color check no longer masks mismatches.
- Two validation-enabled runs produced `max_delta=0`, reference checksum
  `0x3e909f32e8ba2325`, rendered checksum `0x0cdfd7858b7a2325`.
- 59/59 tests, CTest 1/1, `/W4 /WX`; other translation probes and the quick
  validation benchmark pass.
- Docs scope this as one offscreen scene with one VS/PS pair, not an
  in-process draw replacement or game translation.

## Findings and fixes

- **L1** Raw write result was ignored and the one-shot was consumed before a
  successful write. Fixed: write success and byte count are checked; the flag
  is reset on failure; only BGRA8 frames are written.
- **L2** `max_delta` defaulted to 0 when no comparison ran. Fixed:
  `comparison_ran` is recorded and serialized.
- **L3** The pass threshold was ±1 while docs said “exact.” Fixed: the
  translated-render outcome now requires `max_delta == 0`.
- **L4** Reference checksum was not cross-checked and the raw writer did not
  assert BGRA. Fixed: the reference checksum must match the captured frame
  checksum; the raw writer requires `DXGI_FORMAT_B8G8R8A8_UNORM`.
- **L5** JSON tests now assert reference fields and `comparison_ran`; the
  integration probe covers the pixel comparison.
- **L6** ADR-035 and docs clarify the offscreen validation scope and the
  hardcoded scene; TASKS/BENCHMARKS terminology and duplicate statuses fixed;
  the report note says one offscreen scene.

## Assessment

The translated-render comparison is a genuine, reproducible validation of one
captured D3D11 scene against a Vulkan/SPIR-V render, with an exact pixel match
under validation. It remains an offscreen one-scene prototype.
