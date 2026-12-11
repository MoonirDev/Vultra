# Independent review r3 - T-145 evidence encoding and live-target fixes

Reviewer: Agent 10 (independent review)
Date: 2026-12-10
Scope: commit `c8903ed` (`Fix T-145 evidence encoding and live-target note`),
covering `COMPATIBILITY.md`, `PROJECT_STATE.md`, `TASKS.md` and the implementer
response appended to
`docs/reviews/2026-12-10-agent-10-t145-external-sequence-r2.md`. HEAD is
`c8903ed`; the working tree was clean before this review file, which is the only
file I created.

Context: this is the focused follow-up to
`docs/reviews/2026-12-10-agent-10-t145-external-sequence-r2.md`. The r2 verdict
required two fixes: R1, correct the planned live-target note in `TASKS.md`;
R2, re-encode `COMPATIBILITY.md` and `PROJECT_STATE.md` as UTF-8 without BOM
and restore the damaged em dash, en dash and section sign. No code changes were
requested or made.

Method: static diff review of `c8903ed` against `1e0a7f1`; byte inspection of
both status documents (BOM check, strict UTF-8 decode, full non-ASCII code-point
inventory, control-character and replacement-character scan, line-ending
consistency); direct comparison of every changed line; cross-check of the
planned-target note against K-071, the T-145 status row, the status tables in
both re-encoded files, the 806-810 assessment README and the ADR addendum; and
inspection of the appended r2 implementer response. I did not rebuild or run
the suite: this commit changes documentation only.

## Verdict: accept

Both r2 required fixes are correctly applied. No High or Medium finding
remains, and no new contradiction was introduced. Two Low, non-blocking notes
are recorded below.

## Findings by severity

### High

None.

### Medium

None.

### Low

#### L1 - The r2 implementer response still overstates draw-hook coverage

The appended response says the production draw-hook wiring "is covered by
other tests". The only `InstallDrawHooks` call in `tests/vultra_tests.cpp` is
`:6404`, in the same test that calls `LogDraw` directly at `:6452-6462`; no
other test installs the draw hooks, and no test asserts that a real
`DrawIndexed` reaches `LogDraw`. This is the same gap r2 L1 recorded, not a
regression, and it does not affect the documentation fixes in this commit.
Recommend correcting the parenthetical or leaving r2 L1 as the authoritative
coverage limit.

#### L2 - Pre-existing invalid UTF-8 remains in DECISIONS.md (out of scope)

`DECISIONS.md:1083` contains a raw `0x96` byte in `T-136...T-144`, which is
invalid UTF-8 and renders as a replacement character. The byte is present at
`3e98bca` and earlier, so it was not introduced by `c8903ed` or `afc51bd`, and
it is outside the two-file scope of this review. It is worth a separate
documentation cleanup, but it does not affect the verdict.

## Verified points

1. **R1 is fixed.** `TASKS.md:212-219` now states that the 2593-2602 target
   needs per-draw external generalization first, that the external backend
   currently supports the textured Unity draw only, that the
   `0x09bb.../0x9ca6...` pair is rejected before translation, and that the proxy
   attempt produced no capture (SAC block). This matches K-071
   (`KNOWN_ISSUES.md:1001-1012`), the T-145 status row (`TASKS.md:160`),
   `COMPATIBILITY.md:54`, `PROJECT_STATE.md:102`, the 806-810 README
   (`docs/benchmarks/2026-12-10-live-806-810-assessment/README.md:84-95`) and
   ADR addendum 2 (`DECISIONS.md:1087`). The note no longer implies that
   lifting the SAC block alone would make the run replayable.

2. **R2 is fixed byte-for-byte.** `COMPATIBILITY.md` starts `23 20 56`
   (`# V`), has no BOM, decodes as strict UTF-8, and contains exactly one
   non-ASCII code point: `U+2014` on line 1. `PROJECT_STATE.md` starts
   `23 20 56`, has no BOM, decodes as strict UTF-8, and its complete non-ASCII
   inventory is `U+2014` on line 1, `U+2013` on line 3, `U+00A7` on line 19,
   and `U+2014` on lines 386 and 387. Neither file contains U+00C2, U+00C3,
   U+00E2, U+FFFD or any unexpected control character. Line endings remain
   uniformly CRLF (144 and 434 line breaks, no lone LF).

3. **No collateral edits.** The commit changes only the intended lines:
   `COMPATIBILITY.md` 1/1, `PROJECT_STATE.md` 5/5, `TASKS.md` 7/5, plus the
   new r2 review record. No source or test file is touched. The two status
   documents contain no semantic changes beyond restoring `—`, `–` and `§`; the
   TASKS change is limited to the planned-target note and its reflow.

4. **The r2 response is substantively accurate for M1/M2.** It correctly
   describes the new TASKS wording and the encoding repair. The quoted
   mojibake sequences in the r2 review file itself are intentional examples,
   not encoding damage; that file is strict UTF-8 without BOM.

5. **No new status contradiction.** The planned-target note, T-145 row, K-071,
   both status tables, the external-sequence evidence README and the 806-810
   README all agree that no successful external replay exists, that only the
   textured Unity draw is accepted by the external gate, and that 2593-2602
   needs per-draw generalization plus the SAC capture unblock.

## Review limits

- Static review only. This commit changes documentation, so no rebuild, test
  run, CLI run or live capture was performed or needed.
- No successful external translation/replay or 2593-2602 capture exists to
  inspect; capability claims are checked against the source and the recorded
  evidence, not re-executed here.
- The r2 review file enters git in this commit, so its pre-commit text could
  not be diffed against an earlier blob; its final content, including the
  appended response, was reviewed.
- The DECISIONS.md `0x96` byte in L2 predates this commit and is outside the
  two-file encoding fix; it is recorded for a separate cleanup.
- This review file is the only change I made; source, tests and tracked
  documentation are otherwise untouched.
