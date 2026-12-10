# Independent review - T-144 stable IDs in the draw log

Reviewer: Agent 10 (independent review)
Date: 2026-12-10
Scope: commit `d62813b` (`Record stable RTV and resource IDs in the draw log`),
covering `src/translate/device_wrapper.hpp` and `tests/vultra_tests.cpp`; commit
`ca867bc` (`Record T-144 draw-log stable IDs as source-only`), covering
`CHANGELOG.md`, `COMPATIBILITY.md`, `KNOWN_ISSUES.md`, `PROJECT_STATE.md`,
`TASKS.md` and `docs/GOAL_STATUS.md`. HEAD is `ca867bc`; the working tree was
clean before this review file, which is the only file I created.

Context: T-138 stable target IDs, T-140/K-065 frame-sequence guards and T-143
image export are accepted. The test and bench binaries are currently blocked by
Smart App Control (Device Guard 4551), so this is a static review only. The
commit records that a live metadata-only scan produced no draw log.

Method: diff review of both commits; line-by-line inspection of `LogDraw`, the
ID helpers, `DrawLogPath`, `WriteDrawLine`, `InstallDrawHooks` and the draw
hooks; full read of the extended WARP test and its earlier frame-event section;
search of the tree for draw-log consumers/parsers; tracing of test registration
order and environment lifetime; review of the status documents. I did not
execute `vultra_tests` or `vultra_bench`, did not attempt a Smart App Control
workaround, did not run a live scan, and did not modify source, tests or tracked
documentation.

## Verdict: accept with required fixes

The production change in `LogDraw` is correct and safe in its COM/refcount
handling, and the source-only documentation is honest. However, the only test of
the new fields cannot pass as committed: it enables `VULTRA_DRAW_CAPTURE` after
`InstallDrawHooks` has already run, and `DrawLogPath` caches the environment
value on first use, which an earlier test has already fixed to a deleted path.
The test therefore provides no verification, and a full-suite run would report a
failure if the binaries were not SAC-blocked. The test (and, for the Medium
finding below, either the slot selection or the docs) must be fixed before T-144
is considered verified.

## Findings

### High

#### H1 - The extended WARP draw-log test cannot pass as committed

The new assertions are unreachable in both a clean process and the normal
full-suite order.

1. **The capture environment is set after hook installation.** The test calls
   `InstallDrawHooks(context)` at `tests/vultra_tests.cpp:6400`, but only sets
   `VULTRA_DRAW_CAPTURE` later at `:6444-6446`. `InstallDrawHooks` returns
   immediately unless a capture mode is already configured
   (`src/translate/device_wrapper.hpp:8243-8246`):
   `if (DrawLogPath().empty() && !FullDrawCaptureConfigured() &&
   !ReplacementConfigured()) return;`. In a clean process the draw-log path is
   empty at `:6400`, no hooks are installed, `DrawIndexed` never reaches
   `LogDraw`, and no draw-log file exists.

2. **`DrawLogPath` is a process-static cache and is already poisoned in suite
   order.** `DrawLogPath()` initializes a function-local `static const
   std::wstring` once (`src/translate/device_wrapper.hpp:2684-2691`). Earlier in
   the suite, `replacement_loader_rejects_bad_manifests`
   (`tests/vultra_tests.cpp:4946-5136`) sets `VULTRA_DRAW_CAPTURE` to its own
   `preload.log` (`:4986-4991`), calls `PreloadReplacementIfRequested()`, and
   asserts the `replace-preload-async` marker (`:4992-4999`), which initializes
   `DrawLogPath` to that path. The test then removes the whole directory at
   `:5135`. When the WARP test runs later, `InstallDrawHooks` sees the stale
   non-empty path and does install the hooks, but `LogDraw` keeps writing to the
   deleted `preload.log`; the test's `ScopedEnv` cannot change the cached value.
   `ReadTextFile(draw_log_path)` at `:6455-6457` therefore finds no file and
   `CHECK(draw_text.has_value())` fails. Even if the earlier directory had
   survived, the draws would be written to `preload.log`, not `draw-log.txt`.

The cache and the hook-install guard predate T-144; the existing frame-event
section of this test already depends on the stale non-empty path to install its
hooks in suite order (and would not install them in a standalone run). T-144 is
the first test to require a different draw-log path in the same process, which
makes that pre-existing test-isolation problem a hard failure.

This holds for any suite order: if an earlier test has initialized
`DrawLogPath` to something other than this test's path, the writes go there; if
it has not, the empty path prevents hook installation because the env is set too
late. The test can only pass if `VULTRA_DRAW_CAPTURE` was set to this test's
exact path before the process installed hooks, which the test does not do. The
commit is honest that the test is unexecuted, but the test is not merely
unverified: static analysis shows the assertions cannot be satisfied.

**Required fix:** set `VULTRA_DRAW_CAPTURE` before `InstallDrawHooks` (or
install/reinstall hooks after setting it), and make the test's path visible to
`LogDraw` despite the earlier cache. Acceptable options are to resolve the
environment in `DrawLogPath` per call, add a test-only reset/override for the
cached path, or run this test in a dedicated process/CTest invocation with the
environment set before startup. Then run the full suite and record the output
when Smart App Control allows it; until then the source-only status must remain.

