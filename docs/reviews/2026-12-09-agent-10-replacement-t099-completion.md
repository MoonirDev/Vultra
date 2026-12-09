# Agent 10 completion review — T-099 replacement hardening

- Date: 2026-12-09
- Reviewer: Agent 10 (independent security, compatibility and review)
- Reviewed state: HEAD `2e34c17` ("Test async preload teardown order"), parent
  `3d902b4` ("Fix async preload teardown and tighten T-099 guards"), which is
  based on `00c7d3b` (final-review record); worktree clean before this review.
- Scope: `src/translate/device_wrapper.hpp` (preload future placement, sync
  exception handling, hash-0 map erasure), `scripts/compare-raw.ps1`
  (one-sided sidecar handling), `tests/vultra_tests.cpp` (async marker/wait and
  teardown-order cases), and the T-099 status updates in `BENCHMARKS.md`,
  `DECISIONS.md` (ADR-041), `KNOWN_ISSUES.md`, `PROJECT_STATE.md` and `TASKS.md`.
- Verdict: **T-099 can move from partial to completed on this state, with Low
  residuals.** No Critical, High or Medium findings. M1 is fixed by member order;
  the async teardown test completes; the synchronous loader call is caught; the
  hash-0 map erasure and one-sided sidecar rejection close the specific L1/L2
  defects; the expected residual Lows remain. Five additional Low observations
  are listed below and should be kept in the T-099 residual list.

I did not modify implementation, test, build or evidence files. This review
adds only this document.

## Scope and claim boundary

T-099 remains an experimental one-draw precomputed replacement path. The proxy
loads a captured `rtv_after.bin`, verifies draw args, VS/PS hashes, topology,
viewport and scissor state/rect, requires a single Texture2D mip-0/slice-0 RTV
with a full-target viewport, uploads the full target and skips the real draw
only when all gates pass. It is not live Vulkan rendering inside the game, not
D3D11 state translation and not GPU interop. The underlying one-draw limitations
and the partial signature remain unchanged.

The delta fixes the prior final review's M1 and tightens the L1/L2 guards, and
adds the teardown-order test.

## Findings

No Critical, High or Medium findings.

| ID | Severity | Finding | Recommendation |
|----|----------|---------|----------------|
| L1 | Low | The one-sided sidecar case is fixed: `compare-raw.ps1` now throws `format sidecar missing` when exactly one sidecar is present (verified). The raw writer still ignores the sidecar `WriteFile` result and does not remove/refresh a stale sidecar when the raw or sidecar write fails (`src/translate/swapchain_wrapper.hpp:315-357`). The raw file itself remains intact; the format guard can be absent or stale. | Check `metadata_written`, delete/rewrite the sidecar on a failed raw/sidecar write, and consider validating sidecar `schema`/`bytes` in the script. |
| L2 | Low | The synchronous preload's `EnsureReplacementLoaded` call is now inside `try/catch (...)` (`src/translate/device_wrapper.hpp:2959-2967`), and the async worker's exceptions are captured by the future (`wait()` does not rethrow). The `std::wstring mode(text, length)` construction at `:2946` remains outside the catches and can in principle throw `std::bad_alloc` from `extern "C"` `D3D11CreateDevice`. | Wrap the whole `PreloadReplacementIfRequested` body in `try/catch`, or compare the fixed `text` buffer without allocating a `std::wstring`. |
| L3 | Low | The teardown test now creates a local `ReplacementCapture` with a valid async future and lets it be destroyed without an explicit wait (`tests/vultra_tests.cpp:3982-3988`). It completes and exercises the future-last order, but the 2x2 capture can finish before destruction, so it is timing-dependent rather than a deterministic proof; it makes no assertion. The async test now asserts `preload_future.valid()` and `replace-preload-async`, which is a real improvement, but it still leaves the process-global `ReplacementState` loaded and does not prove the wait or cover an in-flight teardown. | Use a slow/latch-controlled worker or a large capture in the teardown test; reset the global state after the async test and add a marker/wait assertion that cannot pass with a synchronous fallback. |
| L4 | Low | Status/docs are mostly fixed: ADR-041 says completed, `TASKS.md:125` says 126 tests, and BENCHMARKS/K-049 qualify the shader map fallback. `TASKS.md:124` still lists only malformed/prefixed key spellings, newline parsing and the code-inspected fallback; it omits the expected pointer-map fallback for shaders without private data and the new sidecar/sync/test Lows. ADR-041's status also omits the pointer-map/newline residuals, and the TASKS row's review reference is still the prior confirmation review. | Add the pointer-map fallback and the new Lows to the TASKS residual list, align ADR-041, and point the row at this completion review. |
| L5 | Low | A second static-teardown ordering edge remains: `ReplacementState()` is constructed before `DrawLogPath()` (the first async marker calls `WriteDrawLine` after the state is created), so the `std::wstring` in `DrawLogPath` is destroyed before `ReplacementState`. If the worker is still loading a legacy manifest at exit, it can call `WriteDrawLine("replace-legacy-manifest")` from `LoadReplacementCapture` while the future is waited on in `ReplacementState`'s destructor, touching the already-destroyed log-path string. The new teardown test uses a non-legacy manifest, so it does not cover this. | Construct/initialize `DrawLogPath` before `ReplacementState`, remove the worker-side legacy log, or add an explicit teardown join before static destruction; add a legacy-manifest teardown case. |

### Expected residuals

These are the previously accepted, still-open Low items and do not block
completion:

