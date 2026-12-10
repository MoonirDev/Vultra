# Independent follow-up review - T-140 frame-sequence guards (r2)

Reviewer: Agent 10 (independent review)
Date: 2026-12-10
Scope: commit `24856bd` (`Fail closed on malformed frame events and mixed
resource IDs`), commit `23434c3` (`Record T-140 review fixes and live 806-810
assessment`), the current `src/translate/frame_sequence.cpp` and
`tests/vultra_tests.cpp`, and the evidence under
`docs/benchmarks/2026-12-10-frame-sequence-guards/` and
`docs/benchmarks/2026-12-10-live-806-810-assessment/`. The baseline is the
prior review `docs/reviews/2026-12-10-agent-10-t140-frame-sequence-guards.md`
and its M1/L1/L2/L3 findings. Previously accepted T-136/T-137/T-138/T-139
behavior was not re-reviewed except where T-140 depends on it.

Method: static review of both commits and the current source/tests; SHA-256
checks of every committed evidence artifact against `verification.txt` and
`run-summary.json`; a source count of `VULTRA_TEST` registrations and a string
check of the linked test binary; an attempted `cmd /c build\bin\vultra_tests.exe`
to confirm the Smart App Control block; and independent read-only runs of the
allowed `build\bin\vultra_bench.exe --translation-frame-sequence` on copies of
the shared `%TEMP%\vultra-20mtd-seq` two-draw fixture under
`%TEMP%\opencode\t140-r2`. The CLI runs exercised malformed color, missing
`at_draw`, missing `event=`, unknown event, missing `src_id`, missing clear
`rtv_id`, negative `at_draw`, trailing color garbage, mixed/partial/absent
`rtv_resource_id`, MSAA, writing copy, read-only copy and writing resolve. No
source, test, or tracked documentation file was modified; this review file is
the only new tracked file.

## Verdict: accept with required fixes

The main M1 failure class is fixed: a malformed clear color, a missing
`at_draw` or `event=` token, and non-numeric `at_draw`/ID values now fail with
`unsupported-event` before window filtering, and the review's exact truncated
color case no longer succeeds. The unconditional resource-ID check is in the
right place, works with no copy/resolve events, and preserves old captures that
carry no resource IDs. The evidence hashes are internally consistent and the
live 806-810 assessment is honest about being a capture-only, no-replay
assessment.

One Medium gap remains from the original M1: a `clear` event whose own
`rtv_id` token is missing is still not marked malformed. It becomes
`rtv_id=0`, is treated as a non-matching clear, is counted in
`skipped_clears`, and the sequence can report success. I reproduced this with
the allowed CLI (`success=true`, `skipped_clears=1`). The prior review listed
the missing clear `rtv_id` case inside M1 and required parse status for
`rtv_id`; that part was not implemented. A small fail-closed fix and a
regression case are required. The remaining findings are Low
parser-hardening, coverage, documentation and evidence follow-ups.

## Answers to the verification questions

1. **M1 strict parsing is mostly present, with one residual gap.** The loader
   now requires `at_draw` and `event=`, strictly parses `at_draw`, `rtv_id`,
   `dst_id`, `src_id`, `dst_sub`, `src_sub` and `format` when the token exists
   (`ParseEventU32`, `src/translate/frame_sequence.cpp:120-127`), and marks a
   clear malformed when its four-component color cannot be read (`:208-226`).
   `RunCapturedFrameSequence` rejects every `malformed` event with
   `unsupported-event` / `malformed frame event line` before the window check
   (`:309-316`). I re-ran the review's exact case
   `at_draw=2 event=clear rtv_id=1 color=1.0,0.0`: exit 3,
   `unsupported-event`, `applied=0`, `skipped=0`, `final_match=false`. Missing
   `at_draw`, missing `event=`, unknown event, non-numeric `at_draw`/`dst_id`
   and missing `src_id` also produced the expected outcomes. **However**, a
   clear with a valid color but no `rtv_id` is not detected: there is no
   `saw_rtv` flag, so `event.rtv_id` stays 0 and the clear is skipped as
   non-matching (`:182-185`, `:221-226`, `:337-347`). My CLI run of
   `at_draw=2 event=clear color=1.0,0.0,0.0,1.0` against the two-draw fixture
   returned exit 0, `frame-sequence-replayed`, `applied_clears=0`,
   `skipped_clears=1`, `success=true`. That is the same silent-ignore failure
   class M1 was meant to remove.
