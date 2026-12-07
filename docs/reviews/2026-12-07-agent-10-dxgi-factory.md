# Agent 10 review — DXGI factory interception (T-069)

Date: 2026-12-07
Reviewer: Agent 10 (independent)
Scope: `c0d32c9` DXGI factory proxy/probe and `e4b37eb` archived evidence.
Verdict: **accepted after fixes (experimental)** — initially conditional; one
Medium COM defect and four Low items were fixed.

## What was verified

- The shared wrapper/counters refactor preserved the accepted D3D11 behavior;
  `--translation-swapchain` and `--translation-present1` still produce exact
  counters and checksums.
- `VultraFactory` implements the `IDXGIFactory2` vtable and forwards all four
  swapchain-creation paths, releasing/nulling on wrap failure.
- Normal-path factory refcounts and QI identity are correct; `IDXGIFactory7`
  returns a distinct real pointer.
- `dumpbin` exports match the `.def`; the proxy imports only KERNEL32 and has a
  self-module guard.
- The probe uses `CreateDXGIFactory2` + `CreateSwapChainForHwnd`, presents five
  frames with `Present1`, resizes once, reads back first/resized frames, and
  verifies the proxy counters. Archived report replays with zero differences.
- Build/tests: 53/53, CTest 1/1, `/W4 /WX`; all existing translation probes and
  the quick validation benchmark pass.
- Docs describe a probe-only, staged, non-system-wide proxy; no game overclaim.

## Findings and fixes

### M1 — Legacy `CreateDXGIFactory` inherited methods
On this Windows build the real legacy factory supports `IDXGIFactory2` but
refuses `QueryInterface(IID_IDXGIFactory1)`, leaving `real1_ == nullptr` while
`real2_ != nullptr`. `EnumAdapters1`/`IsCurrent` were delegated only to
`real1_`, so the wrapper returned `E_NOINTERFACE`/`FALSE` through its valid
`IDXGIFactory2` pointer. Fixed: fall back to `real2_` for those methods, and
treat `real2_` as satisfying `IDXGIFactory1` in `QueryInterface`. The probe now
creates a legacy factory, QIs `IDXGIFactory2`, calls `EnumAdapters1` and
`IsCurrent`, and requires success in both paths.

### Low findings

- **L1** QI left the out pointer untouched on local `E_NOINTERFACE`. Fixed:
  both factory and swapchain wrappers null it before returning.
- **L2** The DXGI proxy was missing from ARCHITECTURE/LICENSES and K-040 lacked
  the module-lifetime/`GetParent` caveat. Fixed.
- **L3** Tests did not exercise factory COM behavior. Fixed at probe level with
  the legacy factory check; unit tests remain GPU-free.
- **L4** The probe did not assert zero-valued Present fields. Fixed: it now
  requires `present_ok`, `present_s_ok`, `present_failed`, `present_occluded`
  and `last_present_hresult` to be zero/`S_OK`.

## Assessment

The staged DXGI proxy and probe satisfy the T-069 scope: factory-path
interception works, the wrapped swapchain counts `Present1`/`ResizeBuffers`, and
the remaining limits (`IDXGIFactory3+`, no system-wide replacement, no game) are
documented. Accepted as an experimental probe after the fixes.

Follow-up verification confirmed M1 and L1-L4, 53/53 tests, CTest 1/1, both
probes, all existing translation probes, the quick validation benchmark and the
archived report. Remaining bookkeeping nits were fixed: T-069/T-070 are closed,
the report note mentions the legacy-factory check, and the export test covers
`DXGIDeclareAdapterRemovalSupport` and `DXGIGetDebugInterface1`.
