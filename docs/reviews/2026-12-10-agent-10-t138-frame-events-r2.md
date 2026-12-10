# Independent follow-up review - T-138/T-139 frame events and clear application (round 2)

Reviewer: Agent 10 (independent review)
Date: 2026-12-10
Scope: commits `ae49c78` (`Match frame clears by stable rtv_id and fix
clear-test ordinal`) and `b861e37` (`Record T-138 review fixes and executed
clear test`), plus the current tree at `b861e37`. The prior review
`docs/reviews/2026-12-10-agent-10-t138-frame-events.md` is the baseline. The
review covers the `rtv_id` plumbing in `ValidateCapturedFrame`, the clear
matching and fail-closed logic in `RunCapturedFrameSequence`, the opt-in clear
test, the updated `sequence_caveat` and status rows, K-065, and the committed
build/test evidence. Previously accepted T-136/T-137 work is not re-reviewed
except where these fixes depend on it.

Method: static review of both commits and the current source; a full run of
`build\bin\vultra_tests.exe` with
`VULTRA_FRAME_SEQUENCE_TEST_DIR=%TEMP%\vultra-20mtd-seq`; byte-for-byte
comparison of the run output with the committed `tests-output.txt`; SHA-256
checks of the test binary and committed evidence; inspection of the surviving
`%TEMP%\vultra-20mtd-frame-events` capture and of the patched
`%TEMP%\vultra-20mtd-seq` fixture; and four independent CLI scenarios on a
temporary copy of the fixture (`%TEMP%\vultra-20mtd-seq-r2`): matching
`rtv_id=1`, non-matching `rtv_id=2`, a clear line with no `rtv_id`, and a draw
manifest with `rtv_id` removed. No source, test, or tracked documentation file
was modified; this review file and the temporary fixture copies are the only
new files.

## Verdict: accept with required fixes

H1 is closed. The clear test now uses `at_draw=2`, applies the clear to the
second draw, and the committed 157/0 output including
`applied=1 final_match=0 mism=2073600` reproduces exactly with the binary whose
SHA-256 is recorded in the evidence. M1's implementation is also correct: the validator parses `rtv_id`, the
sequence fails closed when a draw manifest lacks it while clear events exist,
and a clear is applied only when its `rtv_id` matches that draw's manifest. We
confirmed all four branches dynamically.

Two residuals keep this from being a clean acceptance. First, the prior M1
required a two-clear/different-ID test, and no such test was added; the new
clear test passes whether or not the `rtv_id` filter exists because every ID in
it is 1. The filter and fail-closed paths therefore have no automated
regression coverage (M1 below). Second, L1 was only partially closed:
`COMPATIBILITY.md:48` still says the clear test is Smart App Control-blocked,
and the T-137/T-136 evidence READMEs and K-063 still say clears/copies/resolves
or stable resource identity are not captured/recorded (L1 below). The remaining
findings are documentation precision, test hygiene, and observability Lows. No
new High or implementation Medium was found.

## Answers to the review questions

1. **H1 - fixed and executed.** `tests/vultra_tests.cpp:7494-7497` writes
   `at_draw=2 event=clear rtv_id=1 ...` for the `range=1-2` fixture. The apply
   loop is entered for the second entry (`i == 1`, `previous_pixels`
   non-empty), `clear.at_draw == entry.first == 2`, and the fill happens before
   the temp `rtv_before.bin` is written. The committed
   `docs/benchmarks/2026-12-10-frame-events-capture/tests-output.txt:159` shows
   `applied=1 final_match=0 mism=2073600`, followed by `[ PASS ]` and
   `157 test(s), 0 failure(s)`. The test is applied to draw 2, not skipped as
   the first draw.

