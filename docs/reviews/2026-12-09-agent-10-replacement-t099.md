# Agent 10 review — T-099 partial replacement loader and signature hardening

- Date: 2026-12-09
- Reviewer: Agent 10 (independent security, compatibility and review)
- Reviewed state: HEAD `fa78385` ("Add replacement loader tests and scissor
  signature"), parent `c91e3e1`; worktree clean before this review.
- Scope: `src/translate/device_wrapper.hpp` (scissor capture, both manifest
  writers, `ReplacementCapture` loader, `ReplacementMatchesDraw`),
  `tests/vultra_tests.cpp` (`replacement_loader_rejects_bad_manifests`), and the
  T-099 updates in `BENCHMARKS.md`, `CHANGELOG.md`, `DECISIONS.md` (ADR-041),
  `KNOWN_ISSUES.md` (K-049), `PROJECT_STATE.md` and `TASKS.md`.
- Verdict: **Conditionally accepted as a partial hardening step.** No Critical.
  H1 must be resolved or explicitly documented before the archived replacement
  evidence is claimed reproducible; M1 is a remaining scope gap. L1-L5 are
  follow-ups.

I did not modify implementation, test, build or evidence files. This review
adds only this document.

## Scope and claim boundary

T-099 remains a hardening task, not a new replacement capability. The proxy
still performs precomputed-output substitution for one immediate-context
`DrawIndexed` draw: it loads a captured `rtv_after.bin`, checks a draw
signature, requires one single-sample Texture2D mip-0/slice-0 RTV with a
full-target viewport, uploads the whole target through a staging texture and
skips the real draw only when all gates pass. It is not live Vulkan rendering
inside the game, not D3D11 state translation and not GPU interop. The remaining
T-099 items named in `TASKS.md` (raw-format-aware comparison metadata,
shader-hash lifetime cleanup, preload/off-thread I/O) are genuinely still open.

The delta adds: loader rejection tests, capture of the current scissor rect in
the immediate and deferred manifest writers, parsing of topology/scissor state,
and topology/scissor state+rect checks in `ReplacementMatchesDraw`.

## Findings

| ID | Severity | Finding | Recommendation |
|----|----------|---------|----------------|
| H1 | High | `EnsureReplacementLoaded` now requires a `scissor=` token (`src/translate/device_wrapper.hpp:2772-2777`), and the legacy fallback at `:2806-2812` only handles a missing `scissor_rect`. A manifest with **neither** key is rejected. The documented 20MTD capture `%TEMP%\vultra-20mtd-draw1-final\manifest.txt` used by `BENCHMARKS.md:1206` and `:1419` (and by the archived 2026-12-07 replacement/live-render evidence) is a 795-byte 2026-12-07 manifest with `topology=4` but no `scissor=` and no `scissor_rect=`. The previous loader accepted it; HEAD returns false at the scissor check, logs `replace-load-failed` and runs the real draw. Reproduction of the documented T-092/T-098/T-103/T-105 replacement flows with the archived directory is therefore silently broken (safe fallback, no wrong pixels). The docs' "legacy scissor-disabled manifests default to the full target" is true only for manifests that already contain `scissor=0`. | Treat absence of both `scissor` and `scissor_rect` as the pre-T-117 legacy scissor-disabled form (with a log marker), or make recapture mandatory and update `BENCHMARKS.md`/K-049/README to say the 2026-12-07 capture cannot be reused. Add a unit case using the archived pre-T-117 field set (no `scissor` key at all). |
| M1 | Medium | The loader accepts any four-integer scissor rect, including a partial one; the test explicitly expects `scissor=1 scissor_rect=1,0,2,2` to load (`tests/vultra_tests.cpp:3956-3968`). The replacement upload copies the full `width x height` target (`src/translate/device_wrapper.hpp:3432-3464`) and does not apply the scissor. The docs still say non-full-target scissors are unimplemented (`BENCHMARKS.md:1474`, `KNOWN_ISSUES.md:438-440`, `PROJECT_STATE.md:309-310`). If a partial-scissor draw matches, the proxy overwrites pixels outside the scissor with captured target content the real draw would not have touched. | Either reject an enabled scissor rect that is not the full target `(0,0,width,height)` after normalization/clamping, or explicitly document that partial-scissor captures are accepted with the same precomputed-full-target assumption. Change the test to assert the intended policy (reject, or accept with a documented caveat) and add a negative case. |
| L1 | Low | The signature is still partial (original T-097 L3). The manifest's `draw_index` is never compared with `VULTRA_DRAW_REPLACE_INDEX`; input layout, constant-buffer/SRV identity, blend, depth/stencil and full RTV identity are not compared. A stale manifest from another draw with the same args, VS/PS hashes, viewport, topology and scissor passes the gate if the bound RTV format/extent also matches. `TASKS.md:166` now lists only raw metadata, hash lifetime and preload as remaining, dropping the still-incomplete "fuller draw signature" item. | Keep the remaining signature fields on the T-099 residual list (or a new task), and add the cheap `draw_index` consistency check. Do not describe the signature as complete. |
| L2 | Low | The deferred writer records `scissor_rect` but never captures `scissor_enable`: `BeginDeferredDrawCapture` sets the rect at `src/translate/device_wrapper.hpp:2213-2216`, but its `RSGetState` block at `:2239-2247` only copies fill/cull, so `WriteFullDrawManifest` always writes `scissor=0` for deferred captures. The deferred path is uninstalled/staging only (`:1988-1993`, T-095), so there is no production impact, but the delta's "immediate and deferred" claim is inaccurate. | Set `capture.state.scissor_enable` from `desc.ScissorEnable` or state explicitly that deferred manifests remain incomplete. |
| L3 | Low | Parsing is not fully token-exact. `value()` uses `manifest.find(key + "=")` plus `std::stoul` without a token boundary or end check (`:2753-2763`), so numeric prefixes followed by garbage are accepted; `sscanf_s` for the rect accepts trailing garbage, any nonzero `scissor` value is treated as enabled, and the rect has no range/order validation. Local trusted captures reduce the risk, but a malformed or hand-edited manifest can be accepted with truncated values. | Split the line on whitespace and require each value to be fully consumed; validate `scissor` as 0/1 and the rect ordering; add a trailing-garbage rejection case. |
| L4 | Low | The new test covers the claimed loader matrix and is isolated (local `ReplacementCapture`, unique `%TEMP%` directory, `ScopedEnv` restoration), but it does not exercise `ReplacementMatchesDraw`, the real-draw fallback, or a writer-to-loader round trip. `BENCHMARKS.md:1471` and `PROJECT_STATE.md:154` call these "loader/fallback tests", which overstates what runs. The test also skips `remove_all` if a `CHECK` throws. | Reword as loader rejection tests, or add a fake-context signature/fallback test and a writer/loader round-trip; use a small RAII temporary directory. |
| L5 | Low | `TASKS.md:123` still says T-104 has 124 tests while HEAD has 125; the count update missed this row. | Update the count or make it relative to the current run. |

### H1 detail

The rejected path is deterministic and occurs before `rtv_after.bin` is read:

- `value("topology", ...)` succeeds for the archived manifest (`topology=4`).
- `value("scissor", ...)` fails because the manifest has no `scissor=` token.
- `EnsureReplacementLoaded` returns false at `:2772-2777`; the
  `scissor_rect == npos` fallback at `:2806-2812` is never reached.
- `ReplacementMatchesDraw` logs `replace-load-failed` (`:2831-2836`); the hook
  then runs the real draw and does not skip (`:2507-2516`).

This is a compatibility regression introduced by the new mandatory key, not a
replay-parser regression: the capture/replay parsers ignore the extra
`scissor_rect` token, and the replay test matrix still passes. The archived
manifest predates the `scissor=` field added in commit `47230ec`
(2026-12-08); the test's "legacy" case only removes `scissor_rect` from a
manifest that already has `scissor=0`, so it does not cover this older artifact.

### M1 detail

`ReplaceCurrentRenderTarget` maps a staging texture of exactly
`state.width x state.height` and `CopyResource`s it over the bound RTV
(`:3432-3464`). A captured `rtv_after.bin` is a full-target readback. With a
partial scissor, only the inside-scissor region was written by the captured
draw; the outside region contains whatever the capture run had at that point.
Pinning the live scissor rect to the captured rect ensures the *state* matches,
but the full-target upload still changes pixels outside the scissor. Because the
documented scope is full-target only, the loader should reject the unsupported
case rather than accept it and rely on identical prior-target content.

## Verification

### Tree, build and tests

- `git rev-parse HEAD` is `fa78385219f05cff5b6299f122115263667a969b`; the worktree
  was clean before this review.
- `cmake --build build` reports `ninja: no work to do.`
- `build\bin\vultra_tests.exe` reports **125 test(s), 0 failure(s)**; the new
  `replacement_loader_rejects_bad_manifests` passes.
- CTest (`ctest --test-dir build --output-on-failure`) reports **1/1 passed**.
- `git diff --check fa78385^ fa78385` and `git diff --check` both report no
  whitespace errors.

### Manifest writers

- Immediate writer: `char text[4096]` at `src/translate/device_wrapper.hpp:1555`;
  the format tail is at `:1606` and the four new `%ld` arguments are the four
  `static_cast<long>` scissor fields at `:1681-1684`.
- Deferred writer: `char text[2048]` at `:1894`; the same format tail is at
  `:1912` and the four scissor arguments at `:1967-1970`.
- Both paths use `snprintf`, so writes are bounded even if a value is extreme.
  A modeled 1920x1080 field set including the real default-sampler
  `min_lod=+/-FLT_MAX` values is about 1.3 KiB for the deferred format and about
  2.6 KiB worst-token for the immediate format, inside the 2048/4096 buffers.
  The four `%ld` conversions match four `long` values in both writers; the
  `scissor=%d` argument is an `int` from `? 1 : 0`. The MSVC `/W4 /WX` build is
  clean, so the compiler's `printf` format checks found no specifier/argument
  mismatch.
- No live capture was produced in this review; the writer change is
  code-inspected plus the unit/replay/build checks, not a fresh game run.

### Loader

- Required tokens: `rtv_width`, `rtv_height`, `rtv_format`, `index_count`,
  `start_index`, `base_vertex`, `topology`, `scissor`, the `type=DrawIndexed `
  token, `vs`, `ps`, a full-target viewport, format 28/29 and an exact
  `rtv_after.bin` size are enforced.
- New rect parsing: `scissor_rect=` is read with `%d,%d,%d,%d` (`:2806-2818`);
  a missing rect is accepted only when the parsed `scissor` is false, with the
  default `0,0,width,height`; a missing rect with `scissor=1` is rejected. The
  standalone `scissor=` token and `scissor_rect=` are searched separately;
  `scissor_rect=` does not contain the substring `scissor=`, so the two checks
  cannot alias.
- The test matrix covers valid load, 15-byte truncated RTV, malformed
  `VULTRA_DRAW_REPLACE_INDEX`, `type=DrawIndexedInstanced`, bad viewport, bad
  format, legacy `scissor=0` without `scissor_rect`, `scissor=1` without a rect,
  `scissor=1` with a parsed rect and a missing manifest. Test state is local and
  no global `ReplacementState` is touched.
- The legacy acceptance test does not cover the actual pre-`scissor` archived
  manifest (H1), and the parser remains lenient about token boundaries and
  trailing text (L3).

### Signature and fallback

- `ReplacementMatchesDraw` compares index count/start/base, the full-target
  viewport, `IAGetPrimitiveTopology`, the current rasterizer `ScissorEnable`
  and, when enabled, exactly one `RSGetScissorRects` rect (`:2838-2884`).
  Mismatches log `replace-topology-mismatch`/`replace-scissor-mismatch` and
  return false; the hook then executes the real draw.
- `RSGetScissorRects` is deliberately not called when scissor is disabled in the
  matcher, so a stale rect cannot cause a false mismatch for a disabled-scissor
  draw. Capture calls it unconditionally; when scissor is disabled the recorded
  rect is ignored by the matcher. The rasterizer state is released when bound.
- This path has no automated coverage; it is code-inspected only (L4). The
  fallback itself is preserved and does not skip the draw on any mismatch.

### Replay compatibility

- The added `scissor_rect` token is trailing metadata. The capture/replay and
  live-shared parsers do not consume it, and the replay test suite passes; old
  replay manifests without it still parse. The regression is confined to the
  replacement loader's new mandatory `scissor` key (H1).

### Documentation

- `TASKS.md:166`, `CHANGELOG.md:261-266` and `DECISIONS.md:600` correctly mark
  T-099 as partial and list raw-format metadata, shader-hash lifetime and
  preload/off-thread I/O as remaining. No document claims T-099 is complete.
- `BENCHMARKS.md:1471-1475`, `KNOWN_ISSUES.md:421-441` and
  `PROJECT_STATE.md:154` describe the new checks accurately, but the legacy
  compatibility statement is broader than the implementation (H1), and the
  "loader/fallback tests" wording overstates the test coverage (L4). The
  remaining list also omits the still-partial signature fields (L1).

## Accepted residuals

- **Sticky load failure (pre-existing T-097 L6).**
  `EnsureReplacementLoaded` sets `attempted = true` before parsing
  (`src/translate/device_wrapper.hpp:2741-2744`). A transient file/parse error
  disables replacement for the process. It is not in the T-099 remaining list.
  With H1, the archived manifest gets one `replace-load-failed` and is never
  retried.
- **Shader-hash lifetime (T-097 L11)** and **preload/off-thread I/O (L12)** are
  still open and correctly listed in TASKS.
- **Raw-format-aware metadata (T-097 L7)** is still open and correctly listed.
- **Signature completeness** remains partial for input layout, CB/SRV identity,
  blend, depth/stencil and full RTV identity (L1).
- **Deferred-context capture** is uninstalled and incomplete (T-095); its
  manifest writer now records a rect but not the enable flag (L2) and is not a
  production path.
- **No fresh game/GPU evidence** was produced for this delta. The topology and
  scissor signature changes are code-inspected and exercised only indirectly by
  the loader tests; a fresh replacement run on a recaptured directory would be
  the end-to-end confirmation.

## Decision

**Conditionally accepted as a partial hardening step, not as completion of
T-099.** The loader rejection matrix, scissor capture and topology/scissor
signature are real improvements, the writer format is consistent, and every
failure path still falls back to the real draw. However, H1 means the
documented archived capture no longer reproduces the replacement path, and M1
accepts a partial-scissor case the documentation calls unimplemented.
Before the next evidence refresh, resolve H1 (legacy default or recapture plus
documentation) and decide M1 (reject partial scissors or document the
full-target overwrite). L1-L5 and the accepted residuals can remain in T-099;
the task must not be marked complete on this commit.
