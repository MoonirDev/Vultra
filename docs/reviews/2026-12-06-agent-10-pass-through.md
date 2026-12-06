# Independent review — D3D11 pass-through and windowed probes

- Date: 2026-12-06
- Reviewer role: Agent 10 (Security / Compatibility / Review)
- Reviewed commits: `4622c66` (T-048), `313f1ea` (report), `949a7c5` (T-050), `f27efe2` (report)
- Verdict: **Conditional accept as experimental pass-through evidence.** No
  reject-level defect in the forwarding, window, swapchain, readback or cleanup
  paths exercised on this machine. Two Medium findings were required before
  using the proxy/staging code beyond the one-shot probe; fixes are recorded
  below. Follow-up verification is T-055.

## Verified

- All three D3D11 exports are present with the SDK signatures and exported
  undecorated on x64; the proxy imports no `d3d11.dll`/`dxgi.dll` and has no
  `DllMain`.
- `LoadRealD3D11()` loads `System32\d3d11.dll` by absolute path, uses a
  case-insensitive recursion guard, and returns
  `HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND)` on failure.
- T-048 fresh run: direct and proxy both `0x00000000`, 11_1 hardware,
  device/context created, export addresses differ, proxy reports System32, temp
  directory removed.
- T-050 fresh run: 256x256 BGRA8 discard swapchain, hardware 11_1, clear and
  readback verified, `Present` `0x00000000`, both checksums
  `0x3e909f32e8ba2325`; the checksum was independently confirmed as FNV-1a over
  256 rows of BGRA `{191,127,64,255}`.
- Translation modes run before Vulkan initialization; mode exclusivity and exit
  codes are correct.
- No System32 writes, injection, hooking, registry changes, game process or
  third-party binary. The visible probe window and desktop requirement are
  documented.
- Docs accurately limit the probes to forwarding/clear/readback/present; no
  shader, scene, DXGI proxy, command interception or game compatibility is
  claimed.

## Findings and disposition

| ID | Severity | Finding | Disposition |
|----|----------|---------|-------------|
| M1 | Medium | Proxy lazy initialization was not thread-safe; concurrent first calls could leak a module reference and race on the path string. | **Fixed.** `LoadRealD3D11()` now uses `InitOnceExecuteOnce` over a single state struct. The diagnostic export uses the same initialization. The proxy now also reports the actual loaded module path. |
| M2 | Medium | Staging directories were predictable and not created exclusively; reparse points and cleanup results were not checked, weakening the absolute "System32 is never modified" claim. | **Fixed.** A shared `StagedProxy` helper creates a unique directory via `GetTempFileNameW` + exclusive `CreateDirectoryW`, rejects reparse points, copies the DLL, loads it explicitly, and checks `FreeLibrary`/`DeleteFileW`/`RemoveDirectoryW`. Both probes use it and report `cleanup_ok`/`cleanup_error`. |
| L1 | Low | `Present` success accepted `DXGI_STATUS_OCCLUDED`, so "presented once" could be claimed without a displayed frame. | **Fixed.** `present_ok` requires `present == S_OK`; the HRESULT is recorded. |
| L2 | Low | Cleanup/module lifetime was unchecked; the proxy cached its real DLL handle. | **Fixed/documented.** Staging and direct-module cleanup are checked and reported. The proxy still caches the real module for its lifetime; this is documented and benign for a one-shot process. |
| L3 | Low | `driver_type` was the requested type, and `proxy_forwarded_to_system32` trusted the reported path. | **Fixed.** The field is now `driver_type_requested`, and the proxy returns the actual `GetModuleFileNameW` path of the loaded System32 module. The windowed report adds format/effect/buffer count/clear color/readback HRESULT. |
| L4 | Low | Documentation wording implied the proxy forwards clear/present; ADR-024 said "accepted" while review was open. | **Fixed.** Docs now say device/swapchain creation is forwarded and clear/readback/present run on the real D3D11 objects. ADR-024 remains experimental pending T-055. |
| L5 | Low | The proxy is not a drop-in `d3d11.dll`: `D3D11CreateDeviceForD3D12` is omitted and `D3D11On12CreateDevice` is untested; it imported the VC runtime. | **Fixed/documented.** K-032 states the non-drop-in scope. The proxy is now statically linked (`KERNEL32` only in `dumpbin /dependents`). |
| L6 | Low | Probe tests were JSON-shape only; window/readback robustness gaps. | **Improved.** Added staging success/failure tests and proxy export tests. The window class is unique per process, the window is fixed-size, `mapped.pData` is checked, and readback uses the actual staging dimensions. End-to-end device/swapchain probes remain manual CLI runs. |

## Remaining gaps

- The proxy is still not a drop-in `d3d11.dll`; only three creation exports are
  covered and no DXGI proxy exists.
- No shader-driven scene, command interception, shader extraction, launcher
  activation or game compatibility is implemented.
- `D3D11On12CreateDevice` is exported but not exercised.
- The real System32 module handle cached by the proxy is not released; benign
  for the one-shot probe process.

## Follow-up

T-055 verified the M1/M2 and Low fixes on the current tree:

- `InitOnceExecuteOnce` proxy initialization; no remaining check/load/assign
  race. The diagnostic export returns the actual loaded System32 path.
- Shared `StagedProxy` creates an exclusive unique directory, rejects reparse
  points, uses explicit load flags and checks cleanup. No `vul*.tmp` directories
  remained after fresh runs.
- Static-CRT proxy depends only on `KERNEL32.dll`; all four exports remain.
- `Present` requires `S_OK`; readback/format/effect/buffer count/clear color/
  dimensions are recorded; `mapped.pData` is checked.
- Schema-2 reports match fresh runs; `cleanup_ok=true`; checksums unchanged;
  build `2026-12-06T21:48:01Z 6b5ea0045202`.
- 37/37 tests and CTest 1/1 at verification; staging success/failure and proxy
  export tests present.

Low residuals (non-blocking): stage-failure cleanup errors are now propagated,
but exhaustive cleanup-failure tests are not present; the proxy caches the real
System32 module for its process lifetime; the unique window class/fixed-size
style are code-level and now also serialized as `window_class`/`fixed_size`.

**Verdict: T-049 fixes verified; accepted as experimental with Low residuals.**
No Critical, High or Medium findings remain.