2. **M1 - implementation correct, test coverage incomplete.** The validator
   parses `rtv_id` (`src/translate/frame_capture.cpp:196`), the sequence fails
   closed when any draw manifest has `rtv_id == 0` and clear events exist
   (`src/translate/frame_sequence.cpp:179-189`), and the apply loop requires
   `clear.rtv_id == frame.draws[i].rtv_id` (`:235-241`). IDs start at 1
   (`device_wrapper.hpp:254`), so 0 is a valid missing sentinel. The test
   patches both fixture manifests with `rtv_id=1` and writes an event with
   `rtv_id=1`. However, the prior M1 required a two-clear test with different
   IDs; the current test cannot distinguish a working filter from a deleted
   one. The code is verified by the independent CLI controls below, but the
   regression test is missing.

3. **L1 - source caveat and status rows fixed; stale claims remain.** The
   `sequence_caveat` now says clears are applied when `rtv_id` matches and
   copies/resolves are recorded but not replayed
   (`src/translate/frame_sequence.cpp:347-351`). The T-137 rows in
   `BENCHMARKS.md`, `COMPATIBILITY.md`, `PROJECT_STATE.md`, `TASKS.md`,
   `CHANGELOG.md`, and `docs/GOAL_STATUS.md` now cross-reference T-138/T-139.
   But `COMPATIBILITY.md:48` still says "The sequence applies between-draw
   clears in source; the clear test is Smart App Control-blocked";
   `docs/benchmarks/2026-12-10-frame-sequence-replay/README.md:103` still says
   no clears/copies/resolves or stable target identity are captured;
   `docs/benchmarks/2026-12-10-frame-range-capture/README.md:99` still says
   intervening clears/copies/resolves are not captured; and K-063
   (`KNOWN_ISSUES.md:971-982`) still says clears/copies/resolves and a stable
   resource identity are not captured/recorded. These are historical evidence
   docs, but they are not marked as superseded and directly contradict the new
   rows.

4. **M2-M4 - mostly documented, with one precision gap.** K-065 records
   pointer-keyed IDs aliasing after release, the process-wide/unbounded log,
   and the RGBA8 UNORM clear-fill assumption. It does not clearly state that
   the Clear/Copy/Resolve hooks assign IDs, call `FrameEventPath` (two
   `GetEnvironmentVariableW` calls) and format an event even when neither
   `VULTRA_FRAME_EVENTS` nor `VULTRA_DRAW_FULL_DIR` is set. The implementer
   response's claim that K-065 records "unconditional ID/event work" overstates
   the entry. The log's unboundedness is recorded; the measured 3,216 events
   over the 15-second run is in `run-environment.txt` but not in K-065.

5. **Tests - reproduced exactly.** The committed
   `tests-output.txt` has 172 lines, includes the event lines, the clear line,
   and `157 test(s), 0 failure(s)`. Our run produced a byte-for-byte identical
   file (empty `Compare-Object`). The test binary SHA-256 is
   `997F60061BD528E8E4EE2EB69527B1CD939F8781ECCF7D1375B7DA6179E3B606`,
   matching `run-summary.json` and `verification.txt`; the committed
   `tests-output.txt` SHA-256 is
   `D7A3F4DF140D9B6DD10DD7D5333A1830CF174E9F13F320B517C87273BA64E6E5`,
   matching `verification.txt`.

6. **New High/Medium - one Medium coverage gap.** No new High or source
   Medium was found. The missing M1 negative/fail-closed test is a Medium
   test-coverage residual. The stale compatibility row is the most visible
   documentation issue but is classified Low with the rest of L1.

## Findings

### M1 (residual, Medium - test coverage) the `rtv_id` filter and fail-closed path have no automated test

The clear test now has one clear event with `rtv_id=1` and both patched
manifests also use `rtv_id=1` (`tests/vultra_tests.cpp:7484-7497`). If the
`clear.rtv_id != frame.draws[i].rtv_id` check at
`src/translate/frame_sequence.cpp:238-241` were deleted, the test would still
pass. If the fail-closed loop at `:179-189` were deleted, the test would still
pass because both manifests were deliberately patched. The prior M1 required
"a unit/WARP test with two clear lines at the same `at_draw` and different
`rtv_id` values, expecting only the matching one to be applied"; that test was
not added.

The implementation itself is correct. On a temporary copy of the fixture we
ran the existing `vultra_bench.exe` sequence CLI four times:

