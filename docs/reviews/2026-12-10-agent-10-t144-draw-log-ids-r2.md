# Independent review r2 - T-144 draw-log test fixes

Reviewer: Agent 10 (independent review)
Date: 2026-12-10
Scope: commit `af66eb5` (`Fix draw-log test setup and log the first bound RTV`),
covering `src/translate/device_wrapper.hpp` and `tests/vultra_tests.cpp`;
commit `e949729` (`Record T-144 review fixes as source-only`), covering
`CHANGELOG.md`, `COMPATIBILITY.md`, `KNOWN_ISSUES.md`, `PROJECT_STATE.md`,
`TASKS.md` and the implementer response in
`docs/reviews/2026-12-10-agent-10-t144-draw-log-ids.md`. I also checked the
unchanged `docs/GOAL_STATUS.md` T-144 entry for consistency. This review
responds to that file. HEAD is `e949729`; the working tree was clean before this
review file, which is the only file I created.

Context: the previous review required (H1) setting `VULTRA_DRAW_CAPTURE` before
`InstallDrawHooks` and making the cached path resettable, and (M1) scanning for
the first non-null RTV or documenting slot-0-only semantics plus a hole test.
The test and bench binaries remain blocked by Smart App Control (Device Guard
4551), so this is a static, source-only review. I did not execute
`vultra_tests`, `vultra_bench`, a WARP device or a live metadata scan, and I did
not attempt a Smart App Control workaround.

Method: diff review of both commits; line-by-line inspection of
`DrawLogPath`, `ResetDrawLogPathCacheForTests`, `WriteDrawLine`, `LogDraw`,
`InstallDrawHooks`, `HookDrawIndexed`, `HookOMSetRenderTargets` and
`ScopedEnv`; tracing of the full-suite registration order from
`replacement_loader_rejects_bad_manifests` through
`frame_events_record_clear_copy_resolve_ids`; review of the draw-log parser,
the flush/read/cleanup order and the status documents. I also checked the
D3D11 contract for holes in the render-target array. No source, tests or tracked
documentation were modified.

## Verdict: accept

No required fixes. The H1 and M1 findings are resolved in source. The cache is
initialized before hook installation, the test now resets the cached path while
the test environment is visible, and the reset after the block happens after
`ScopedEnv` restoration so the stale preload path cannot be re-cached. `LogDraw`
now records the first non-null RTV slot, and the added slot-0-hole draw targets
that behavior. The status documents remain honestly source-only: no execution or
pass count is claimed, and the SAC block is stated. The remaining observations
are Low and non-blocking. Runtime verification is still outstanding and must not
be claimed until the binary can run.

## Findings by severity

### High

None.

### Medium

None.

### Low

#### L1 - The reset function is test-only, but it is not reader-safe if ever called concurrently with a draw

`DrawLogPath()` has a lock-free fast path that returns a reference into
`DrawLogPathStorage().path` (`src/translate/device_wrapper.hpp:2704-2719`).
`ResetDrawLogPathCacheForTests()` takes the initialization mutex and clears that
same string (`:2721-2725`). The mutex serializes initialization against reset,
but readers do not take it. If reset were called while another thread was in
`LogDraw()`/`WriteDrawLine()`, that thread could hold a reference to the string
while it is cleared, or could load `initialized == true` just before the reset
stores false and then use the cleared string. That is a data race, not a
defined "logging turns off" transition.

In the current tree the function has no production callers; the only call sites
are the two in this test (`tests/vultra_tests.cpp:6403`, `:6496`), which run on
the single-threaded test runner with no draw in flight and all preload futures
joined. The function name also makes its test-only intent clear. This is
therefore Low and not a blocker for T-144, but a short comment stating "call
only while no draw/log writes are in flight" would make the precondition
explicit. A reset-safe reader would require a different storage/ownership
design (for example a shared immutable path snapshot), which is not justified
for a test-only hook.

#### L2 - The end-of-test reset is not exception-safe and is skipped by early returns

`ResetDrawLogPathCacheForTests()` at `tests/vultra_tests.cpp:6496` is a plain
statement after the `if` block. A failing `CHECK` inside the block unwinds
through `ScopedEnv` (restoring the environment) but never reaches `:6496`; the
three early returns at `:6338`, `:6348` and `:6364` also skip it. In those paths
the cache can retain this test's path (failure before cleanup) or the earlier
preload path (device creation failure before the first reset). No later test
currently consumes `DrawLogPath`, so the practical impact is nil, and a failing
test already stops the suite from being clean. A small RAII guard for the cache
would close the hygiene gap if the test grows.

#### L3 - The hole assertion does not directly assert that the second target's IDs are nonzero