2. **The unconditional resource-ID check is correct.** It runs after the
   manifest count/order guard and before event loading
   (`src/translate/frame_sequence.cpp:286-306`). A first nonzero
   `rtv_resource_id` is recorded; a different nonzero value fails with
   `draw manifests disagree on rtv_resource_id`; a partial set fails with
   `only some draw manifests carry rtv_resource_id`; an all-zero set is
   accepted, preserving old captures. The copy/resolve branch now requires all
   draws to carry IDs and compares `event.dst_id` with the precomputed
   `sequence_resource_id` (`:380-397`). Independent CLI results: mixed IDs with
   **no** events -> exit 2 `unsupported-capture`; one missing ID -> exit 2
   `only some draw manifests carry rtv_resource_id`; no IDs and no events ->
   exit 0 `frame-sequence-replayed`; writing copy/resolve to resource 14 ->
   exit 3 `unsupported-event` / `unhandled=1`; read-only copy from 14 -> exit 0
   / `unhandled=0`. The check ordering and the use of `sequence_resource_id`
   are sound.
3. **The regression tests are present and the count is right, but they are
   source-only.** `VULTRA_TEST(` occurs 163 times (160 baseline + 3 new:
   `frame_sequence_rejects_mixed_resource_ids`,
   `frame_sequence_rejects_malformed_events`,
   `frame_sequence_rejects_multisampled_clear`). The linked
   `build\bin\vultra_tests.exe` contains all three names, so the tests
   compiled. The malformed-event table covers truncated color, missing
   `event=`, unknown event, non-numeric `at_draw`, missing `src_id`,
   non-numeric `dst_id`; the other tests cover mixed IDs, `rtv_resource_id`
   JSON emission, MSAA, and the JSON counters. The compact-format assertions
   are correct: `json::Serialize(..., false)` emits `"key":value` with no space
   (`src/core/json.cpp:358-372`), so `"skipped_clears":1`,
   `"unhandled_events":0` and `"rtv_resource_id":14` would match. `cmd /c
   build\bin\vultra_tests.exe` returned exit 4551 with the two-line Device Guard
   block, matching `tests-output-blocked.txt`; I did not require a full run.
   A missing-clear-`rtv_id` case and a missing-`at_draw` case are still not in
   the suite.
4. **The evidence is consistent and honest.** Every SHA-256 in the T-140
   `verification.txt`/`run-summary.json` matches the committed files, including
   `tests-output.txt` (`F2F94BDE...`), `tests-output-blocked.txt`
   (`428B7961...`), `cli-guard-output.txt` (`BC21F2A9...`) and the 163-test
   binary (`08D9D0F2...`). `tests-output.txt` is the last executed pre-fix
   160/0 run and ends with `160 test(s), 0 failure(s)`; the README says so
   explicitly. My independent CLI outcomes match `cli-guard-output.txt` for
   malformed color, unknown event, missing event, missing `src_id`,
   nonmatching clear (skipped=1), MSAA and mixed IDs. The live assessment
   hashes also match. Its claims are consistent with the committed excerpt and
   reports: the validator accepted one target group with 4 chained pairs; the
   manifests alternate resources 29/32; T-140 returns
   `draw manifests disagree on rtv_resource_id`; the 48 in-range events are
   copies only, no clear; two draws use the supported sprite pair and three an
   unsupported pair; `draws` is empty and no live replay was attempted. The
   phrase "no live replay" is accurate. The provenance of the earlier
   `at_draw=808` clear is not in the committed excerpt, and because this live
   capture has 48 in-window copies, the old conditional resource check would
   also have rejected it; the live assessment therefore does not isolate the
   new unconditional check. The CLI mixed-ID/no-event case does, and the README
   does not falsely claim the live run is that proof.
