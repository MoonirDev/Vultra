# Agent 10 review — IDXGISwapChain1 / Present1 interception (T-067)

Date: 2026-12-07
Reviewer: Agent 10 (independent)
Scope: `ea578fc` Present1 wrapper/probe and `174bf85` archived evidence.
Verdict: **accepted (experimental)** — no Critical/High/Medium defects; nine
Low/nit residuals were fixed or documented.

## What was verified

- `VultraSwapChain` implements all `IDXGISwapChain1` methods (11) plus the
  inherited interfaces with SDK-matching signatures.
- An independent COM harness confirmed `QueryInterface(IID_IDXGISwapChain1)`
  returns the wrapper with preserved identity; `IDXGISwapChain2`/3 return
  distinct real-object pointers and bypass the counters, as documented.
- `real1_` is obtained once and released in the destructor; creation and QI
  reference lifetimes are correct.
- Stats v2 is 136 bytes: separate `present_*`/`present1_*` families, strict
  `S_OK`/occluded/failed separation, flags/dirty-rect/scroll fields, reset and
  size negotiation.
- Both probes reproduce five presents/one resize with checksums
  `0x3e909f32e8ba2325` and `0x428a84fa4e044325`, max delta 1, last present
  count 5 and clean cleanup.
- Release build with `/W4 /WX`, 49/49 tests at review time, CTest 1/1, all
  existing translation probes and the quick validation benchmark pass.
- Documentation is honest: only the D3D11-created swapchain and its
  `IDXGISwapChain1` interface are wrapped; no game is involved.

## Low/nit findings and fixes

- **L1** `swapchain1` leaked on HLSL compile failure. Fixed: release before the
  early return.
- **L2** COMPATIBILITY reported `present_s_ok=5` for the Present1 row. Fixed to
  `present1_s_ok=5`.
- **L3** The archived swapchain report predated stats v2. Fixed: regenerate the
  swapchain report on the current build and update the build ID; TASKS test
  count corrected.
- **L4** COMPATIBILITY said “newer interfaces”. Fixed to
  `IDXGISwapChain2`/3/4.
- **L5** `last_sync_interval` was Present-only. Fixed: `Present1` also records
  the sync interval; the header documents it as the most recent Present or
  Present1.
- **L6** Reset tests did not cover the new counters. Fixed: the export test now
  checks `present1_calls`, `present1_s_ok` and `last_present1_hresult`; a
  Present1 failure JSON test covers failed/occluded/HRESULT serialization.
- **L7** `Present1` counters incremented before the `real1_` null check. Fixed:
  the null check runs first.
- **L8** Present1 failure text said “Present”. Fixed: the label follows the
  mode.
- **L9** Documentation nits: README says “within one UNORM step”; ARCHITECTURE
  names Present/Present1/ResizeBuffers; HANDOFF separates the T-065 and T-067
  scope.

## Assessment

The wrapper and probes satisfy the T-067 scope: Present1 is intercepted
separately, both paths reproduce exactly, and the remaining bypasses
(`IDXGISwapChain2`/3/4, `dxgi.dll` factories) are documented. Accepted as an
experimental probe; no game compatibility is claimed.

Follow-up verification confirmed L1-L9, 50/50 tests, CTest 1/1, both probes,
all existing translation probes, the quick validation benchmark and both
archived reports on build `b67898746563`. Two non-blocking nits remained: the
verdict line said “eight” instead of nine residuals (corrected), and the
sync-interval assertion is weak because both probes use interval 0 (the
recording is verified by inspection; a nonzero-interval probe is future
coverage).
