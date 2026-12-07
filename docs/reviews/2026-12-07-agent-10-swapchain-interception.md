# Agent 10 review — D3D11 swapchain interception (T-065)

Date: 2026-12-07
Reviewer: Agent 10 (independent)
Scope: `16b23d2` swapchain interception and `36aab18` archived evidence.
Verdict: **accepted (experimental)** — initially conditional with no
Critical/High defects; two Medium issues (wrap-failure cleanup and COM-identity
scope) and Low residuals were fixed or explicitly scoped and re-verified.

## What was verified

- The wrapper implements all `IDXGISwapChain`/`IDXGIObject`/
  `IDXGIDeviceSubObject` methods with SDK signatures and forwards them.
- Normal-path refcount ownership is correct: the wrapper adopts the creation
  reference, starts at 1, deletes at zero and releases the real swapchain once.
- The stats struct is 80 bytes (version 1), the `.def` exports match the C
  symbols, and the probe requires exact counters: 1 wrapped swapchain,
  5 presents, 5 `S_OK`, 0 failed/occluded, 1 resize, last present/resize `S_OK`.
- The probe creates the pipeline, presents 3 frames, releases backbuffer
  references, resizes window and swapchain to 320x240, reacquires the RTV,
  presents 2 more frames, and reads back the first and resized frames.
- Archived checksums independently recomputed:
  256x256 `0x3e909f32e8ba2325`, 320x240 `0x428a84fa4e044325`.
- Release build with `/W4 /WX`, 48/48 tests, CTest 1/1; all existing translation
  probes and the default quick benchmark still pass.
- The archived report is honest about partial interception and no game process.

## Findings and fixes

### M1 — Wrap-allocation failure leaked outputs
`WrapSwapChain` returned `E_OUTOFMEMORY` after the real D3D11 call succeeded but
left the device, context and swapchain in the caller's out-parameters. Fixed:
the proxy now releases context, swapchain and device, nulls the out-parameters,
clears the feature level and returns the wrap error, matching the D3D11 failure
contract. The probe's failure cleanup is unchanged.

### M2 — QueryInterface bypass and COM identity
`QueryInterface` forwards interfaces the wrapper does not implement (including
`IDXGISwapChain1`/2/3/4) to the real object. This is accepted as probe-only
scope rather than implementing every newer interface: all methods called
through those interfaces — `Present1`, `ResizeBuffers`,
`GetLastPresentCount`, etc. — bypass the counters, and the returned interface
has a different COM identity from the wrapper. K-039, ADR-029, README,
COMPATIBILITY, PROJECT_STATE and HANDOFF now state the full consequence, not
only `Present1`.

### Low findings

- **L1** Stats getter had no size negotiation. Fixed: it takes a caller-provided
  `out_size` and refuses to write if the buffer is too small. The unit test
  calls it with an 8-byte buffer and verifies no write.
- **L2** Counters are independent relaxed atomics, not a coherent snapshot.
  Documented in the shared header and K-039; the probe is single-threaded.
- **L3** `present_ok` includes `DXGI_STATUS_OCCLUDED`. Documented in the struct;
  `present_s_ok` remains the strict counter, and BENCHMARKS labels both.
- **L4** `present_ok` could be true when `GetLastPresentCount` failed. Fixed:
  `present_ok` now requires the query to succeed and the count to reach the
  frame total.
- **L5** Unattempted present/resize operations could serialize HRESULT 0. Fixed:
  `present_attempted` and `resize_attempted` are recorded and serialized.
- **L6** Window resize result was ignored and only the swapchain extent was
  checked. Fixed: `ResizeWindowClient` verifies `SetWindowPos` and the client
  rectangle; `window_resize_ok` is serialized and required for `resize_ok`.
- **L7** Stale docs said “planning only” or “no DXGI/swapchain call is
  intercepted”, and PROJECT_STATE had duplicate swapchain rows. Fixed across
  PROJECT_STATE, ARCHITECTURE and COMPATIBILITY.
- **L8** Export test did not cover the stats functions. Fixed: the test checks
  both exports, too-small-buffer behavior and reset semantics.
- **L9** `vultra_bench`/`vultra_tests` did not depend on the proxy target. Fixed
  with `add_dependencies`.
- **L10** `swapchains_created` counts successfully wrapped swapchains; the
  header now says so.
- **L11** The recursion guard could free the proxy's own module. Fixed: the
  guard resolves its own module handle and never frees it.
- **L12** Readback did not check `RowPitch` and could leak a non-null staging
  texture on failure. Fixed: the row pitch is validated before reading and a
  non-null staging texture is released on creation failure.

## Follow-up

The fixes were committed with regenerated evidence (`942d2b3`, `1b4a977`).
Follow-up verification confirmed M1, the M2 probe-only scope, L1-L12, the clean
build, all probes, the quick benchmark and the archived report. Two Low
residuals remained: two docs still mentioned only `Present1`, and the
self-module guard left the `LoadLibrary` reference. Both were fixed; the
reviewer accepted the probe as experimental with no Critical/High/Medium
findings. Interception remains partial and probe-only.