5. **New findings.** I found no new High/Medium beyond the M1 residual above.
   The global malformed-event rejection is deliberately broad: any malformed
   line in the process-wide `frame_events.txt`, including a line for an
   unrelated resource or outside the replay window, fails the sequence before
   window filtering. That is conservative, documented as "malformed event
   lines fail closed", and not a false-success bug, but it can reject an
   otherwise replayable capture on unrelated corruption; I treat it as a Low
   availability trade-off rather than a required fix. Old captures without
   `rtv_resource_id` still replay when no copy/resolve event needs IDs (I
   confirmed `no-ids-no-events` succeeds), so the unconditional check is
   backward compatible. The 163-test count is correct. The compact JSON
   assertions would pass.
6. **Low follow-ups.** The manifest-order test is still absent. The missing
   `at_draw` case is handled by code but has no committed test/CLI case. The
   JSON caveat still says "read-only copies" rather than "copies/resolves"
   (`src/translate/frame_sequence.cpp:576-582`, and the live
   `sequence-report.json`). `KNOWN_ISSUES.md:1032` and the T-138
   `run-summary.json:79` still say `LoadClearEvents`, the pre-T-140 name. The
   only full suite is 160/0 on the pre-fix build; the 163 tests are unexecuted.
   `verification.txt` pins the test binary but not `vultra_bench.exe`, so the
   CLI evidence is not tied to a hash. `ParseEventU32` still accepts a leading
   sign and saturates out-of-range values (e.g. `at_draw=-1` becomes
   4294967295 and the sequence succeeds as an out-of-window event), and the
   color parser does not reject trailing content after four floats
   (`color=1,0,0,1,garbage` is accepted and applied). These need arbitrary
   line corruption or manual editing rather than the writer's normal output,
   so they are Low hardening items.

## Findings

### M1 residual (Medium - fail-closed completeness) a clear without `rtv_id` is silently skipped

`LoadFrameEvents` sets `saw_dst`/`saw_src` for copy/resolve IDs but has no
equivalent for `rtv_id` (`src/translate/frame_sequence.cpp:182-185`). A clear
line with a valid color and no `rtv_id` token therefore has
`event.rtv_id == 0` and `malformed == false`. In classification the draw's
`rtv_id` is 1, so `event.rtv_id != draw.rtv_id`, the event is counted in
`skipped_clears`, and the sequence continues (`:337-347`). On the synthetic
two-draw fixture, `at_draw=2 event=clear color=1.0,0.0,0.0,1.0` produced:

```text
exit=0 outcome=frame-sequence-replayed error= applied=0 skipped=1 unhandled=0 success=True
```

This is the same class as the original M1: a malformed in-window clear that
cannot be attributed is ignored, and the tool reports success. The prior
review explicitly listed the missing clear `rtv_id` case and required parse
status for `rtv_id`; the implementer response's "M1 Fixed" is therefore
incomplete. The normal writer emits `rtv_id` before the color
(`src/translate/device_wrapper.hpp:2978`), so a simple short write usually
loses the color too and is caught, but an interleaved/concurrent append,
manual edit or older/incomplete line can produce this shape, and the guard's
contract is to fail closed rather than reason about how the line was damaged.

Required fix: track whether the `rtv_id` token was seen and mark a `clear`
malformed when it is absent (or otherwise require the token for clear events),
return `unsupported-event` before window filtering, and add a regression test
(same fixture pattern as `frame_sequence_rejects_malformed_events`) plus a
CLI guard case while the test binary is blocked. Refresh the 163-test evidence
and the "malformed event lines fail closed" wording afterwards.

