# Agent 10 follow-up review — T-099 partial replacement hardening

- Date: 2026-12-09
- Reviewer: Agent 10 (independent security, compatibility and review)
- Reviewed state: HEAD `688bce8` ("Restore legacy replacement manifests and
  reject partial scissor"), parent `83b6f5a` (review record), implementation
  delta `fa78385..688bce8`; worktree clean before this review.
- Scope: `src/translate/device_wrapper.hpp` (legacy scissor fallback, full-target
  scissor check, complete-token parsing, deferred scissor capture),
  `tests/vultra_tests.cpp` (`replacement_loader_rejects_bad_manifests`), and the
  T-099 documentation updates in `BENCHMARKS.md`, `CHANGELOG.md`,
  `KNOWN_ISSUES.md` (K-049), `PROJECT_STATE.md` and `TASKS.md`.
- Verdict: **Accepted as a partial hardening step; not fully clean.** H1, M1
  for writer-produced manifests, L2 and L5 are fixed. No Critical or High. One
  Medium parser defect remains: a malformed `scissor` token is treated as the
  legacy absent form, which can bypass the new partial-scissor rejection for a
  corrupted/hand-edited manifest. L1/L4 remain accepted residuals, with one
  stale `PROJECT_STATE` sentence and two minor parser/test gaps.

I did not modify implementation, test, build or evidence files. This review
adds only this document and a temporary probe under `%TEMP%`.

## Scope and claim boundary

The follow-up keeps T-099 as a partial hardening task. The replacement remains
precomputed-output substitution for one immediate-context `DrawIndexed` draw:
the proxy uploads a captured `rtv_after.bin` to a single Texture2D mip-0/slice-0
RTV with a full-target viewport and skips the real draw only when the target and
signature gates pass. It is not live Vulkan rendering in the game, not D3D11
state translation and not GPU interop. Raw-format metadata, shader-hash
lifetime, preload/off-thread I/O, the partial signature and the code-inspected
real-draw fallback remain open/accepted.

The delta addressed the prior review's H1 (archived pre-scissor manifest),
M1 (partial-scissor acceptance), L2 (deferred `scissor_enable`), L3 (numeric
token parsing) and L5 (stale T-104 test count).

## Findings

| ID | Severity | Finding | Recommendation |
|----|----------|---------|----------------|
| M2 | Medium | Malformed `scissor` is treated as the legacy absent form. `value("scissor", &scissor)` returns false both when the token is absent and when it is invalid (`src/translate/device_wrapper.hpp:2782-2791`). A manifest containing `scissor=1x` (or `0x1`, an empty value, etc.) therefore sets `scissor_enable=false`; the full-target check at `:2841-2848` is skipped, and a partial `scissor_rect` is accepted. An independent probe against the built header loaded `scissor=1x scissor_rect=1,0,2,2` successfully as `scissor=0 rect=1,0,2,2`; the same manifest with `scissor=1` is correctly rejected. This is a narrow bypass of the new M1 guard for corrupted or hand-edited manifests, and it means L3's "reject trailing garbage" is not true for the scissor key. | Distinguish absent from invalid: check `manifest.find("scissor=") != npos`; if present, require `value("scissor", ...)` to succeed and reject otherwise. Add a `scissor=1x`/`0x1` rejection case. |
| L1 | Low | `PROJECT_STATE.md:154` still says T-099 adds "loader/fallback tests". The fallback is not exercised; `BENCHMARKS.md:1471` now correctly says "the real-draw fallback remains code-inspected". | Change the `PROJECT_STATE` sentence to loader tests with a code-inspected fallback. |
| L2 | Low | Rect parsing is still lenient. `sscanf_s(..., "%d,%d,%d,%d")` at `src/translate/device_wrapper.hpp:2835-2838` accepts trailing garbage (`scissor_rect=0,0,2,2garbage` loads in the probe); `value()` still does not enforce a left token boundary and accepts any nonzero `scissor` as enabled. These do not bypass the full-target check for well-formed values, but the parser is not fully exact. | Parse the rect with `%n` or a whitespace tokenizer and require end-of-token; optionally validate `scissor` as 0/1 and require a token boundary before each key. |
| L3 | Low | Legacy manifests with no `scissor` are assumed full-target scissor-disabled (`:2788-2791`, `:2829-2834`). A pre-T-117 scissor-enabled partial capture cannot be distinguished and would be accepted at a disabled-scissor live draw; the manifest writer did not record scissor state then. The archived 20MTD draw is full-target and the previous loader had the same assumption, but no marker is emitted. | Keep this as a documented legacy residual; consider logging `replace-legacy-scissor-assumed` and/or requiring recapture for a legacy capture that is not the known full-target 20MTD draw. |
| L4 | Low | The test still does not exercise `ReplacementMatchesDraw`, the real-draw fallback, `parse_hash` trailing garbage or the malformed-`scissor` case; it only covers loader rejection. The `%TEMP%` directory cleanup is skipped if a `CHECK` throws. This is the accepted L4 residual from the prior review. | Add a fake-context signature/fallback test and writer-to-loader round trip when practical; add the malformed scissor/hash cases and an RAII temporary directory. |

### M2 detail (malformed scissor token)

The new full-target check is correct for a well-formed manifest:

- `scissor=1` with `scissor_rect=0,0,width,height` loads and keeps
  `scissor_enable=true` (test `tests/vultra_tests.cpp:3975-3984`; probe
  `ok=1 scissor=1 rect=0,0,2,2`).
- `scissor=1` with `scissor_rect=1,0,2,2` is rejected
  (`tests/vultra_tests.cpp:3985-3994`; probe exit 1).
- `scissor=0` without a rect loads with the full-target default
  (`tests/vultra_tests.cpp:3958-3966`; probe `ok=1`).
- A legacy manifest with no `scissor` or `scissor_rect` loads as
  full-target scissor-disabled (`tests/vultra_tests.cpp:3939-3950`; probe of the
  real archived manifest `ok=1 width=1920 height=1080 scissor=0
  rect=0,0,1920,1080`).

The defect is the absent/invalid conflation, not the full-target comparison.
Because the writer always emits a valid `scissor` token, genuine captures are
protected; the bypass requires a malformed manifest. It should still be fixed
before T-099 is closed because the loader is explicitly a bad-manifest gate.

## Verification

### Tree, build and tests

- `git rev-parse HEAD` is `688bce8d808fe50b8b1122ca80d4fd5ff4b4e0b8`; the
  worktree was clean before this review.
- `cmake --build build` reports `ninja: no work to do.`
- `build\bin\vultra_tests.exe` reports **125 test(s), 0 failure(s)**.
- CTest (`ctest --test-dir build --output-on-failure`) reports **1/1 passed**.
- `git diff --check 83b6f5a 688bce8` and `git diff --check` report no whitespace
  errors.

### H1 — archived manifest compatibility

A temporary standalone harness (compiled against the built header, outside the
repository) called `EnsureReplacementLoaded` with
`VULTRA_DRAW_REPLACE_DIR=%TEMP%\vultra-20mtd-draw1-final`. The archived
795-byte 2026-12-07 manifest has `topology=4` but no `scissor=` or
`scissor_rect=`; it loaded successfully with:

```
ok=1 width=1920 height=1080 format=28 index_count=6
scissor=0 rect=0,0,1920,1080
```

A second probe manifest with `scissor=0` and no `scissor_rect` also loaded with
the full-target default. The archived manifest's required tokens, hashes and
viewport all satisfy the complete-token checks. H1 is fixed for the documented
capture.

### M1 — partial scissor

The probe confirmed:

| Manifest | Result |
|---|---|
| `scissor=1`, rect `0,0,2,2` (full target) | loads, `scissor=1` |
| `scissor=1`, rect `1,0,2,2` (partial) | rejected |
| `scissor=0`, no rect | loads, full-target default |
| no `scissor`, no rect | loads, full-target default |
| `scissor=1x`, rect `1,0,2,2` | **loads as `scissor=0`, partial rect** (M2 finding) |

The test matrix mirrors the first four cases and the valid partial rejection.
The remaining bypass is the malformed `scissor` token, not a well-formed
partial-scissor capture.

### L2/L3/L5

- **L2:** `BeginDeferredDrawCapture` now sets
  `capture.state.scissor_enable = desc.ScissorEnable != FALSE`
  (`src/translate/device_wrapper.hpp:2240-2248`), so the deferred writer records
  `scissor=1` when the state enables it. The deferred path is still
  uninstalled/staging only (T-095); this is code-inspected.
- **L3:** `value()` and `parse_hash()` now use `std::stoul`/`std::stoull` with a
  consumed-length check and `isspace` on the next byte
  (`src/translate/device_wrapper.hpp:2755-2773`, `:2793-2811`). Probe results:
  `rtv_width=2x` is rejected; `ps=0x...z` is rejected; a full-token value loads.
  The `scissor` absent/invalid conflation (M2) and the rect trailing-garbage
  leniency (L2) remain.
- **L5:** `TASKS.md:123` now says 125 tests; `PROJECT_STATE.md` and
  `CHANGELOG.md` consistently use 125 for the current T-099 entry. The older
  124-test T-104 `CHANGELOG` entry is chronological history, not a stale
  current count.

### Signature and fallback

- The follow-up does not change `ReplacementMatchesDraw`; the prior review's
  code inspection still applies: topology and scissor state/rect mismatches
  return false before the skip, and the hook then executes the real draw. The
  loader now permits only scissor-disabled or full-target scissor-enabled
  captures, so the enabled rect comparison is effectively full-target.
- No automated test exercises this path; the fallback remains code-inspected, as
  `BENCHMARKS.md:1471` now states. This is the accepted L4 residual.

### Documentation

- `TASKS.md:166`, `CHANGELOG.md:261-266` and `DECISIONS.md:600` still mark
  T-099 as partial and list raw-format metadata, shader-hash lifetime and
  preload/off-thread I/O as remaining. No document claims T-099 is complete.
- `BENCHMARKS.md:1471-1475` correctly describes the loader rejection tests, the
  code-inspected fallback, legacy full-target manifests and partial-scissor
  rejection. K-049 and `PROJECT_STATE.md:154` also describe the legacy and
  partial-scissor behavior.
- `PROJECT_STATE.md:154` still calls them "loader/fallback tests" (L1), which
  conflicts with the code-inspected fallback statement. The remaining lists do
  not add the still-partial signature fields (L1) or the malformed-scissor
  parser gap (M2); those remain accepted/open residuals.

## Accepted residuals

- **Prior L1 — partial signature.** `draw_index`, input layout, CB/SRV identity,
  blend, depth/stencil and full RTV identity are still not compared. The
  follow-up does not change this; `TASKS.md` still lists only raw metadata,
  hash lifetime and preload as remaining. Keep it as a documented T-099
  residual.
- **Prior L4 — no direct signature/fallback test.** The new test covers the
  loader matrix only. `BENCHMARKS.md` now says the fallback is code-inspected;
  `PROJECT_STATE.md` should be reworded to match.
- **Sticky load failure (T-097 L6).** `EnsureReplacementLoaded` still sets
  `attempted = true` before parsing (`src/translate/device_wrapper.hpp:2745-2746`),
  so one failed parse disables replacement for the process.
- **Shader-hash lifetime (L11)**, **preload/off-thread I/O (L12)** and
  **raw-format metadata (L7)** remain open and are listed in TASKS.
- **Legacy assumption.** Pre-T-117 manifests without scissor metadata are
  assumed full-target scissor-disabled; a scissor-enabled partial pre-T-117
  capture cannot be distinguished (L3). The archived 20MTD draw is full-target,
  and the previous loader had the same assumption.
- **Deferred capture** is still uninstalled/staging only (T-095); its
  `scissor_enable` capture is code-inspected, not tested on a real deferred
  context.
- **No fresh game/GPU run** was produced for this follow-up. H1/M1 were
  verified through the real archived manifest and synthetic loader probes plus
  the unit test; the signature/fallback path remains code-inspected.

## Decision

**Accepted as a partial hardening step, not as completion of T-099.** H1 is
fixed for the archived `%TEMP%\vultra-20mtd-draw1-final` manifest and for
manifests with `scissor=0` but no rect; M1 is fixed for writer-produced
manifests (partial scissor rejected, full-target scissor accepted); L2 and L5
are fixed. No Critical or High findings.

The remaining Medium is a narrow but real parser defect: a malformed `scissor`
token is treated as the legacy absent form and can admit a partial rect,
bypassing the new full-target guard for a corrupted/hand-edited manifest. Fix
that (distinguish absent from invalid) and add the negative test before closing
T-099. The Low findings (stale `PROJECT_STATE` fallback wording, rect
trailing-garbage leniency, legacy assumption marker, missing signature/fallback
and malformed-hash tests) and the accepted residuals can remain in T-099 or a
follow-up. The partial hardening can be accepted on the current state because
the defect only affects malformed local manifests and all genuine writer
outputs still take the safe path.