```text
event rtv_id=2 at at_draw=2   -> exit 0, frame-sequence-replayed, applied=0, success
event with no rtv_id          -> exit 0, frame-sequence-replayed, applied=0, success
draw_2 manifest without rtv_id with a clear event
                              -> exit 2, unsupported-capture, "clear events require rtv_id in every draw manifest"
event rtv_id=1 at at_draw=2   -> exit 3, replay-failed, applied=1, mism=2073600
```

The first two correctly decline to apply an unmatched clear, but the
missing-event-ID case is silent: there is no skipped-clear counter or reason,
only `applied_clears=0`.

The patched `rtv_id=1` is a synthetic value for the old two-capture fixture; it
exercises the matching logic but is not evidence that the T-137 draws shared a
real RTV. The live T-138 0-2 capture's `rtv_id=1` on all three manifests is the
real identity evidence, still subject to the M2 pointer-alias caveat.

Add a hermetic fail-closed test and a two-clear/different-ID extension to the
opt-in test (or a testable helper), and consider a `skipped_clears` reason in
the JSON.

### L1 (residual, Low - stale status and "not captured" text) L1 is only partially closed

The source caveat and the main T-137 status rows are fixed, but the following
current text still contradicts the new behavior:

| File | Stale text | Required update |
|---|---|---|
| `COMPATIBILITY.md:48` | "The sequence applies between-draw clears in source; the clear test is Smart App Control-blocked" | The clear test executed (157/0, `applied=1`, 2,073,600-pixel mismatch); the sequence applies matching clears. This is a current T-138/T-139 status row, not a historical T-137 row. |
| `docs/benchmarks/2026-12-10-frame-sequence-replay/README.md:103` | "No clears, copies, resolves or stable render-target identity are captured." | Mark T-138/T-139 as superseding: events and stable IDs are captured; matching clears are replayed; copies/resolves are not. |
| `docs/benchmarks/2026-12-10-frame-range-capture/README.md:99` | "Intervening clears, copies, resolves and target changes are not captured" | The draw-chain capture still ignores them, but T-138 records clears/copies/resolves as events. |
| `KNOWN_ISSUES.md:971-982` (K-063) | "clears, copies, resolves ... are not captured"; "manifest ... not a stable resource identity" | T-138 records clears/copies/resolves and manifests now carry `rtv_id`/`rtv_resource_id`; the validator still groups by format/extent/samples and the sequence still does not replay copies/resolves. |
| `TASKS.md:152` | "T-139 applies clears.." | Remove the double period. |