### L1 (Low - parser hardening) `ParseEventU32` accepts signed/overflow values and the color parser accepts trailing content

`ParseEventU32` uses `std::strtoul` with an end-pointer check but no sign or
range check (`src/translate/frame_sequence.cpp:120-127`). `at_draw=-1` is
accepted as 4294967295, falls outside the window, and the sequence succeeds;
`dst_id`/`src_id` values above `UINT32_MAX` likewise saturate. The clear-color
reader stops after four floats and does not require end-of-token
(`:208-218`), so `color=1.0,0.0,0.0,1.0,garbage` is accepted and applied (my
CLI run applied the clear and then failed on the pixel mismatch, not on
parsing). These are not reachable from the normal `%u`/`%.6f` writer format
without corruption or manual editing, but they weaken the "strict numeric
parsing" claim. Reject a leading sign, reject values above `UINT32_MAX`, and
require the color stream to be exhausted after the fourth component if a
follow-up hardening pass is taken.

### L2 (Low - coverage/documentation) order and missing-`at_draw` tests are absent, and stale names/wording remain

- The manifest order/count guard (`src/translate/frame_sequence.cpp:274-285`)
  still has no committed regression test; the prior L1 asked for one. It was
  independently confirmed with a crafted fixture in the first review, but the
  suite does not protect it.
- The code handles a missing `at_draw` (`!event.has_draw`), but the new test
  table does not include it, and `cli-guard-output.txt` has no such case.
- The JSON caveat still says "read-only copies are left to the per-draw
  capture" (`src/translate/frame_sequence.cpp:581-582`); the guard also
  ignores read-only resolves. The live `sequence-report.json` carries the same
  narrow caveat.
- `KNOWN_ISSUES.md:1032` and
  `docs/benchmarks/2026-12-10-frame-events-capture/run-summary.json:79` still
  say `LoadClearEvents`; the function was renamed to `LoadFrameEvents` in
  `9280e6d`. The T-138 "skipped clears are silent" line was corrected, but the
  stale function name was not.

### L3 (Low - evidence) the full 163-test suite has not run and the CLI binary is not hash-pinned

`tests-output.txt` is a reproducible pre-fix 160/0 run, and the README,
`run-summary.json` and status docs disclose that the 163-test build is
SAC-blocked. That is honest, but it means the new test assertions themselves
(including the compact JSON checks and the mixed-ID test) have not been
executed; the CLI validates the shared `RunCapturedFrameSequence`
implementation, not the test harness. `verification.txt` pins the test binary
hash but not `vultra_bench.exe`, so the CLI guard output is not tied to a
specific bench binary. Refresh the suite and pin the bench hash when the
environment allows.

### L4 (Low - live assessment provenance) the motivating `at_draw=808` clear is not in the committed excerpt, and the live capture does not isolate the unconditional check

The live 806-810 README says the earlier process-wide log showed a clear at
`at_draw=808`; no committed file contains that line, so a reader cannot verify
why range 806-810 was chosen. The new run's 48 in-range events are all
`copy_resource` lines (confirmed in the excerpt), so the pre-fix conditional
copy/resolve resource-ID check would also have rejected the capture. The
committed `sequence-report.json` confirms the new build rejected it, but the
live run does not demonstrate that the check is unconditional; the CLI
mixed-ID/no-event case does. The README's wording is close but could state
this distinction explicitly. This is provenance/clarity, not a false claim.

## Verified-correct points

1. **Malformed color now fails closed.** The exact prior-review case
   `at_draw=2 event=clear rtv_id=1 color=1.0,0.0` returns exit 3,
   `unsupported-event`, `malformed frame event line`, with no applied or
   skipped clear. Missing `at_draw`, missing `event=`, non-numeric `at_draw`
   and non-numeric `dst_id` behave the same.
