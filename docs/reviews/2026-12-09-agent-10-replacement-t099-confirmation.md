# Agent 10 confirmation — T-099 partial replacement hardening

- Date: 2026-12-09
- Reviewer: Agent 10 (independent security, compatibility and review)
- Reviewed state: HEAD `a9f366d` ("Reject malformed scissor manifests"),
  parent `5171990` (follow-up review record), implementation delta
  `688bce8..a9f366d`; worktree clean before this review.
- Scope: `src/translate/device_wrapper.hpp` (token-boundary value parsing,
  `scissor` presence/value validation, legacy marker, complete scissor-rect
  parsing), `tests/vultra_tests.cpp`
  (`replacement_loader_rejects_bad_manifests`), and `PROJECT_STATE.md`.
- Verdict: **Accepted as a partial hardening step; no Critical, High or Medium
  findings.** The prior M2 malformed-`scissor` bypass is fixed, H1/M1 and the
  prior L1/L2/L3 items are verified, and L4 remains the accepted
  code-inspected fallback/test residual. One Low token-boundary residual
  (malformed key or prefixed token combined with a `scissor_rect`) and one Low
  line-oriented parsing note remain.

I did not modify implementation, test, build or evidence files. This review
adds only this document and a temporary probe under `%TEMP%`.

## Scope and claim boundary

T-099 remains a partial hardening task, not a new replacement capability. The
proxy still performs precomputed-output substitution for one immediate-context
`DrawIndexed` draw: it loads a captured `rtv_after.bin`, verifies args, VS/PS
hashes, topology, viewport and scissor state/rect, requires a single
Texture2D mip-0/slice-0 RTV with a full-target viewport, uploads the full target
and skips the real draw only when all gates pass. It is not live Vulkan
rendering inside the game, not D3D11 state translation and not GPU interop.
Raw-format metadata, shader-hash lifetime, preload/off-thread I/O, the partial
signature and the code-inspected real-draw fallback remain open/accepted.

## Findings

No Critical, High or Medium findings.

| ID | Severity | Finding | Recommendation |
|----|----------|---------|----------------|
| R1 | Low | The loader still uses first-occurrence substring searches for keys. `value()` requires a left token boundary for the occurrence it finds (`src/translate/device_wrapper.hpp:2755-2762`), and `has_scissor` does the same for `scissor=` (`:2790-2794`), but a malformed key is treated as absent: `scissor =1`, `xscissor=1` or `SCISSOR=1` sets `has_scissor=false`, logs `replace-legacy-manifest`, and a partial `scissor_rect` is parsed but ignored. A prefixed `xscissor_rect=0,0,w,h` before a real partial rect can also shadow the real rect because `scissor_rect=` has no left-boundary check (`:2841-2848`). I confirmed `scissor =1 scissor_rect=1,0,2,2`, `xscissor=1 scissor_rect=1,0,2,2` and the prefixed-rect variant load. This requires a corrupted/hand-edited manifest; the writer never emits it, and the legacy marker makes it visible. | Tokenize the manifest as whitespace-delimited `key=value` tokens and require exact keys; reject a manifest with no valid `scissor` token but a `scissor_rect`, and require a left boundary for `scissor_rect`/`viewport`. Add negative tests. |
| R2 | Low | Confirmed empty/`1x`/`0x1`/`2` scissor values are rejected, exact `0`/`1` works, and full-target scissor acceptance/partial-scissor rejection behave correctly. Same-line trailing garbage is rejected. Content after a newline is still ignored (`ps=...\ngarbage` and `scissor_rect=...\ngarbage` load). This is normal line-oriented manifest behavior and does not bypass the scissor guard; the test only covers same-line appends. | If a strictly single-line manifest is intended, reject extra non-empty lines; otherwise document that parsing is line-oriented. |

### R1 detail

The prior M2 case is closed: `scissor=1x`, `scissor=0x1`, `scissor=` and
`scissor=2` are all rejected when the key is recognized, and the full-target
guard runs for exact `scissor=0`/`1`. The remaining Low is the definition of
“present”: a malformed key is not recognized, so it follows the legacy path.
A legacy manifest is expected to have no scissor metadata; a legacy manifest
that still contains a `scissor_rect` is inconsistent and should be rejected.
Until tokenized, the parser can be confused by a prefixed token
(`xscissor=...`, `xscissor_rect=...`) or a space before `=`. This is a robustness
edge for corrupted local input, not a regression for writer-produced manifests.

## Verification

### Tree, build and tests

- `git rev-parse HEAD` is `a9f366d656b9d8d0b9cd5d9cd7557420e0f71a11`; the
  worktree was clean before this review.
- `cmake --build build` reports `ninja: no work to do.`
- `build\bin\vultra_tests.exe` reports **125 test(s), 0 failure(s)**.
- CTest (`ctest --test-dir build --output-on-failure`) reports **1/1 passed**.
- `git diff --check 5171990 a9f366d` and `git diff --check` report no whitespace
  errors.

### H1 — legacy archived manifest and marker

A temporary standalone harness (compiled against the built header, outside the
repository) called `EnsureReplacementLoaded` with
`VULTRA_DRAW_REPLACE_DIR=%TEMP%\vultra-20mtd-draw1-final` and a
`VULTRA_DRAW_CAPTURE` log. The archived 795-byte 2026-12-07 manifest has
`topology=4` but no `scissor=` or `scissor_rect=`; it loaded with:

