# Agent 10 review - T-095 deferred-context draw capture

- Date: 2026-12-09
- Reviewer: Agent 10 (independent security, compatibility and review)
- Reviewed state: uncommitted working tree at HEAD `c66676c` (source hashes
  recorded during review; `device_wrapper.hpp` 191,206 bytes,
  `d3d11_test_app.cpp` 50,949 bytes, `verify-deferred-capture.ps1` 9,565 bytes).
- Scope: `src/translate/device_wrapper.hpp`, `src/apps/d3d11_test_app.cpp`,
  `scripts/verify-deferred-capture.ps1`, `docs/DEFERRED_CAPTURE.md`, the T-095
  documentation/evidence, and the vtable-index/thread/lifetime behaviour of the
  new hook model.
- Verdict: **Accept as experimental. No blocking defect was found for the
  validated single-threaded, per-context-vtable synthetic scope.**
- I did not modify implementation, tests, or evidence. Temporary probes were
  built and run under `%TEMP%\vultra-t095-probe`; one stray `probe.obj` created
  in the repository root by my first compile was removed immediately.

## Verification

- I independently reran `scripts/verify-deferred-capture.ps1 -KeepRaw` against
  the final build and it passed every assertion (48/48), including the decoy
  association, VS/PS CB bytes, blend fields and centre pixels. The archived
  evidence (`docs/benchmarks/2026-12-09-t095-deferred-capture/`, 13:49) matches
  the final manifest format and contains `texture_srv_most=0`,
  `texture_srv_mips=1`, full blend fields and `sample_mask`.
- The 12 patched indices were checked against the Windows SDK
  `d3d11.h` `ID3D11DeviceContextVtbl`: 11 `VSSetShader`, 12 `DrawIndexed`,
  13 `Draw`, 18 `IASetVertexBuffers`, 20 `DrawIndexedInstanced`,
  21 `DrawInstanced`, 33 `OMSetRenderTargets`, 38 `DrawAuto`,
  39 `DrawIndexedInstancedIndirect`, 40 `DrawInstancedIndirect`,
  58 `ExecuteCommandList`, 114 `FinishCommandList`. All are correct.
- A temporary out-of-tree probe confirmed on the installed NVIDIA runtime that
  the immediate and deferred contexts have distinct vtables, that
  `CopyResource`/`FinishCommandList`/`ExecuteCommandList`/`Map` work in the
  documented order, and that `CreateDepthStencilState` normalizes unused
  zero-initialised depth/stencil fields to D3D11 defaults. The manifest's
  `depth=0 depth_write=1 depth_func=2 stencil_read=255 ...` line is therefore
  correct state from the probe, not a capture defect. The verification script
  does not assert those fields (N7).
- The implementation reports 126/126 unit tests and CTest 1/1; I did not rerun
  the unit suite, but no test source changed in T-095.

## Findings

### Blocking findings

None. H1 (process-wide originals across immediate/deferred vtables) is
structurally fixed: originals are keyed by the live vtable, resolved per call,
and map entries are never erased, so element pointers remain valid across
rehash. The synthetic probe exercises two deferred contexts with distinct
vtables and the decoy-list rejection.

### Non-blocking findings