2. **Malformed rejection precedes window filtering.** The `malformed` scan is
   after capture/manifest/resource validation and before the `at_draw` window
   loop (`src/translate/frame_sequence.cpp:309-318`). Unknown events are
   rejected in-window; missing `dst_id`/`src_id` on an in-window copy is
   `unsupported-capture`.
3. **The unconditional resource-ID check is correct and ordered well.** It
   runs after the manifest order guard, checks all nonzero IDs for agreement,
   rejects partial ID sets, and leaves all-zero old captures alone. Mixed IDs
   with no copy events return `unsupported-capture`; the copy/resolve branch
   uses `sequence_resource_id`.
4. **Old captures without resource IDs still replay.** With both
   `rtv_resource_id` lines removed and no events, the fixture returned exit 0,
   `frame-sequence-replayed`, `success=true`. The compatibility concern in the
   review question does not materialize when no copy/resolve event needs IDs.
5. **Read-only versus writing copies/resolves remains correct.** Writing copy
   to 14 and writing resolve to 14 return `unsupported-event` /
   `unhandled_events=1`; reading from 14 returns `unhandled_events=0` and
   succeeds. The format/sample guard still rejects MSAA with
   `unsupported-format` before replay (CLI: `samples 2`).
6. **The 163-test count is correct.** There are 163 `VULTRA_TEST(`
   registrations; the three new tests are present in the linked binary. The
   compact-format JSON assertions (`"skipped_clears":1`,
   `"unhandled_events":0`, `"rtv_resource_id":14`) match the serializer's
   actual no-space-after-colon output.
7. **The T-140 evidence hashes are internally consistent.** All four hashes in
   `verification.txt`/`run-summary.json` match the files on disk, and the test
   binary hash matches. The blocked output matches a live `cmd /c` attempt
   (exit 4551) byte-for-byte in substance.
8. **The live 806-810 assessment is honest about scope and outcome.** The
   validator report shows one group/4 chained pairs; the sequence report shows
   `unsupported-capture` on mixed resources 29/32 with an empty `draws` array;
   the excerpt has 48 copies and no clear; the supported/unsupported shader
   split is visible in the manifests; the text repeatedly says no replay was
   attempted and that the validator's shape grouping is the reason the
   resource-ID guard matters.
9. **The status docs disclose the pre-fix suite and the SAC block.** The
   README, `run-summary.json`, `PROJECT_STATE.md`, `TASKS.md`,
   `COMPATIBILITY.md`, `KNOWN_ISSUES.md` and `GOAL_STATUS.md` all say the
   last full run was 160/0 and the 163-test build is SAC-blocked; none claims a
   full green run of the new suite.

## Evidence assessment

- `docs/benchmarks/2026-12-10-frame-sequence-guards/tests-output.txt` is a
  byte-identical copy of the last executed 160/0 pre-fix run
  (`F2F94BDE...`), including the matching/non-matching/pre-first clear,
  read-only copy, writing copy/resolve, format 87 and missing-resource-ID
  lines. It predates the new tests by design.
- `tests-output-blocked.txt` (`428B7961...`) and `verification.txt` record the
  Smart App Control block; a live `cmd /c` attempt returned exit 4551 and the
  same Device Guard message.
- `cli-guard-output.txt` (`BC21F2A9...`) matches my independent CLI results for
  malformed color, unknown event, missing event token, missing `src_id`,
  nonmatching clear, MSAA and mixed IDs. It does not cover the missing clear
  `rtv_id` case, which is the M1 residual.
- The T-140 evidence bundle does not include a sequence report with a
  successful `skipped_clears=1` JSON result; the CLI text records `skipped=1`,
  and the live assessment's sequence report has `skipped_clears=0`. The new
  opt-in JSON assertion is source-only until the test binary is allowed.