### Medium

#### M1 - "First bound RTV" is actually slot 0; a legal hole reports zero IDs

The commit/docs say the log records the first bound RTV, but the code only looks
at `rtv_views[0]` (`src/translate/device_wrapper.hpp:2822-2830`). D3D11 permits
any combination of the eight render-target slots to be set or unset (Microsoft's
`OMSetRenderTargets` remarks: "Any combination of the eight slots for render
targets can have a render target set or not set"). If a draw binds slot 1 (or a
later slot) with slot 0 empty, the loop at `:2831-2837` counts `rtv=1` or more,
but `rtv_id` and `rtv_resource_id` stay 0 because slot 0 is null. That is a valid
bound RTV with no logged identity, and it can create a false boundary in a
range scan that uses the new fields.

**Required:** either scan slots 0 through
`D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT - 1` for the first non-null view, or
state explicitly that only slot 0 is logged and that later-slot-only draws are
expected to log zero IDs. Add a WARP case with slot 0 null and slot 1 bound if
the first-non-null semantics are intended.

### Low

- **L1 - Pointer-keyed ID aliasing is documented but still qualifies the range
  scan.** `RenderTargetId`/`ResourceId` key on the COM interface address and the
  maps are never cleared (`src/translate/device_wrapper.hpp:236-270`). A released
  RTV/resource can be replaced at the same address and reuse its ID, so two
  same-ID draws are not proof of the same object across object recreation. K-070
  already discloses "aliasing after release"; the draw-log use should repeat
  that a range is address-identity, not lifetime-identity.
- **L2 - Map growth is unbounded for the process lifetime.** Each unique view
  and resource pointer adds an entry, and the two maps are shared with full-draw
  capture and frame events. The draw log itself caps draw lines at
  `VULTRA_DRAW_CAPTURE_LIMIT` (default 1000, `:2777-2792`), so a draw-log-only
  run is bounded, but the maps are not cleared. This is disclosed in K-070; it
  is acceptable for an opt-in diagnostic path.
- **L3 - Multi-RTV draws expose only one target identity.** `rtv=%u` counts all
  bound targets, while `rtv_id`/`rtv_resource_id` describe only slot 0 (or the
  first non-null slot after the M1 fix). A resource change in slot 1 is invisible.
  Document this alongside M1; a future scan may need an ID list.
- **L4 - The `snprintf` return value is not checked.** `line[768]` is large
  enough: a worst-case count with the longest type string, maximum-length
  integers, 16-digit pointers and four bounded viewport values is roughly 430
  characters, and even much longer `%.0f` output would fit. Still, truncation
  would drop the newline and merge lines silently; an explicit length check
  would fail closed if fields are added later.
- **L5 - Deferred-context draws may log zero IDs.** `LogDraw` is called from
  deferred draw hooks too, and `OMGetRenderTargets` on a deferred context may not
  report the recorded render targets. This is pre-existing behavior for the
  `rtv` count and not a T-144 regression, but the new metadata inherits it.
- **L6 - K-070's "the draw log grows with every draw" is imprecise.** Draw lines
  stop at the default 1000-draw cap; only the non-draw marker lines are not
  capped. "Grows up to `VULTRA_DRAW_CAPTURE_LIMIT`" would be accurate.
- **L7 - The test parser is offset-based and does not validate token ends.**
  `rtv_pos + 7` and `resource_pos + 16` are correct for the current format
  (`:6466-6476`), and the line filter is correct, but a format change or a
  malformed token would silently parse a different value. No in-repo consumer
  parses the draw log positionally; I found only the WARP test and the evidence
  script copying the file, so the additive field insertion is compatible.
- **L8 - The test does not check that the two ID domains are distinct.** It
  checks nonzero, repeated-draw stability and a different second target, but a
  regression that wrote the resource ID into `rtv_id` would still pass these
  assertions (the two fixtures happen to produce stable/different values in
  both domains). T-142 covers domain grouping for manifests, not this log line;
  extracting a formatting helper and asserting exact fields would close this.

## Verified-correct points

1. **ID capture happens before release and handles the void `GetResource`
   correctly.** `first_rtv_id`/`first_rtv_resource_id` are captured at
   `src/translate/device_wrapper.hpp:2820-2830`, before the RTV release loop at
   `:2831-2838`. `GetResource` has no HRESULT; the code initializes
   `rtv_resource` to null, checks it, and calls `Release` only on a non-null
   result. Microsoft documents that `ID3D11View::GetResource` increments the
   resource reference count, so this is the required release and there is no
   double release or leak on the null path.
2. **The draw log is gated before any ID work.** `LogDraw` returns at
   `:2796` when the context is null, the cached draw-log path is empty, or the
   ordinal is past the limit. In the intended launch-time configuration, a
   normal run with `VULTRA_DRAW_CAPTURE` unset performs no `RenderTargetId` /
   `ResourceId` work from this change. (The path is cached, so "enabled" means
   the first observed value; this is the H1/testability caveat, not an ID
   assignment bug.)