| ID | Severity | Finding | Recommendation |
|----|----------|---------|----------------|
| N1 | Medium | `PatchHookSlot` performs an unlocked read-modify-write of vtable entries (`src/translate/device_wrapper.hpp:2920-2936`) and `RepatchDrawHooks` calls it for 12 slots on every `VSSetShader`/`IASetVertexBuffers`/`OMSetRenderTargets` hook (`:2938-2969`, callers `:2711-2741`). If two contexts share a vtable and patch concurrently, one thread can pass the "not hook" check, then read the other's newly written hook into `*original`, producing self-recursion. There is also no fast already-patched path, so capture-enabled state calls perform up to 24 `VirtualProtect` calls each. | Serialize patching per vtable (or use a compare-exchange loop) and add a read-only fast path before `VirtualProtect`. Re-measure state-call overhead in capture mode. |
| N2 | Medium | `DeferredDrawCapture::recorder` is a raw context pointer with no reference or invalidation (`:2038-2053`). A deferred context destroyed before `FinishCommandList` leaves `active`/`claimed` set; if a later context reuses the address, `AttachDeferredCommandList` (`:2522-2534`) accepts its list and `CompleteDeferredDrawCapture` (`:2462-2520`) can publish the stale draw under the new list. The docs say destruction before Finish is untested (`docs/DEFERRED_CAPTURE.md:102-104`) but not that a stale capture can later complete. | Hold an AddRef on the recorder for the capture's lifetime, or store a unique context token; abandon the capture when the recorder is released. |
| N3 | Low | `deferred_status.txt` writes `constant_buffers=capture.constant_buffers.size()` (`:2505-2517`). Failed `ReadBufferReadback` calls zero the manifest bytes (`:2480-2489`), but the status count still includes those staged entries, so it can report more CBs than were written. | Count successful readbacks, or record `constant_buffers_ok` separately. |
| N4 | Low | The immediate and deferred paths share `VULTRA_DRAW_FULL_DIR` and the same `manifest.txt`/`vb.bin`/... names. If both are enabled, the deferred claim calls `RemoveDeferredCaptureFiles` (`:2083-2099`, `:2226`) and can delete an immediate capture's files; the immediate path writes the same manifest (`:1712`, `:1920-2023`). No test enables both. | Use a deferred subdirectory or deferred-prefixed file names, or reject simultaneous capture. |
| N5 | Low | Every hook silently skips forwarding when `OriginalsForContext` or the specific original is null; `HookExecuteCommandList` (`:2880-2887`) then drops the game's command list entirely, while `HookFinishCommandList` returns `E_FAIL` (`:2889-2905`). In normal operation the table is inserted before patching, so this is not reachable, but the failure mode is silent and severe. | Log a distinct failure and, where possible, forward through a safe fallback; do not return without executing an `ExecuteCommandList`. |
| N6 | Low | The deferred staging copies are recorded before the draw but execute at `ExecuteCommandList` time. A game that updates a dynamic/constant buffer after `FinishCommandList` and before execution can change the bytes the capture reads; `PrepareBufferReadback` (`:1888-1907`) does not check usage or mapped state. This is not stated in the limits. | Document the snapshot-timing limitation and/or reject mapped/dynamic sources; validate with a deferred capture whose CB is updated before execution. |
| N7 | Low | The probe proves decoy rejection, blend capture and CB bytes, but it does not assert depth/stencil/rasterizer fields, the independent-blend second target, failed-readback zeroing, claim reset after a completed capture, abandonment, early command-list `Release`, multiple capturing contexts, vtable re-patch, shared vtables, or non-indexed deferred `Draw` (`src/apps/d3d11_test_app.cpp:312-560`, `scripts/verify-deferred-capture.ps1:117-177`). | Add these assertions/tests before broadening the claim; at minimum assert the depth/stencil/raster fields already present in the manifest. |
| N8 | Low | `ContextHookOriginals::deferred` is assigned in `EnsureHookTable` but never read (`:2661-2676`, `:2907-2917`), and `first_for_vtable` is a separate unlocked check used only for logging (`:3915-3948`). `InstallDrawHooks` also ignores `PatchHookSlot` failures. | Remove the dead field or use it for validation; check patch results and log failures. |

## Test-quality answer

The decoy probe does prove the association: it executes the unrelated command
list first and asserts that neither `manifest.txt` nor `deferred_status.txt`
exists, then executes the recording list and asserts both appear and the target
pixels are correct. Full blend primary fields, blend factor, sample mask and VS/PS
CB0 bytes are exercised and byte-checked. Missing coverage is listed in N7;
the depth/stencil and rasterizer claims are present in the manifest but not
gated by the script, and no failure/abandonment/claim-reset path is exercised.

## Documented limits accepted (not findings)

- One capture slot; a command list never executed keeps the slot and staging
  resources until process exit (`docs/DEFERRED_CAPTURE.md:84-88`).
- Vertex-buffer slot 0 only on the deferred path; the immediate path keeps 16.
- Deferred instanced/indirect draws are forwarded but not captured.
- No depth/stencil resource readback or depth-tested replay.
- No real-game deferred capture; non-NVIDIA runtimes untested.
- Shader hashes are zero unless a compiler proxy is staged.
- Deferred contexts created through `ID3D11Device1/2/3` bypass the wrapper.
- Command lists executed more than once, cross-thread/shared-vtable contexts
  and overlays remain untested; no Vulkan replay of a deferred capture.
- The 48/48 synthetic result is a single-draw, single-adapter probe, not
  real-game coverage.

## Decision

**T-095 is accepted as an experimental deferred-context capture path.** The
prior High H1 is closed for the validated runtime, the vtable indices are
correct, the finish/execute association rejects the decoy list, the staged
readback path is legal on the tested NVIDIA runtime, and the evidence is
internally consistent. N1 and N2 are the only findings that should be fixed
before claiming shared-vtable/multithreaded or broader real-game support; N3-N8
are follow-ups. No real-game deferred capture is claimed.