- The live assessment hashes all match its `verification.txt`. The full
  3,207-line event log and the ~260 MB draw binaries are not committed, which
  is disclosed. The committed excerpt is a subset and does not show the
  earlier `at_draw=808` clear, so the range-selection motivation is not
  independently reproducible from the bundle.
- The live assessment's "no replay" claim is supported by the empty `draws`
  array and the repeated text; I found no statement that a replay succeeded.

## Review limits

- I did not rebuild. The 163-test binary is the committed hash
  (`08D9D0F2...`) but Smart App Control blocks execution; the new tests were
  reviewed statically, and their CLI-equivalent behavior was exercised through
  `vultra_bench.exe`.
- I did not run the full 160/0 suite; I verified the committed output hash and
  its ending. The executable that produced it has been overwritten by the
  163-test build, so I cannot re-run that exact binary.
- I did not rerun the live 20 Minutes Till Dawn capture. The 806-810 assessment
  review is static against the committed excerpt, manifests, reports and
  verification files. The full event log and draw binaries are not available.
- The CLI runs used copies of the synthetic 20MTD two-draw fixture on this
  machine/adapter; they are not live game runs. The success-path replay for
  the read-only and no-ID cases used the same existing Vulkan replay paths as
  the accepted T-137/T-139 work, not a new capture.
- I did not mutate source to prove the tests fail without the guards. The M1
  residual and parser-hardening observations rest on the current branch
  conditions and the independent malformed-input CLI runs.
- The working tree was clean before this review; this review file is the only
  new tracked file.

## Required fixes

1. **M1 residual:** treat a clear event with no `rtv_id` token as malformed and
   fail closed (`unsupported-event`) before window filtering; add a regression
   test (and a CLI guard case while the test binary is blocked); refresh the
   163-test evidence and any "malformed lines fail closed" wording.

Optional follow-ups: reject signed/overflow `ParseEventU32` values and
trailing color content (L1); add the manifest-order and missing-`at_draw`
tests and correct the JSON caveat/stale `LoadClearEvents` names (L2); run and
pin the 163-test suite and the bench binary when the environment allows (L3);
clarify the live assessment's `at_draw=808` provenance and the fact that the
live capture does not isolate the unconditional check (L4).

## Implementer response

The implementer accepts the verdict and applied the required fix plus the practical low follow-ups.

| Finding | Response |
|---|---|
| M1 residual: clear without `rtv_id` | **Fixed and executed.** `LoadFrameEvents` now tracks `saw_rtv`; a clear without `rtv_id` is marked malformed and rejected with `unsupported-event` before window filtering. Added the regression case and a CLI case (`[clear-missing-rtv-id] unsupported-event: malformed frame event line`). |
| L1 signed/overflow and trailing color | **Fixed.** `ParseEventU32` uses `std::from_chars` for unsigned parsing (rejects `-1` and overflow); color parsing rejects trailing components. Added CLI cases `negative-at-draw` and `color-trailing`, both `unsupported-event`. |
| L2 caveat/stale names | **Fixed.** The JSON caveat says "read-only copies/resolves"; K-065 and the T-138 evidence use `LoadFrameEvents` instead of `LoadClearEvents`. |
| L3 run/pin | **Fixed.** The block lifted; the 163-test suite executed `163/0` on build `2026-12-10T22:22:39Z 23434c34c2e8-dirty`. The evidence now pins `vultra_tests.exe` and `vultra_bench.exe` SHA-256, keeps the previous 160/0 output and the blocked attempt as history, and refreshes the CLI log. |
| L4 live provenance | **Documented.** The live assessment now states that the earlier `at_draw=808` clear came from the separate 0-2 log and did not reproduce, and that the live capture's copies mean it does not isolate the unconditional branch; the mixed-ID CLI fixture does. |

Remaining low gaps: no dedicated manifest-order test (the validator normally rejects such captures before the sequence), and the fixture is still one title/adapter. The 163-test suite is the executed evidence.