The test asserts `rtv_ids[0] != 0`, `rtv_ids[0] == rtv_ids[1]` and
`rtv_ids[2] != rtv_ids[0]`, then `rtv_ids[3] == rtv_ids[2]`
(`tests/vultra_tests.cpp:6484-6493`). Because slot-0-only logging would produce
a nonzero ID for draw 3 and `0` for the hole draw, the targeted M1 regression is
caught by the last equality. However, if `RenderTargetId(rtv2)` itself ever
returned zero, draw 3 and the hole draw would both log zero and the equality
would pass vacuously. Adding explicit `rtv_ids[2] != 0` and
`resource_ids[2] != 0` checks (and the same for index 3) would make the intent
stronger. This is test-strength only; the current assertions are sufficient for
the M1 fix under the documented ID helper contract.

#### L4 - Minor code/doc nits

- `DrawLogPathState::initialized` (`src/translate/device_wrapper.hpp:2686`) is
  unused; the real flag is the separate `DrawLogPathInitialized()` atomic. The
  dead field is harmless but slightly misleading.
- K-070 still says "the draw log grows with every draw"
  (`KNOWN_ISSUES.md:1009`), although draw lines stop at
  `VULTRA_DRAW_CAPTURE_LIMIT` (default 1000). This is the prior review's L6 and
  remains imprecise, but it is disclosed as a limitation rather than a claimed
  guarantee.
- The prior Low notes on pointer-keyed aliasing, unbounded ID maps,
  unchecked `snprintf`, deferred-context zero IDs, offset-based parsing and
  RTV/resource-domain distinctness remain unchanged. K-070 now also states that
  only one target identity is recorded per draw, which addresses the prior L3.

## Verified-correct points

1. **H1 environment-before-hooks and cache visibility are fixed.**
   The test creates `ScopedEnv draw_log` and sets `VULTRA_DRAW_CAPTURE` at
   `tests/vultra_tests.cpp:6400-6402`, calls
   `ResetDrawLogPathCacheForTests()` at `:6403`, and only then calls
   `InstallDrawHooks(context)` at `:6404`. `InstallDrawHooks` gates on
   `DrawLogPath()` (`src/translate/device_wrapper.hpp:8279-8282`), and
   `DrawLogPath()` now resolves the environment after the reset, so a clean
   process installs the hooks instead of returning early. In suite order the
   reset at `:6403` discards the `preload.log` path cached by
   `replacement_loader_rejects_bad_manifests` (`tests/vultra_tests.cpp:4986-4999`),
   so draws are written to this test's `draw-log.txt` rather than the deleted
   preload directory.

2. **The end-of-block reset occurs after the environment is restored.**
   `ScopedEnv draw_log` is declared inside the resource-valid `if` block and is
   destroyed at the closing brace at `:6495`, before the reset at `:6496`.
   Resetting after restoration clears the test path and leaves the cache
   uninitialized, so the next `DrawLogPath()` call in a later test (if any)
   observes the restored process environment, not the deleted test path. This
   is the correct ordering; resetting before the `ScopedEnv` destructor would
   have re-cached the test path and reintroduced H1.

3. **The cache refactor preserves normal draw-log behavior.**
   The initialization is a standard double-checked pattern: acquire load, mutex,
   relaxed re-check, environment read, string assignment, then a release store
   of `initialized` (`src/translate/device_wrapper.hpp:2704-2715`). After
   initialization, the common path is one atomic acquire load and no environment
   read, so normal draw logging is not made slower by a per-draw
   `GetEnvironmentVariableW`. The mutex is only on first use and reset. The
   concurrency caveat is L1, which does not apply to production because reset
   has no production callers.

4. **M1 first-non-null RTV logging is implemented correctly.**
   `LogDraw` scans all `D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT` slots and breaks
   at the first non-null view (`src/translate/device_wrapper.hpp:2856-2866`).
   `RenderTargetId` and `GetResource`/`ResourceId` are called before the view
   release loop at `:2867-2874`; `GetResource` AddRefs the resource and that
   reference is released exactly once on the non-null path. The slot count and
   release loop are unchanged, and the `rtv=` count still counts every bound
   target while `rtv_id`/`rtv_resource_id` now describe the first non-null one.

5. **The slot-0-hole draw is legal and exercises the intended path.**
   `ID3D11RenderTargetView* hole_slots[2] = {nullptr, rtv2}` followed by
   `OMSetRenderTargets(2, hole_slots, nullptr)` and `DrawIndexed`
   (`tests/vultra_tests.cpp:6455-6457`) is a valid D3D11 hole: Microsoft's
   `OMSetRenderTargets` remarks state that any combination of the eight slots
   may be set or unset. The same `{nullptr, view}` pattern is already used by
   the existing `aperture_sprite_blit_rejects_non_slot_zero_states` test, which
   asserts that `OMGetRenderTargets` returns null in slot 0 and the view in slot
   1 (`tests/vultra_tests.cpp:7094-7105`); that test is recorded as passing in
   the project's executed-suite documentation. `LogDraw` writes its line before
   forwarding the draw (the hook calls `LogDraw` at
   `src/translate/device_wrapper.hpp:3290` before the original draw), so the
   logged hole state does not depend on the draw's rasterization result.