## Follow-up verification (2026-12-09, after fixes)

Reviewed final working tree: `device_wrapper.hpp` 192,925 bytes,
`d3d11_test_app.cpp` 51,269 bytes, `verify-deferred-capture.ps1` 10,435 bytes,
`DEFERRED_CAPTURE.md` 7,767 bytes. I reran
`scripts/verify-deferred-capture.ps1 -KeepRaw` against the current build:
**65/65 assertions pass**, `deferred-capture=pass`. The fresh run contains
`release-recorder` before `execute-decoy`/`execute-main`, `deferred_status.txt`
has `constant_buffers=2`, and its draw log has no `install-incomplete` or
`hook-missing` entries. The archived evidence timestamp (14:00:12) post-dates
the current binaries (app 13:59:58, proxy 13:58:36).

| ID | Status | Verification |
|----|--------|--------------|
| N1 (Medium) | **Closed** | `PatchHookSlot` now checks for the already-installed hook before any `VirtualProtect` and refuses to store a hook as the original (`src/translate/device_wrapper.hpp:2956-2977`). `PatchAllHookSlots` is serialized by `HookTableMutex` in both `RepatchDrawHooks` (`:3018-3033`) and `InstallDrawHooks` (`:3979-4003`), closing the unlocked read-modify-write/self-recursion race. `InstallDrawHooks` verifies all 12 slots with `HookSlotsComplete` (`:2979-2992`) and logs `install-incomplete` on failure. Residual Low: state-binding hooks still take the global hook-table mutex and compare 12 slots per call, but there are no `VirtualProtect` syscalls in the common path. |
| N2 (Medium) | **Closed** | `BeginDeferredDrawCapture` AddRefs the recorder (`:2237`) and `ReleaseDeferredCapture` releases it (`:2072-2084`). The probe releases `deferred_main` immediately after `FinishCommandList` and nulls the pointer (`src/apps/d3d11_test_app.cpp:515-522`), and the capture still completes after `ExecuteCommandList`. A stale-reused-address capture is no longer possible while the capture holds the reference; the remaining retention-until-execution/process-exit cost is documented (`docs/DEFERRED_CAPTURE.md:89-92`). |
| N3 (Low) | **Closed** | `constant_buffers_written` counts only successful `ReadBufferReadback` calls (`src/translate/device_wrapper.hpp:2484-2494`) and is what `deferred_status.txt` reports (`:2510-2521`); failed reads still zero the manifest byte counts. |
| N5 (Low) | **Closed as reporting** | `ReportMissingHook` exists (`:2711-2715`) and is called from all draw, state-binding, `ExecuteCommandList` and `FinishCommandList` hooks (`:2721-2939`). The no-original `ExecuteCommandList` path still cannot forward (there is no fallback pointer), but it is no longer silent. Reporting is limited to `VULTRA_DRAW_CAPTURE` being configured. |
| N8 (Low) | **Closed** | `ContextHookOriginals` no longer has the dead `deferred` field (`:2666-2680`); `EnsureHookTable` reports creation via an out-parameter (`:2941-2954`); install completeness is checked and logged (`:3997-4002`). |
| N7 (Low) | **Addressed** | The script now asserts independent blend, second-target fields, sample mask, depth/stencil, rasterizer and scissor state (`scripts/verify-deferred-capture.ps1:117-154`), and 65/65 pass. Remaining Low test-breadth gaps: failed-readback zeroing, claim reset/second capture, abandonment, multiple capturing contexts, shared vtables and a non-indexed deferred `Draw`. |
| N4 (Low) | **Documented follow-up** | Immediate/deferred directory and filename collision is now explicitly documented (`docs/DEFERRED_CAPTURE.md:97-99`, `KNOWN_ISSUES.md:683-684`); not fixed. |
| N6 (Low) | **Documented follow-up** | Staging copies execute at `ExecuteCommandList` time, so buffer updates between Finish and execution change the captured bytes (`docs/DEFERRED_CAPTURE.md:93-96`, `KNOWN_ISSUES.md:681-683`); not fixed. |

**Follow-up verdict:** **N1 and N2 are closed. N3, N5 and N8 are closed; N5 is
closed at the reporting level, not by adding a fallback forwarder. N7 is
addressed for the manifest fields; the remaining test-breadth gaps and the
documented N4/N6 limits are non-blocking follow-ups.** The experimental
acceptance in the original decision stands; no real-game coverage is claimed.