```
ok=1 width=1920 height=1080 format=28 index_count=6
scissor=0 rect=0,0,1920,1080
```

The draw log contained exactly `replace-legacy-manifest`. A synthetic
`scissor=0`-without-rect manifest also loaded with the full-target default.
H1 is fixed, including the requested marker.

### M1/M2 — scissor handling

Probe results with the built header:

| Manifest | Result |
|---|---|
| `scissor=1`, rect `0,0,2,2` | loads, `scissor=1` |
| `scissor=1`, rect `1,0,2,2` | rejected |
| `scissor=0`, no rect | loads, full-target default |
| no `scissor`, no rect | loads, full-target default, marker logged |
| `scissor=1x`, rect `1,0,2,2` | rejected |
| `scissor=0x1`, rect `1,0,2,2` | rejected |
| `scissor=`, rect `1,0,2,2` | rejected |
| `scissor=2`, full rect | rejected |
| `scissor_rect=0,0,2,2garbage` | rejected |
| hash token + `garbage` on the same line | rejected |

The new unit cases cover `scissor=1x` with a partial rect, `scissor=2`,
trailing rect garbage and trailing hash garbage (`tests/vultra_tests.cpp:3995-4026`).
The earlier valid/full-target/partial/legacy matrix is unchanged and passing.

### L1/L2/L3 prior review items

- **Prior L1:** `PROJECT_STATE.md:154` now says
  "manifest/loader rejection tests (the real-draw fallback remains
  code-inspected)". `BENCHMARKS.md:1471` says the same; the stale
  "loader/fallback tests" wording is gone. L1 is closed.
- **Prior L2:** same-line rect and hash trailing garbage is rejected, and the
  `value()` left-boundary check is in place (`:2755-2762`). The remaining
  malformed-key/prefix and newline notes are the new Low items above.
- **Prior L3:** `replace-legacy-manifest` is emitted when a manifest has no
  `scissor=` token (`:2802`); the archived manifest verified it. The legacy
  full-target assumption remains documented. L3 is closed for the requested
  marker.

### L4 — accepted residual

The new test still exercises the loader only; `ReplacementMatchesDraw` and the
real-draw fallback are code-inspected, not unit-tested. The marker assertion is
also not in the unit test (the probe verified it). This is the accepted L4
residual from the prior review. The test temp-directory cleanup is still skipped
if a `CHECK` throws.

### Documentation

- `TASKS.md:166`, `CHANGELOG.md:261-266` and `DECISIONS.md:600` mark T-099 as
  partial and list raw-format metadata, shader-hash lifetime and preload as
  remaining. No document claims T-099 is complete.
- `BENCHMARKS.md:1471-1475`, `KNOWN_ISSUES.md` (K-049) and
  `PROJECT_STATE.md:154` describe the legacy/full-target assumption,
  partial-scissor rejection and the code-inspected fallback. The new
  `replace-legacy-manifest` marker is not named in the docs; that is a Low
  optional documentation gap, not a correctness claim.
- The prior L1 signature residual (draw index, input layout, CB/SRV identity,
  blend, depth/stencil, full RTV identity) remains accepted and is not claimed
  complete.

## Accepted residuals

- **Prior L1 — partial signature.** `draw_index`, input layout, CB/SRV
  identity, blend, depth/stencil and full RTV identity are still not compared.
- **Prior L4 — no direct signature/fallback test.** The fallback remains
  code-inspected; the legacy marker is probe-verified but not asserted by the
  unit test.
- **Sticky load failure (T-097 L6).** `EnsureReplacementLoaded` sets
  `attempted = true` before parsing (`src/translate/device_wrapper.hpp:2745-2746`),
  so one failed parse disables replacement for the process.
- **Shader-hash lifetime (L11)**, **preload/off-thread I/O (L12)** and
  **raw-format metadata (L7)** remain open and are listed in TASKS.
- **Legacy assumption.** Pre-T-117 manifests without scissor metadata are
  assumed full-target scissor-disabled; a scissor-enabled partial pre-T-117
  capture cannot be distinguished. The marker now makes the path visible.
- **Deferred capture** is still uninstalled/staging only (T-095).
- **No fresh game/GPU run** was produced for this confirmation. H1/M1/M2 were
  verified with the real archived manifest and synthetic loader probes plus the
  unit test; the signature/fallback path remains code-inspected.

## Decision

**Accepted as a partial hardening step. T-099 can be accepted on this state.**
No Critical, High or Medium findings. The prior H1, M1 for writer-produced
manifests, and prior L1/L2/L3 review items are verified fixed: malformed scissor
values cannot bypass the full-target guard, exact `0`/`1` still works, the
archived legacy manifest loads and logs `replace-legacy-manifest`, same-line
rect/hash trailing garbage is rejected, and 125/125 tests plus CTest and
`git diff --check` pass.

The one Low token-boundary residual (malformed key or prefixed token plus a
`scissor_rect`) and the line-oriented trailing-content note require a corrupted
or hand-edited manifest; writer-produced captures always take the validated
path, and the legacy marker makes the assumption visible. They can remain in
T-099 or a follow-up. The partial-signature and code-inspected-fallback
residuals remain accepted unchanged.