6. **The parser expects the fourth line and asserts the second target's IDs.**
   The arrays and `draw_count` bound are four, the filter is `index=` at column
   0, and `CHECK_EQ(draw_count, 4)` is followed by
   `rtv_ids[3] == rtv_ids[2]` and `resource_ids[3] == resource_ids[2]`
   (`tests/vultra_tests.cpp:6465-6493`). The earlier frame-event section issues
   clears/copies/resolves but no draws, and the hook-install and marker lines do
   not start with `index=`, so exactly the four `DrawIndexed` calls are parsed.
   The draw log directory is created fresh for the test and the file is opened
   and closed per line, so the read after `Flush()` sees all four lines.

7. **The test order and `ScopedEnv` lifetime are correct.**
   The custom runner executes the registry sequentially in one thread
   (`tests/vultra_tests.cpp:8749-8768`). The preload test at `:4946-5136` is
   earlier in source/registration order and is the only test that sets
   `VULTRA_DRAW_CAPTURE` to a non-empty path before this test; its capture
   environment is scoped and the directory is removed. T-144 resets at `:6403`,
   draws four times, flushes, reads the log, exits the environment scope and
   then resets at `:6496`.
   The preload test's cached path can no longer leak into this test. Its global
   `ReplacementState` remains loaded, but replacement matching is gated by the
   restored (unset) environment, so it does not affect these clears/draws.

8. **Source-only status is honest.**
   `TASKS.md:159`, `PROJECT_STATE.md:101`, `COMPATIBILITY.md:53`,
   `KNOWN_ISSUES.md:1001-1010`, `CHANGELOG.md:1861-1869` and
   `docs/GOAL_STATUS.md:144-146` describe the code and test behavior but state
   that the test/bench binaries are Smart App Control-blocked and that the test
   is source-only/unexecuted. No pass count, executed artifact or live scan is
   claimed. The implementer response in the previous review file also says
   "Fixed in source" and repeats the SAC block. The "build compiles" statement
   is a compilation claim taken from the commit context; I did not rebuild or
   link, so I cannot independently confirm it, but it is not an execution or
   pass claim.

## Question-by-question summary

1. **H1 fixed?** Yes. The environment is set before `InstallDrawHooks`, the
   reset exists and is called after setting the environment and after the
   scoped block, and the double-checked cache initializes correctly. The reset
   is only safe during quiescent test use (L1).
2. **M1 fixed?** Yes. All eight slots are scanned for the first non-null view,
   the IDs are captured before the release loop, the hole draw is legal and the
   parser expects four lines. The explicit nonzero check on the second target is
   a test-strength nit (L3).
3. **Does the cache refactor affect normal logging?** No material change on the
   normal path: one atomic load after first use, no per-draw environment read or
   allocation, and no production caller of reset. A concurrent reset with a draw
   would race on the string, but the call sites are quiescent (L1).
4. **Is the suite order correct?** Yes. The test is registered after the
   preload test; it resets the preload path before installing hooks, restores
   the environment at the end of the block, resets after restoration, and the
   runner is sequential. The preload test's draw-log-path leak into this test is
   closed. Early returns or assertion throws can skip the final reset (L2).
5. **Is the source-only status honest?** Yes. The documents say compiled but
   unexecuted/SAC-blocked and claim no pass count or live evidence.
6. **Any High/Medium finding?** No. The remaining items are Low: concurrent
   reset safety/test-only API, non-RAII end reset, missing explicit nonzero
   second-target assertions, the unused state field and the prior imprecise log
   growth wording.

## Evidence assessment (source-only)

- The evidence is the two commits and the tracked status documents. There is no
  T-144 captured draw log, benchmark artifact, test output or live scan in this
  review.
- I did not execute `vultra_tests` or `vultra_bench` and did not attempt to
  bypass Smart App Control. The test and bench binaries are reported SAC-blocked
  (Device Guard 4551); I take that report from the repository documents.
- The D3D11 hole legality is supported by Microsoft's documented
  `OMSetRenderTargets` remarks ("Any combination of the eight slots for render
  targets can have a render target set or not set") and by the existing
  `aperture_sprite_blit_rejects_non_slot_zero_states` test, which the project
  records as executed and passing. I did not run that test now.
- The static analysis supports the code-level fixes, but it does not substitute
  for a full-suite run. T-144 must remain source-only until the test executes
  and the result is recorded.

## Review limits

- No execution of `vultra_tests`, `vultra_bench`, WARP or a live game/scan; no
  rebuild or link.
- No independent confirmation of the "build compiles" claim or of the reported
  SAC block; both are taken from the commit/status context.
- The test parser was reviewed statically; its behavior on a real WARP log is
  not observed here.
- Line numbers refer to HEAD `e949729`; later changes will shift them.
- I did not modify source, tests or tracked documentation; this review file is
  the only file I created.