`docs/GOAL_STATUS.md:121` ("the 5-draw control fails at 2-3 because clears/copies
are not captured") is a historical explanation of the T-136 run and is
acceptable if read as such, but it could be marked as pre-T-138.

### L2 (residual, Low - documentation precision) K-065 does not state the unconditional normal-mode work

K-065 (`KNOWN_ISSUES.md:1002-1010`) says "ID/event work and the process-wide
event log are unbounded". The log is unbounded, and the entry records pointer
aliasing and the RGBA8 UNORM assumption. It does not say that the hooks are
installed unconditionally and that every `ClearRenderTargetView`,
`CopyResource`, `CopySubresourceRegion` and `ResolveSubresource` assigns IDs
and formats a line before `WriteFrameEvent` discovers that no capture path is
set (`device_wrapper.hpp:2971-3042`, `2710-2733`). That is the specific M3
hot-path concern from the prior review. Add the explicit wording and the
measured 3,216 events/15 s rate; also correct the implementer response's
"unconditional ID/event work" claim, which currently overstates the entry.

### L3 (new, Low - test hygiene) the clear test permanently patches the fixture and its cleanup is not failure-safe

`ensure_rtv_id` (`tests/vultra_tests.cpp:7484-7491`) appends `rtv_id=1` to
`draw_1` and `draw_2` manifests and never restores them. The event file is
removed only after all four assertions (`:7509-7510`), and `CHECK` throws on
failure, so a failed assertion leaves `frame_events.txt` in place. The next run
then enters the base replay with a clear event present, fails
`CHECK(result.success)` before reaching the clear block, and reports a
misleading failure. The surviving `%TEMP%\vultra-20mtd-seq` fixture is already
patched (both manifests end with `rtv_id=1`), confirming the mutation is
persistent. Use a scope guard to restore the original manifest text and remove
the event, or copy the fixture to a per-run temp directory.

The mismatch assertion is `cleared.final_mismatched_pixels > 0`
(`tests/vultra_tests.cpp:7508`), not the documented 2,073,600. A clear that
filled only part of the feed would still pass while the docs claim an all-pixel
mismatch. Assert the exact count for this fixture, or at least the full
1920x1080 pixel count.

### L4 (new, Low - observability) `rtv_id` is parsed but not serialized, and skipped clears are silent

`FrameValidationToJson` (`src/translate/frame_capture.cpp:289-304`) emits each
draw's format/extent/samples and checksums but not `rtv_id`, so the committed
`frame-report.json` cannot show the new matching precondition. The sequence
reads `frame.draws` in memory and re-parses manifests, so this is not a
functional bug, but it weakens the validator report as evidence. Similarly,
`applied_clears` is the only clear diagnostic; a non-matching or missing-event
`rtv_id` is skipped with no reason. A `rtv_id` field and a skipped-clear count
would make the new behavior auditable.

### Residual prior L2/L3 (Low)

The WARP test still asserts RTV ID stability but not resource ID stability or a
nonzero ordinal, while `README.md:20-23` and `COMPATIBILITY.md:48` say "ID
stability" broadly; the `VULTRA_FRAME_EVENTS`-absent fallback to
`<VULTRA_DRAW_FULL_DIR>\frame_events.txt` remains untested. These were Low in
the prior review and the implementer response says they are only partially
addressed; they are not blockers for this increment, but should stay recorded.

## Verified-correct points

1. **H1 ordinal and application.** `NextDrawOrdinal` returns the old value and
   then increments (`device_wrapper.hpp:3056-3059`), so a clear between draw 1
   and draw 2 logs `at_draw=2`; a pre-first-draw clear logs `at_draw=0`. The
   live capture confirms this. The test's `at_draw=2` matches the second entry,
   and the apply loop fills the feed before replaying draw 2. The captured
   draw-2 after image does not contain the magenta clear, so a final mismatch is
   expected. The executed line and 157/0 result are in the committed output.

2. **The clear test's mismatch is attributable to the clear, not leftover
   perturbed state.** Each `RunCapturedFrameSequence` call creates a fresh
   `vultra-frame-sequence-<pid>-<stamp>` temp root and uses a local
   `previous_pixels`; the perturbed run's inverted feed is written only into its
   own temp root. On our rerun the fixture manifests were already patched with
   `rtv_id=1`, and the base call (same manifests, no event) still passed. The
   only behavioral difference in the clear call is the event file. The
   independent CLI positive run reproduced `applied=1`, `replay-failed`,
   `mism=2073600`, while a non-matching `rtv_id=2` run produced `applied=0` and
   success. This isolates the clear effect.

3. **M1 plumbing is correct.** `FrameDrawSummary` carries `rtv_id`
   (`frame_capture.hpp:20`), `ValidateCapturedFrame` parses it
   (`frame_capture.cpp:196`), `ClearEvent` carries it
   (`frame_sequence.cpp:96-100`), `LoadClearEvents` parses it (`:124-126`), and
   the apply loop matches it (`:238-241`). The fail-closed check covers every
   draw manifest (`:179-189`). IDs are assigned from 1 under a mutex
   (`device_wrapper.hpp:236-270`), so 0 is a safe missing sentinel.

4. **The test patches both manifests and uses the same ID as the event.** The
   fixture's `draw_1` and `draw_2` manifests are patched with `rtv_id=1`
   (`tests/vultra_tests.cpp:7492-7493`), and the event is
   `at_draw=2 event=clear rtv_id=1 ...` (`:7494-7497`). The event file is
   removed after a successful run (`:7509-7510`); the manifests remain patched
   (L3).

5. **L1 source caveat and main status rows are fixed.** The sequence caveat now
   describes matching clears and non-replayed copies/resolves
   (`frame_sequence.cpp:347-351`), and the T-137 rows in the six status files
   cross-reference T-138/T-139. The remaining stale text is in L1.

6. **M2-M4 residuals are recorded.** K-065 records address-keyed ID aliasing,
   the unbounded/process-wide log, and the RGBA8 UNORM clear-fill assumption.
   The live evidence is correctly scoped to one format-28 target/range.

7. **The committed test evidence is exact.** Our test run produced the same
   172-line file as `tests-output.txt`, including the WARP event lines (138-141),
   the `frame-sequence-clear` line (159), and `157 test(s), 0 failure(s)` (172).
   The test binary and output hashes match `verification.txt` and
   `run-summary.json`.

## Evidence assessment

- **Test output:** `docs/benchmarks/2026-12-10-frame-events-capture/tests-output.txt`
  has 172 lines, 157 passes, 0 failures, and the clear line
  `frame-sequence-clear outcome=replay-failed error=draw 2 did not produce a
  replay image: depth background replay did not match the captured RTV
  applied=1 final_match=0 mism=2073600`. Our run with
  `VULTRA_FRAME_SEQUENCE_TEST_DIR=%TEMP%\vultra-20mtd-seq` produced a
  byte-identical file. SHA-256 `D7A3F4DF...` matches `verification.txt`.
- **Test binary:** SHA-256 `997F6006...` matches `run-summary.json` and
  `verification.txt`. Its build string is
  `2026-12-10T21:27:20Z 8f2dea6ebf62-dirty`, i.e. a pre-commit dirty build; the
  final `sequence_caveat` string is not present in the executed binaries (the
  `vultra_bench.exe` from the same build still emits the old caveat). The clear
  test and `rtv_id` fail-closed string are present, and the behavior matches the
  committed source. The caveat change is source-only, which is acceptable for a
  string but should be noted.
- **Live capture:** the surviving `%TEMP%\vultra-20mtd-frame-events` directory
  still has 3,216 event lines (33 with `at_draw` 0-2, 3,170 clears, 33
  copy_resource, 13 copy_subresource, 0 resolve), a 245,569-byte event log, and
  a 170,837,485-byte capture. The in-range events are one clear at `at_draw=0`
  plus copies; `at_draw=2` has no clear. The committed `frame.txt`,
  `frame_events-excerpt.txt`, `frame-report.json`, `validate-output.txt`, and
  all three manifests hash to the values in `verification.txt`; all three
  manifests carry `rtv_id=1 rtv_resource_id=14 rtv_format=28`.
- **Fixture state:** `%TEMP%\vultra-20mtd-seq` manifests now contain an appended
  `rtv_id=1` and `frame_events.txt` is absent, consistent with a successful
  test run followed by cleanup. This is a mutable temp fixture, not a committed
  artifact; the committed manifests under
  `docs/benchmarks/2026-12-10-frame-sequence-replay/` still omit `rtv_id`.
- **Independent controls:** the four CLI scenarios listed under M1 were run on
  a copy (`%TEMP%\vultra-20mtd-seq-r2`) and the copy's manifest was restored
  afterward. They confirm the matching, silent-skip, and fail-closed branches.

## Review limits

- I did not rebuild. The executed test and CLI binaries are from a dirty
  pre-commit build (`8f2dea6-dirty`), not a clean `b861e37` build. The test
  output is byte-identical and the behavior matches the source, but a clean-tree
  rebuild was not performed. The final `sequence_caveat` string is not in the
  executed binaries.
- I did not rerun 20 Minutes Till Dawn or create a new live capture; the live
  evidence is the surviving original directory, checked against the committed
  hashes. The full 3,216-line event log is still uncommitted, so a future
  reviewer cannot re-derive it from the repository alone.
- GPU replay was exercised only through the existing opt-in fixture and CLI on
  this machine/adapter; cross-adapter and long-run behavior were not tested.
- I did not separately exercise the unasserted WARP resource-ID stability or
  the `VULTRA_FRAME_EVENTS`-absent fallback; those remain prior Low residuals.
- The clear test's fixture mutation and cleanup behavior was observed, not
  fixed; this review does not modify the test.

## Required fixes

1. **M1 test coverage:** add an automated negative test. At minimum, add a
   second clear line at the same `at_draw` with a different `rtv_id` and assert
   `applied_clears=1`; add a hermetic test where a draw manifest lacks `rtv_id`
   and a clear event exists, asserting `unsupported-capture` with the
   `clear events require rtv_id` error. Assert the exact 2,073,600-pixel clear
   mismatch rather than only `> 0`. Optionally record skipped clears with a
   reason.
2. **L1 stale docs:** update `COMPATIBILITY.md:48` to say the clear test
   executed (157/0, `applied=1`, 2,073,600 pixels); mark the T-137/T-136
   evidence READMEs and K-063 as pre-T-138 where they say clears/copies/resolves
   or stable resource identity are not captured/recorded; fix the `TASKS.md:152`
   double period.
3. **L2 K-065 precision:** state that ID/event work and the env checks run in
   ordinary rendering even when capture is off, and add the 3,216 events/15 s
   rate and the uncapped `LoadClearEvents` read. Correct the implementer
   response's overstatement.
4. **L3 test hygiene:** restore the fixture manifests and remove `frame_events.txt`
   with a scope guard (or use a per-run copy) so a failed assertion cannot
   contaminate the next run.
5. **L4 observability (optional):** emit `rtv_id` in `FrameValidationToJson`'s
   draw objects and expose a skipped-clear count/reason.

No source correctness fix is required for H1 or M1. The remaining prior Low
findings (WARP resource-ID/ordinal assertions and the fallback path) should stay
recorded and can be addressed with the M1 test work if practical.

## Implementer response

The implementer accepts the verdict and applied the required fixes.

| Finding | Response |
|---|---|
| M1 test coverage | **Fixed and executed.** Added a non-matching `rtv_id=2` clear case: `frame-sequence-clear-other outcome=frame-sequence-replayed applied=0 final_match=1`. Added the hermetic `frame_sequence_clear_requires_rtv_id` test: a fixture without manifest `rtv_id` fails closed with `unsupported-capture` and an `rtv_id` error. The matching clear now asserts exactly 2,073,600 mismatched pixels. 158 tests, 0 failures on the executed build. |
| L1 stale docs | **Fixed.** `COMPATIBILITY.md` now says the clear test executed; `TASKS.md` T-137 double period fixed; the T-136 and T-137 evidence READMEs and K-063 mark clears/copies/resolves/stable IDs as pre-T-138. |
| L2 K-065 precision | **Fixed.** K-065 states that every hooked call assigns IDs and formats the event line even when no event path is configured, that `FrameEventPath()` probes the environment per call, and that the log is unbounded (3,216 events in a 15 s run) and `LoadClearEvents` reads it uncapped. The earlier "unconditional ID/event work" phrasing is corrected in this response. |
| L3 test hygiene | **Fixed.** A `FileRestore` scope guard restores both fixture manifests and the event file, so a failed assertion cannot leave the fixture patched. The shared fixture currently retains `rtv_id=1` from the earlier run; the hermetic test covers the missing-ID path independently. |
| L4 observability | **Partially addressed.** `FrameValidationToJson` now emits `rtv_id` per draw. Skipped clears are still silent (no skipped-clear count/reason); recorded as a residual. |

The executed clear-test binary is `6E608BFFA80026CF84B21BD4629B14193C6D8AEB0BB15D4509E956C1D47CF26C`
from a dirty build (`2026-12-10T21:44:13Z b861e37b5c61-dirty`). Evidence:
`docs/benchmarks/2026-12-10-frame-events-capture/` (tests-output SHA-256
`FBB93F6B08C0609313EAC7DE2980EEB3A073F6A27D460B634E5B01D19EFD1B6D`).
