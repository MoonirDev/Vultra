# Agent 10 final review — T-099 replacement completion

- Date: 2026-12-09
- Reviewer: Agent 10 (independent security, compatibility and review)
- Reviewed state: HEAD `da88760` ("Complete replacement preload with async
  mode"), parent `c8a2b0e`; T-099 implementation commits `af1037b`, `397ab60`,
  `0bc340b` and `da88760`; worktree clean before this review.
- Scope: `src/translate/device_wrapper.hpp` (preload/async lifetime, shader hash
  private data, loader tests), `src/translate/d3d11_proxy.cpp` (preload call
  sites), `src/translate/swapchain_wrapper.hpp` (raw sidecar),
  `scripts/compare-raw.ps1`, `tests/vultra_tests.cpp`, and the T-099 docs in
  `BENCHMARKS.md`, `CHANGELOG.md`, `DECISIONS.md`, `KNOWN_ISSUES.md`,
  `PROJECT_STATE.md` and `TASKS.md`.
- Verdict: **Not clean enough to move T-099 from partial to completed.** No
  Critical or High findings. One Medium async-preload teardown lifetime defect
  must be fixed; the remaining shader-fallback, raw-sidecar, exception-boundary,
  test-coverage and documentation items are Low. Once the Medium is fixed,
  T-099 can move to completed with the Low residuals listed below.

I did not modify implementation, test, build or evidence files. This review
adds only this document and a temporary probe under `%TEMP%`.

## Scope and claim boundary

T-099 remains a hardening task for the one-draw precomputed replacement path.
The proxy loads a captured `rtv_after.bin`, verifies draw args, VS/PS hashes,
topology, viewport and scissor state/rect, requires a single Texture2D
mip-0/slice-0 RTV with a full-target viewport, uploads the full target and skips
the real draw only when all gates pass. It is not live Vulkan rendering inside
the game, not D3D11 state translation and not GPU interop. The underlying
replacement limitations (one immediate `DrawIndexed`, one sample, full-target
RGBA8, no MRT/instancing/indirect/depth/MSAA/BC/mips, precomputed output) remain
unchanged.

The delta adds raw Present-capture sidecars and a comparison guard, synchronous
and asynchronous preload, and shader-hash storage on the shader objects.

## Findings

No Critical or High findings.

| ID | Severity | Finding | Recommendation |
|----|----------|---------|----------------|
| M1 | Medium | Async preload has an unsafe static-teardown lifetime. `ReplacementCapture` declares `std::future<void> preload_future` before `directory`, the state fields and `pixels` (`src/translate/device_wrapper.hpp:2700-2728`). C++ destroys members in reverse declaration order, so `pixels`/`directory` are destroyed before the future's waiting destructor; if the process or proxy module unloads while the async worker is still in `LoadReplacementCapture`, the worker can write into already-destroyed `std::vector`/`std::string` state (use-after-destruction/UB). There is no explicit join or `DllMain` teardown; the unit test waits via `EnsureReplacementLoaded`, so it does not cover an in-flight teardown. A short-exit probe did not reproduce a crash, but the lifetime order is undefined regardless. | Add `~ReplacementCapture()` that waits for a valid `preload_future` before member destruction, or move `preload_future` after `pixels` so its destructor joins first; consider an explicit device/module teardown join. Add a teardown regression test where the worker is still running at exit. |
| L1 | Low | Private-data shader hashes are correct on the primary path, but the pointer-map fallback can still return a stale hash after pointer reuse. `RememberShaderHash` returns early when the hash is 0 and never erases map entries (`:48-57`); `LookupShaderHash` uses the map only when private data is absent (`:59-72`). A shader created at a reused address without private data (for example `CaptureDxbc` returned 0 because the DXBC directory is unavailable/full/over the 64 MiB or 4096-shader limit, or `SetPrivateData` was never called) can receive the old pointer's hash. The docs claim pointer reuse cannot return a stale hash (`BENCHMARKS.md:1510`, `KNOWN_ISSUES.md:434`), which is stronger than the implementation. | On every VS/PS creation, erase any stale map entry for the pointer before remembering the new hash (including the hash-0 path), or store a generation/validity marker on the object and refuse the map fallback when it is absent. Update the absolute claim. |
| L2 | Low | `compare-raw.ps1` silently bypasses the format guard when only one sidecar exists: after removing the candidate sidecar from a pair whose sidecars declared B8G8R8A8 and R8G8B8A8, the script compared the files and reported `exact_match=true`. A pair with both sidecars of different formats correctly throws. Missing both sidecars also proceeds for legacy compatibility. The raw writer ignores the sidecar `WriteFile` result and leaves any old sidecar in place on failure, so stale metadata can survive a new raw capture. The sidecar cannot corrupt the raw file (separate path, written after the raw file is closed). | Reject a one-sided sidecar pair (allow both missing only with an explicit legacy warning), check the sidecar write result, and delete/overwrite stale sidecars on raw-write failure. Optionally validate schema/bytes/format consistency in the script. |
| L3 | Low | The asynchronous worker's exceptions are safely captured by `std::future`; `EnsureReplacementLoaded` calls `wait()` (not `get()`), so no worker exception crosses the C ABI and `attempted`/`ok` fail closed. The synchronous `VULTRA_DRAW_REPLACE_PRELOAD=1` path calls `EnsureReplacementLoaded` directly from `extern "C"` `D3D11CreateDevice` (`src/translate/d3d11_proxy.cpp:118`, `:182`, `:218`) without a catch; a `std::bad_alloc` from the 64 MiB capture read or a `std::system_error` from a mutex can cross the C ABI. | Wrap the synchronous preload (and ideally the loader entry points) in `try/catch (...)` or make `PreloadReplacementIfRequested` `noexcept` with an internal failure marker; keep the async path's captured-exception behavior. |
| L4 | Low | The async preload test is weak and not isolation-clean. `replacement_loader_rejects_bad_manifests` sets `PRELOAD=async`, calls `PreloadReplacementIfRequested()`, then calls `EnsureReplacementLoaded()` and checks `global.ok` (`tests/vultra_tests.cpp:3970-3976`). This would also pass if the async path were replaced by a synchronous load or did nothing; it does not assert `replace-preload-async`, prove the first draw waited, or cover an in-flight teardown. It uses the process-global `ReplacementState` and leaves it loaded for the rest of the suite (no other test currently uses it). There are no tests for shader private-data lookup/fallback, pointer reuse, raw sidecars or `compare-raw.ps1`. | Assert the async marker with `VULTRA_DRAW_CAPTURE`, use a slow/latch-controlled capture to prove the wait, reset the global state, and add private-data/sidecar tests where practical. Keep the direct `ReplacementMatchesDraw`/real-draw fallback as a code-inspected residual. |
| L5 | Low | Status/documentation drift. `TASKS.md:124` now lists T-099 in the completed table with three residuals, but `DECISIONS.md:619` still says "T-099 partial ... raw metadata, hash lifetime and preload remain." `TASKS.md:125` still says T-104 has 125 tests while the suite now has 126. The TASKS residual list omits the new async teardown, shader map-fallback and sidecar metadata items. `BENCHMARKS.md:1510` and `KNOWN_ISSUES.md:434` overstate the shader/cross-format guarantees. | Update ADR-041 to completed-with-residuals, fix the T-104 count, add the new residuals to TASKS, and qualify the stale-hash/sidecar claims. |

### M1 detail

The ordering problem is independent of the worker's exception handling:

1. `PreloadReplacementIfRequested` starts `std::async` and stores the future.
2. `PreloadReplacementWorker` locks `state->mutex`, sets `attempted`, and calls
   `LoadReplacementCapture`, which writes `state->directory`, dimensions,
   hashes, checksums and `state->pixels`.
3. If the process exits before the first draw, the `ReplacementCapture` static
   destructor runs. It destroys `pixels`, the strings and the numeric fields
   (declared after the future) before it destroys `preload_future`; the future
   destructor then waits for the still-running worker.
4. The worker may write to the destroyed members during that wait. There is no
   explicit join at device/module teardown.

The async path has no self-deadlock and the first draw does wait: the
`preload_mutex` only guards the future handle, the worker only takes the state
mutex, and `EnsureReplacementLoaded` waits before locking the state mutex. The
defect is teardown ordering, not a lock cycle.

## Verification

### Tree, build and tests

- `git rev-parse HEAD` is `da88760b77880ea1b42a6b246412c533e7653bcc`; the
  worktree was clean before this review.
- `cmake --build build` reports `ninja: no work to do.`
- `build\bin\vultra_tests.exe` reports **126 test(s), 0 failure(s)**.
- CTest (`ctest --test-dir build --output-on-failure`) reports **1/1 passed**.
- `git diff --check a9f366d da88760` and `git diff --check` report no whitespace
  errors.

### Async/sync preload

A temporary standalone probe against the built header, with the archived
`%TEMP%\vultra-20mtd-draw1-final` capture, called
`PreloadReplacementIfRequested()` and then `EnsureReplacementLoaded()`:

- `=async`: `ok=1 attempted=1 width=1920 height=1080`; the draw log contained
  `replace-preload-async` followed by `replace-legacy-manifest`.
- `=1`: `ok=1 attempted=1 width=1920 height=1080`; the log contained
  `replace-legacy-manifest` and `replace-preloaded`.

This confirms the async worker starts and the markers are emitted; the code
path makes the first draw wait because `EnsureReplacementLoaded` waits on the
valid future before locking the state mutex. The probe does not make the worker
slow enough to observe the wait directly, and it does not exercise the static
teardown race; that is M1.

### Shader private data

- `ShaderHashGuid` is a fixed custom GUID; `RememberShaderHash` calls
  `ID3D11DeviceChild::SetPrivateData` with 8 bytes and retains the pointer map
  as fallback; `LookupShaderHash` checks private data first and requires an
  8-byte result (`src/translate/device_wrapper.hpp:41-72`).
- A new shader object receives no inherited private data, so the primary path
  cannot return the old object's hash after pointer reuse. The map fallback can
  still return a stale entry for an unremembered object at a reused address
  (L1).
- The custom GUID and direct device-child calls do not touch other private-data
  keys or the wrapped device's private data; no collision with known D3D11
  GUIDs is expected.

### Raw sidecar and compare-raw

- The sidecar is written to `raw_path + ".json"` only after the raw file is
  closed successfully (`src/translate/swapchain_wrapper.hpp:315-357`). The raw
  write is checked; the sidecar is a separate file and cannot truncate or
  overwrite the raw path.
- `scripts/compare-raw.ps1` reads `<raw>.json`, and if both sidecars are present
  and differ in `format_name` it throws `format mismatch`. I verified a
  B8G8R8A8/R8G8B8A8 pair is rejected.
- If one sidecar is missing, the script proceeds without a format check; after
  removing the candidate sidecar from a pair whose sidecars declared
  B8G8R8A8 and R8G8B8A8, the script accepted the comparison and reported
  `exact_match=true`. If both are missing it also proceeds for legacy
  compatibility. This is L2.
- The sidecar `WriteFile` result is ignored; a failed sidecar write leaves the
  raw file intact but silently removes the guard, and an old sidecar can remain.

### Documentation

- `TASKS.md:124` lists T-099 in the completed table with residual Low items, and
  `CHANGELOG.md:267-276`/`PROJECT_STATE.md:156` describe the new features with
  126 tests.
- `DECISIONS.md:619` still says T-099 is partial and that raw metadata, hash
  lifetime and preload remain, which is stale after this delta.
- `TASKS.md:125` still says 125 tests; the current suite is 126.
- The TASKS residual list does not mention the async teardown, shader map
  fallback or one-sided sidecar gap; BENCHMARKS/K-049 state the shader and
  cross-format guarantees more absolutely than the implementation. This is L5.

## Accepted residuals

- **Partial signature.** `draw_index`, input layout, CB/SRV identity, blend,
  depth/stencil and full RTV identity remain unchecked beyond the current
  args/hash/topology/viewport/scissor gate.
- **Real-draw fallback code-inspected.** `ReplacementMatchesDraw` and the
  `HookDrawIndexed` fallback are not directly unit-tested; only the loader is.
- **Sticky failed load (T-097 L6).** `attempted` is set before parsing, so a
  failed load disables replacement for the process.
- **Legacy scissor assumption.** Pre-T-117 manifests without scissor metadata
  are assumed full-target scissor-disabled; a scissor-enabled partial pre-T-117
  capture cannot be distinguished. The legacy marker makes it visible.
- **Deferred-context capture** remains uninstalled/staging only (T-095).
- **No fresh game/GPU run** was produced for this final delta. Async/sync
  preload was probed with the archived capture and the loader unit test; shader
  private data and sidecar behavior are code-inspected/manual-script tested.
- **Raw sidecar missing-one-sidecar behavior** is a Low tooling residual, not a
  raw-file corruption: the raw bytes are not modified by the sidecar path.

## Decision

**T-099 is not clean enough to move from partial to completed on this commit.**
No Critical or High findings. The single blocking item is M1: async preload's
`std::future` is declared before the state it joins, so process/module teardown
can destroy the loaded strings/vector before the future waits, allowing the
worker to touch destroyed state. Fix the teardown order (destructor wait or
move the future last) and add a teardown regression test. After that fix, the
Low items L1-L5 are acceptable residuals and T-099 can move to completed with
the existing partial-signature, code-inspected-fallback, sticky-load,
legacy-scissor and deferred-capture residuals explicitly listed.
