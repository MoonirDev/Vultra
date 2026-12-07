# Agent 10 review — shader-driven D3D11 pass-through sample (T-063)

Date: 2026-12-06
Reviewer: Agent 10 (independent)
Scope: `b177005` shader-driven D3D11 sample, `edfdef6` archived evidence, plus
follow-ups `82b7b9b` and `946fda2`.
Verdict: **accepted after follow-up** — initially conditional with no
Critical/High findings; three Medium validation/documentation issues and Low
residuals were fixed and re-verified.

## What was verified

- Release build with `/W4 /WX`; 46/46 unit tests; CTest 1/1.
- Two independent runs: both paths at 11_1 hardware, identical checksum
  `0x3e909f32e8ba2325`, `present_hresult=0`, `cleanup_ok=true`, no leftover
  staging directories.
- Archived report field-for-field reproducible except build, timestamp and the
  proxy temp module path.
- Checksum independently recomputed as FNV-1a 64 over 256x256 BGRA
  `{191,127,64,255}`. The nominal color is `{191,128,64,255}`; one UNORM step of
  rounding is expected and the ±1 tolerance accepts it.
- Pipeline, staging copy/map, row-pitch handling, checksum coverage, COM release
  order, error paths, proxy staging and cleanup, System32 loading, and the
  pass-through/no-game wording were reviewed.
- No security or licensing issue: System32 DLLs only, no vendor binaries, no
  system modification.

## Findings and fixes

### M1 — `Present` accepted non-display success codes
`present_ok = SUCCEEDED(present)` would accept `DXGI_STATUS_OCCLUDED`, which
does not mean the frame was displayed. Fixed: require `present == S_OK`, record
`present_occluded` separately, and report the occluded status explicitly.

### M2 — “Exact readback” overclaimed the ±1 UNORM tolerance
The code compares channel-wise with tolerance 1, and the archived green channel
is 127 rather than the nominal 128. Fixed: documentation now says “within one
UNORM step”; the report records `expected_bgra`, `tolerance` and per-path
`max_delta`.

### M3 — Direct/proxy comparison did not require equal driver types
One path could fall back to WARP while the other used hardware and still match
on feature level, HRESULT and checksum. Fixed: `match` and `success` now require
equal `driver_type_requested`, with a specific error when they differ.

### Low findings

- **L1** “Proxy forwards real rendering calls” was inaccurate: the proxy exports
  only creation entry points. Reworded to “forwards creation to a real device on
  which a render pipeline works” in DECISIONS, HANDOFF and PROJECT_STATE.
- **L2** Feature levels 10_0/10_1 were requested while compiling Shader Model
  5.0. Fixed: request 11_1/11_0 only and document the FL11 minimum; WARP covers
  older hardware.
- **L3** Map-success-with-null-`pData` did not unmap. Fixed: `Unmap` runs
  whenever `Map` succeeds; `map_hresult` is recorded.
- **L4** Failure reports could show HRESULT 0 for paths that never ran. Fixed:
  each path reports `attempted`.
- **L5** The proxy caches the real `d3d11.dll` module for the process lifetime.
  Pre-existing and already documented in K-032; no new action for this probe.

## Follow-up

The fixes were committed with regenerated evidence (`1affa64`, `ea2c9b2`).
Follow-up verification confirmed M1-M3 and L1-L4, the clean build, the live run
and the archived report. The only new finding was the wrong K-033 reference for
the proxy module-cache note, corrected to K-032. The reviewer accepted the
sample as an experimental pass-through probe with no Critical/High/Medium
findings. The occlusion and driver-mismatch negative branches are verified by
inspection, not by automated tests; that remains an optional coverage note.