- Malformed/prefixed key spellings are treated as legacy, and parsing remains
  line-oriented/newline-lenient.
- The pointer map remains a fallback for shaders without private data; private
  data is primary, and hash-0 creations now erase stale map entries.
- `ReplacementMatchesDraw` and the real-draw fallback remain code-inspected, not
  directly unit-tested.
- Sticky failed load (T-097 L6): `attempted` is set before parsing.
- Legacy pre-T-117 scissor metadata is assumed full-target scissor-disabled; the
  legacy marker makes it visible.
- Deferred-context capture remains uninstalled/staging only (T-095).

## Verification

### M1 — async preload teardown

- `ReplacementCapture` now declares `preload_future` **last**, after
  `pixels`/`directory` and all state fields
  (`src/translate/device_wrapper.hpp:2709-2739`). Member destruction is reverse
  declaration order, so the future's waiting destructor runs before the fields
  it protects are destroyed. The worker can no longer write into destroyed
  `std::vector`/`std::string` members during process or module teardown.
- The async and synchronous paths still use separate `preload_mutex`/`mutex`
  locks; `EnsureReplacementLoaded` waits on a valid future before locking the
  state mutex. No self-deadlock was found.
- The new local-teardown case (`tests/vultra_tests.cpp:3982-3988`) destroys a
  local capture with a started async worker and no explicit wait; the full suite
  completes, and 126/126 tests pass. The test is timing-dependent (L3), but the
  member-order fix is correct by inspection.

### Synchronous/async exception boundary

- The synchronous `EnsureReplacementLoaded` call is inside `try/catch (...)`;
  the async `std::async` launch is also inside `try/catch`; the worker's
  exceptions are stored by `std::future` and `wait()` does not rethrow. Async
  worker exceptions therefore cannot cross the C ABI and fail closed.
- The remaining `std::wstring mode` allocation outside the catches is the L2
  edge. It is tiny and allocation-failure-only, but the function is not strictly
  `noexcept`.

### Cross-static teardown note

- The future-last fix protects the `ReplacementCapture` members, but
  `DrawLogPath()`'s function-local `std::wstring` is constructed after
  `ReplacementState()` (the async marker is written after the state is created)
  and is therefore destroyed first at process exit. A worker still loading a
  legacy manifest can call `WriteDrawLine` after that destruction. This is the
  narrow L5 residual; the local teardown test uses a non-legacy manifest.

### Shader hashes

- `RememberShaderHash` now erases the vertex/pixel map entry when the incoming
  hash is 0 (`src/translate/device_wrapper.hpp:48-58`), so a new shader at a
  reused address that is created through the hook without private data cannot
  inherit the old pointer's map entry.
- Private data remains primary and object-owned; the map is only the fallback for
  shaders without private data (the expected residual). The custom GUID does not
  replace other private-data keys; no known D3D11 GUID collision is expected.
- Docs now qualify the guarantee (`BENCHMARKS.md:1510`,
  `KNOWN_ISSUES.md:434`); TASKS still omits the pointer-map residual (L4).

### Raw sidecars and compare-raw

- The sidecar writer still writes after a successful raw close and cannot
  truncate/overwrite the raw path; the raw bytes are safe.
- I verified with `scripts/compare-raw.ps1` (PowerShell execution policy bypass
  for the test):
  - Both sidecars present with B8G8R8A8 vs R8G8B8A8: throws `format mismatch`.
  - One sidecar present: throws `format sidecar missing`.
  - Both sidecars missing: proceeds (legacy compatibility).
- The writer's ignored sidecar write result and stale-sidecar case remain L1.

### Status/docs

- ADR-041 now says T-099 completed hardening with residual malformed-key parsing
  and code-inspected fallback (`DECISIONS.md:619`).
- `TASKS.md:125` now says 126 tests; `TASKS.md:124` is in the completed table
  with residual Lows, but omits the pointer-map fallback and the new Lows (L4).
- BENCHMARKS/K-049 qualify the shader map fallback; the TASKS row should be
  aligned with this completion review.

### Build and tests

- `git rev-parse HEAD` is `2e34c176a385666a096522632bc103461882802c`; the
  worktree was clean before this review.
- `cmake --build build` reports `ninja: no work to do.`
- `build\bin\vultra_tests.exe` reports **126 test(s), 0 failure(s)**.
- CTest (`ctest --test-dir build --output-on-failure`) reports **1/1 passed**.
- `git diff --check 00c7d3b 2e34c17` and `git diff --check` report no whitespace
  errors.
- No fresh game/GPU run was produced for this completion review; the async,
  sync, private-data and sidecar paths are unit/code/manual-script verified.

## Decision

**T-099 can move from partial to completed on this state.** No Critical, High or
Medium findings. M1 is fixed by moving the future after the state it joins; the
teardown test completes; the synchronous loader call is caught; hash-0 map
erasure and one-sided sidecar rejection close the specific L1/L2 defects; and
the docs/status are now substantially aligned.

The expected residuals remain accepted: malformed/prefixed key spellings and
newline-only parsing, the pointer-map fallback for shaders without private data,
and the code-inspected `ReplacementMatchesDraw`/real-draw fallback. The
additional Lows are the sidecar writer failure/stale metadata, the sync
`std::wstring` allocation outside the catch, the timing-dependent teardown test
(and global async test state), the TASKS residual-list update, and the
`DrawLogPath` cross-static teardown edge for a legacy-manifest worker. Add those
to the T-099 residual list; they do not block completion.