3. **The ID helpers are thread-safe and shared with the other capture paths.**
   Both maps and both `next` counters are protected by `FrameIdMutex`
   (`:231-270`). Using the same `ResourceId` map as full-draw manifests means
   `rtv_resource_id` in the draw log and `rtv_resource_id` in a manifest for the
   same live resource are consistent.
4. **The log format change is additive and the buffer is adequate.** The two
   new fields are inserted between `rtv=` and `vs=`; every field is `key=value`,
   so consumers that look up keys are unaffected. `line[768]` comfortably fits
   the worst case (roughly 430 characters with current field bounds). No
   in-repo parser expects the old positional order; the T-142 manifest parser
   reads `manifest.txt`, not this draw log.
5. **The test's parser offsets and lifetimes are individually correct.**
   `"rtv_id="` is 7 characters and `"rtv_resource_id="` is 16
   (`:6466-6476`); the line filter is `index=` at column 0; `ScopedEnv` restores
   the environment after the block; the draws are flushed before reading; the
   expected IDs are nonzero/stable/distinct for `rtv1` and `rtv2`. The logic is
   sound; H1 is the setup/path problem, not the parsing.
6. **The source-only status is honest.** `TASKS.md:159`,
   `PROJECT_STATE.md:101`, `COMPATIBILITY.md:53`, `KNOWN_ISSUES.md:1001-1008`,
   `CHANGELOG.md:1861-1869` and `docs/GOAL_STATUS.md:144-146` all state that the
   build compiles but the test is unexecuted/SAC-blocked and no live scan ran.
   None claims a passing test count or executed evidence. The only wording to
   tighten after the fix is any text that says the test "checks" stability as if
   that were observed; currently it describes assertions, not results.

## Question-by-question summary

1. **ID capture correct/safe?** Yes for the slot-0 case: null check, AddRef'd
   resource released exactly once, capture before the view releases. The stated
   "first bound" semantics are not met for legal holes (M1).
2. **Format/test/consumer impact?** Additive key=value fields; 768 bytes is
   sufficient; no in-repo positional parser. Truncation is not checked (L4).
3. **Only when the draw log is enabled?** Yes in the intended startup-configured
   case: the early return at `:2796` precedes all ID work. The cached path means
   later environment changes do not re-gate it (pre-existing; root of H1).
4. **WARP test logic correct?** Parser offsets, filter, scope and context state
   are correct, but the draws cannot reach `LogDraw` with the test's path because
   hooks are installed before the env is set and the path is cached (H1). In
   suite order the hooks install but write to a deleted earlier test's log.
5. **Source-only status honest?** Yes; all T-144 status entries say compiled but
   unexecuted, and K-070 lists the aliasing/growth limits. No execution is
   claimed. The test should not be described as verified until H1 is fixed and
   run.
6. **High/Medium findings?** H1 (test cannot pass) and M1 (slot-0 ID gap). The
   pointer-keyed aliasing, map growth, multi-RTV coverage and possible zero IDs
   are real limits but are Low/documented except for the unhandled hole case.

## Evidence assessment (source-only)

- The only evidence is the two commits and the status documents. There is no
  T-144 benchmark directory, no captured draw log, no test output and no live
  scan artifact.
- The "build compiles" statement is taken from the commit/task context; I did
  not rebuild or link the binaries. The test/bench binaries are reported
  SAC-blocked (4551); I did not attempt to execute them or bypass the block.
- Static analysis independently contradicts the test's intended result: the
  committed test cannot produce the file it reads. Therefore the current
  evidence supports neither "test passes" nor even "test is runnable as
  written"; it only supports the code-level review of the new fields.

## Review limits

- No execution of `vultra_tests` or `vultra_bench`, no WARP runtime observation
  and no real-game metadata scan.
- `GetResource` refcount behavior is verified from Microsoft's documented
  contract, not from a runtime test.
- I did not modify source, tests or tracked documentation; only this review
  file was created.
- Line numbers refer to HEAD `ca867bc`; later fixes will shift them.

## Implementer response

The implementer accepts the verdict and applied the required fixes.

| Finding | Response |
|---|---|
| H1 test cannot pass | **Fixed in source.** The WARP test now sets `VULTRA_DRAW_CAPTURE` before `InstallDrawHooks`. `DrawLogPath` uses an atomic double-checked cache with `ResetDrawLogPathCacheForTests()`; the test resets it after setting the env and again after the block, so the stale preload path cannot leak in. |
| M1 slot 0 vs first bound RTV | **Fixed.** `LogDraw` scans all RTV slots for the first non-null target and records its IDs. The test adds a slot-0-hole draw (slot 1 bound) and asserts the logged ID matches the second target. |
| Low notes | Multi-RTV draws still expose one target identity; pointer-keyed aliasing and log growth remain documented in K-070. `snprintf` truncation is not checked. |

The build compiles, but the test binary remains Smart App Control-blocked (Device Guard 4551), so the fixes are still source-only/unexecuted; no execution or pass count is claimed.
