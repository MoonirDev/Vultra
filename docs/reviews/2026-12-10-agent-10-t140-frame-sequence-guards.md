# Independent review - T-140 frame-sequence event guards

Reviewer: Agent 10 (independent review)
Date: 2026-12-10
Scope: commits `9280e6d` (`Guard frame-sequence replay against unhandled frame
events`), `925ca65` (`Record T-140 frame-sequence event guards`) and `395623b`
(`Clarify unhandled_events semantics in T-140 evidence`), plus the current tree
and the evidence under `docs/benchmarks/2026-12-10-frame-sequence-guards/`. The
baseline is the accepted T-138/T-139 work in
`docs/reviews/2026-12-10-agent-10-t138-frame-events-r3.md`; previously accepted
T-136/T-137 behavior is not re-reviewed except where T-140 depends on it.

Method: static review of the three commits and the current
`src/translate/frame_sequence.cpp`, `src/translate/frame_capture.cpp`,
`src/include/vultra/translate/frame_sequence.hpp`,
`src/include/vultra/translate/frame_capture.hpp`, `tests/vultra_tests.cpp` and
the status/evidence docs; a full run of
`build\bin\vultra_tests.exe` with
`VULTRA_FRAME_SEQUENCE_TEST_DIR=%TEMP%\vultra-20mtd-seq` (160 tests, 0
failures); a byte-for-byte SHA-256 comparison of that output with the committed
`tests-output.txt`; SHA-256 checks of the committed test output and test
binary; before/after hashes of the shared fixture; and read-only runs of the
existing `build\bin\vultra_bench.exe --translation-frame-sequence` on
throw-away fixtures under `%TEMP%\opencode\t140-review` to exercise guard
branches the committed tests do not cover. No source, test, or tracked
documentation file was modified; this review file is the only new tracked file.

## Verdict: accept with required fixes

The event-window math, manifest ordering guard, read-only/writing distinction,
format guard and evidence reproduction are correct. One Medium fail-closed gap
remains: malformed in-window event lines, most importantly a clear with a
truncated/unparsable color, are discarded while loading the event file, before
window classification. I reproduced a false success on a copy of the actual
two-draw fixture with such a line (`success=true`, `skipped_clears=0`,
`unhandled_events=0`). A real clear or copy whose line was partially written
can therefore be silently ignored, which is the failure class T-140 exists to
prevent. The remaining findings are Low coverage/documentation issues.

## Answers to the verification questions

1. **Window and index math are correct.** The capture hook logs
   `at_draw=DrawOrdinal().load()` at the time of the clear/copy/resolve
   (`src/translate/device_wrapper.hpp:2974`, `:2993`, `:3009`, `:3029`), and
   `DrawOrdinal` is the next global draw ordinal (`:3056-3059`). An event at
   `at_draw == first_ordinal` therefore happened before the first captured
   draw and is already inside that draw's captured `rtv_before.bin`;
   `at_draw` in `(first_ordinal, last_ordinal]` is between draws and can affect
   the replayed image; `at_draw > last_ordinal` happened after the final draw
   and cannot affect the final image. The code implements exactly that window
   (`src/translate/frame_sequence.cpp:265-274`), and `index =
   at_draw - first_ordinal` (`:275`) is the draw reached by the event because
   the validator requires `frame.txt` ordinals to be contiguous from
   `range_start` (`src/translate/frame_capture.cpp:164-170`). The count/order
   guard (`frame_sequence.cpp:249-260`) compares the validated draw summaries
   with a fresh `frame.txt` parse, so a manifest `draw_index` that disagrees
   with `frame.txt` fails closed; a crafted `draw_index=7` fixture returned
   `unsupported-capture` / `draw manifest order does not match frame.txt`.
2. **The read-only/writing distinction is correct and deliberately
   conservative.** All three event types test `event.dst_id ==
   target_resource_id` before ignoring the event
   (`frame_sequence.cpp:346-355`). A copy or resolve whose `dst_id` is the
   replayed resource is treated as a write regardless of `dst_sub`, which is
   safe: a write to any subresource of the target resource may change the
   replayed resource, and the guard does not try to prove subresource
   disjointness. `dst_sub`/`src_sub` are parsed but intentionally unused
   (`:180-185`). A copy whose `src_id` is the target and whose `dst_id` is a
   different resource cannot change the target image; a resolve whose
   `src_id` is the target is likewise read-only. Because the sequence feeds
   each later draw only the previous replayed RTV pixels and loads every other
   input (including textures copied from the target) from that draw's captured
   directory, leaving read-only copies to the per-draw capture is consistent
   with the sequence's single-target model. The only qualification is the
   pre-existing T-137 semantics that `success` requires the final image match,
   not every intermediate `pixels_match`
   (`frame_sequence.cpp:492-494`); `matched_draws` is still reported, and this
   is not a T-140 regression.
3. **Fail-closed coverage is mostly complete, with one gap.** Missing event
   `dst_id`/`src_id` (`frame_sequence.cpp:318-326`), missing manifest
   `rtv_resource_id` (`:327-335`), disagreeing resource IDs across draws
   (`:336-345`), unknown in-window event types (`:361-364`), an event with no
   `event=` token (unknown type, same branch), count/order mismatch
   (`:249-260`) and unsupported clear format (`:295-304`) all fail closed.
   I confirmed unknown, no-`event`, order-mismatch, resource-ID-disagreement
   and missing-`dst`/`src` cases with the existing binary on synthetic 4x4
   fixtures. The exception is malformed clear colors: `LoadFrameEvents` drops
   any clear whose color cannot be parsed before the window check
   (`:200-203`), so an in-window clear with a truncated color is neither
   applied, nor skipped/counted, nor rejected. Non-numeric `at_draw` values
   are coerced to 0 by `strtoul` without an end check (`:153-156`), and
   non-numeric `dst_id`/`src_id` values become 0 with `has_ids=true`
   (`:172-179`, `:202`), so a malformed writing copy can be treated as a
   read-only copy. Multiple writing events count only the first because the
   function returns immediately; the README/run-summary now say "the first
   blocking write", which matches the implementation.
4. **The format guard is correct and runs before any fill.** The check
   requires `draw.rtv_format == 28` and `draw.samples == 1`
   (`frame_sequence.cpp:295-304`), is executed during event classification
   before `MakeTempDirectory`/replay (`:367-440`), and rejects sRGB/BGRA and
   MSAA targets rather than filling them with RGBA8 bytes. The fill itself is
   unchanged from T-139: clamp to `[0,1]`, multiply by 255 and add 0.5
   (`:427-437`). That is the expected conversion for the synthetic exact 0/1
   colors; the 6-decimal capture format and round-half-up tie behavior are
   pre-existing and not material to the 20MTD format-28 evidence.
5. **The live 0-2 capture is consistent with the docs.** In
   `docs/benchmarks/2026-12-10-frame-events-capture/frame_events-excerpt.txt`
   the only clear is the pre-first `at_draw=0 rtv_id=1` line (line 8), and the
   in-window copies that mention resource 14 read it
   (`dst_id=15 src_id=14` line 13, `dst_id=18 src_id=14` line 15,
   `dst_id=20 src_id=14` line 24, `dst_id=19 src_id=14` line 26); there is no
   `dst_id=14` in the excerpt. All three committed manifests carry
   `rtv_id=1 rtv_resource_id=14 rtv_format=28`, so T-140 would classify the
   in-window copies as read-only and ignore the pre-first clear. The claim in
   K-066 that the live in-range copies read rather than write resource 14 is
   accurate. This is a static consistency check; no live 0-2 replay was run.
6. **The evidence is honest about being test-only.** The README states
   "test-only increment", "not a new live capture", no live game run
   (`docs/benchmarks/2026-12-10-frame-sequence-guards/README.md:3-4`,
   `:53-63`); the run summary records `kind=test-only`, `live_game_run=false`
   and the dirty `ccc009f` build. The committed 160/0 output is reproducible
   byte-for-byte (`F2F94BDE...`), the test binary hash matches
   (`D5611E4D...`), and the shared fixture was byte-identical before and after
   my run with no `frame_events.txt` left behind, so the manifest patching and
   restoration described in the README is real. The dirty pre-commit build is
   disclosed rather than presented as a clean commit build.
7. **New findings:** the Medium below (M1) and three Low findings. The
   correctness-first decision to fail closed on a writing copy/resolve is
   appropriate; the only caveat is that it rejects even a write to a disjoint
   subresource of the target resource, which the README already records as a
   limitation. Skipped-clear counting is otherwise coherent (pre-first and
   non-matching counted once, outside-window not counted), except that
   malformed clears are dropped before they can be counted (M1). The JSON
   caveat is directionally correct; minor wording gaps are in L2.

## Findings

### M1 (new, Medium - fail-closed completeness) malformed in-window event lines bypass the guard

`LoadFrameEvents` discards a `clear` event when the four color floats cannot
be parsed (`src/translate/frame_sequence.cpp:189-198`, `:200-203`). The
discard happens before the `at_draw` window check (`:265-274`), so an
in-window clear with a truncated color is not applied, not counted as
skipped, and not rejected. The same loader uses `std::strtoul` without an end
pointer check, so `at_draw=foo` becomes 0 and is treated as outside/pre-first
(`:153-156`, `:266`); a line with no `at_draw` token at all is dropped
(`:200`). `dst_id=foo`/`src_id=foo` become 0 while
`has_ids` stays true, so a malformed writing copy is treated as a read-only
copy (`:172-179`, `:202`, `:346-359`). A clear event whose own `rtv_id` is
missing is treated as a non-matching clear and counted as skipped rather than
failed (`:291-293`).

I demonstrated the consequence on a copy of the shared two-draw 20MTD
fixture (not the original and not a live game run): I wrote
`at_draw=2 event=clear rtv_id=1 color=1.0,0.0` and ran
`vultra_bench --translation-frame-sequence`. The result was
`success=true`, `outcome=frame-sequence-replayed`, `skipped_clears=0`,
`applied_clears=0`, `final_match=true`, with no error. A well-formed magenta
clear at the same ordinal produces a 2,073,600-pixel mismatch in the committed
test, so this is exactly the event class the guard must not silently ignore.
The event log is written with a single `WriteFile` whose byte count is not
checked (`src/translate/device_wrapper.hpp:2722-2733`), so a short/failed write
or a crash during append can leave a partial line; the clear buffer itself is
large enough for FLOAT values and is not the likely source. The status docs
currently overstate the guarantee: "Every in-window event is classified"
(`PROJECT_STATE.md:97`) and "classifies every event in the replay window"
(`README.md:8-9`).

Required fix: retain parse status for clear/color, `at_draw`, `rtv_id`,
`dst_id` and `src_id`, and fail closed (for example `unsupported-capture` or
`unsupported-event`) when an event line is malformed and cannot be proven
outside the window; do not silently drop a clear or coerce an unparsable
window/ID to 0. Add a hermetic regression test with a malformed in-window
clear color asserting `success=false` and the specific outcome, plus a
non-numeric ID/`at_draw` case if practical. Refresh the 160/0 evidence and
status text afterwards.

### L1 (new, Low - test coverage) several new guard branches have no regression test

The committed tests cover matching/pre-first/non-matching clears, read-only
copy, writing copy, writing resolve, format 87 and missing
`rtv_resource_id` (`tests/vultra_tests.cpp:7550-7711`). They do not cover an
unknown in-window event, a line with no `event=` token, a manifest
`draw_index`/order mismatch, disagreeing `rtv_resource_id` values, missing
event `dst_id`/`src_id`, `rtv_samples != 1`, or the JSON serialization of
`skipped_clears`/`unhandled_events`. I exercised the unknown/no-event,
order-mismatch, disagreement and missing-ID cases with throw-away 4x4 fixtures
and the existing binary and they behaved correctly (`unsupported-event` for
unknown/no-event, `unsupported-capture` for order/disagreement/missing IDs),
but none is protected by the suite. These
cases fail before GPU replay, so they can be added as hermetic tests without
the external fixture. The three new hermetic tests already present
(`frame_sequence_clear_requires_rtv_id`,
`frame_sequence_clear_rejects_unsupported_format`,
`frame_sequence_copy_requires_resource_id`) are a good pattern.

### L2 (new, Low - documentation) stale names and narrow qualifiers

- `KNOWN_ISSUES.md:1017` still says the sequence's `LoadClearEvents` reads the
  event file uncapped; the function was renamed to `LoadFrameEvents` in
  `9280e6d`. T-138's
  `docs/benchmarks/2026-12-10-frame-events-capture/run-summary.json:79` also
  uses `LoadClearEvents`, and line 80 still says "Skipped clears are silent",
  which T-140's counters supersede.
- The JSON caveat says "read-only copies are left to the per-draw capture"
  (`frame_sequence.cpp:535-541`), but the guard also ignores read-only
  `resolve` events (`:315-359`); the README says "copies/resolves", so the
  caveat is narrower than the implementation.
- K-066 and the README's bullet "copies/resolves that write the replayed
  resource fail `unsupported-event`" omit the window/pre-first qualifier: a
  writing copy at `at_draw == first` is intentionally skipped because its
  effect is already in the first captured before image
  (`frame_sequence.cpp:269-274`). The code comment is correct; the public
  wording could be read as unconditional.

### L3 (new, Low - evidence) counters and `rtv_resource_id` serialization have no committed runtime artifact or assertion

The tests print `skipped_clears`/`unhandled_events`, but nothing calls
`FrameSequenceToJson` and checks the fields, and the T-140 evidence directory
has no sequence report containing them. `FrameValidationToJson` emits
`rtv_resource_id` (`src/translate/frame_capture.cpp:299`), but no test asserts
it and the committed T-138 `frame-report.json` predates the field (the same
evidence gap noted in the T-138 r3 review). A small JSON assertion or a
committed guard-run report would make the "result JSON now carries" claim
reproducible from the evidence bundle rather than only from source review.
This is not a correctness blocker.

## Verified-correct points

1. **Event window and ordinal mapping.** Pre-first `at_draw == first` is
   skipped; `(first, last]` maps to `index = at_draw - first`; `> last` is
   outside the final image. The validator's contiguity requirement
   (`frame_capture.cpp:164-170`) makes the mapping unambiguous, and the
   defensive `index >= frame.draws.size()` check (`frame_sequence.cpp:275-282`)
   is present.
2. **Manifest count/order guard.** Draw summaries are compared one-for-one
   with a fresh `frame.txt` parse (`:249-260`); a crafted mismatched
   `draw_index` produced `unsupported-capture` with the expected order error.
3. **Read-only versus writing copies/resolves.** The guard checks the
   destination resource for all three event types, is conservative about
   subresources, and leaves source-only reads to the per-draw capture
   (`:315-359`). The test's read-only `copy_resource dst_id=1 src_id=14`
   succeeds with `unhandled_events=0`, while `dst_id=14` fails with
   `unsupported-event`/`unhandled_events=1`.
4. **Fail-closed paths that are implemented.** Missing event IDs, missing
   manifest resource IDs, disagreeing resource IDs, unknown event types, and
   count/order mismatches all return a non-success outcome before replay.
   Unknown/no-`event`/order/disagreement/missing-ID cases were independently
   confirmed with the existing binary.
5. **Format guard ordering and content.** The 28/single-sample check runs
   during classification, before any temp copy, replay, or fill
   (`frame_sequence.cpp:295-304`, `:367-440`); format 87 returns
   `unsupported-format` with the expected error, and no RGBA8 fill occurs for
   a rejected target.
6. **Counters and JSON.** `skipped_clears` and `unhandled_events` are in the
   result struct (`frame_sequence.hpp:45-47`) and are serialized
   (`frame_sequence.cpp:526-527`); the CLI writes the JSON report
   (`src/cli/main.cpp:2055-2073`). The caveat was updated to describe clear
   application and copy/resolve failing closed.
7. **Live 0-2 consistency.** The excerpt and manifests support the README's
   claim: the only clear is pre-first, and every in-window copy that touches
   resource 14 reads it. No live T-140 replay was performed; the conclusion is
   a static consistency check.
8. **Evidence reproduction.** My `cmd /c` run with the environment variable
   produced SHA-256 `F2F94BDE3A88835AE15EF035EE441607D9E47EC5F6DB94B82CB2129EA6B3D535`,
   identical to the committed `tests-output.txt` and to
   `verification.txt`/`run-summary.json`; the binary hash
   `D5611E4D89DF88A0125C282F5BA558F3CFABE7EB568ED7ECA4ACE3FE51797BB4`
   matches. The output ends with `160 test(s), 0 failure(s)` and contains the
   eight guard lines quoted in the README.

## Evidence assessment

- `tests-output.txt` is a byte-identical copy of a reproducible 160/0 run,
  including the matching clear (`applied=1`, 2,073,600 pixels mismatched), the
  non-matching and pre-first clears (`applied=0`, `skipped=1`, exact match),
  the read-only copy (`unhandled=0`, match), the writing copy and resolve
  (`unsupported-event`, `unhandled=1`), format 87 (`unsupported-format`) and
  the missing resource ID (`unsupported-capture`).
- `verification.txt` and `run-summary.json` agree on both hashes; the dirty
  `ccc009f` build and the test-only scope are stated explicitly. The 160/0
  output and the test binary are pinned by hash.
- The shared `%TEMP%\vultra-20mtd-seq` fixture was unchanged across my run:
  both manifests retained their original `rtv_id=1` text (no residual
  `rtv_resource_id`), and no `frame_events.txt` remained. The test's
  `ensure_field`/`FileRestore` patch is therefore transient as documented.
- The evidence bundle does not contain a sequence JSON report with
  `skipped_clears`/`unhandled_events`, and `rtv_resource_id` serialization has
  no committed report or test assertion (L3). This is an evidence gap, not a
  false claim.
- The T-140 evidence is test-only and says so; it is not a substitute for a
  live 0-2 replay or a capture containing an intermediate clear. K-066 records
  the relevant limits (no live intermediate-clear frame, copies/resolves not
  replayed, sRGB/BGRA unsupported).

## Review limits

- I did not rebuild. The executed binary is the committed hash from a dirty
  pre-commit tree; I verified behavior by running that pinned binary and by
  static review of the committed source. I cannot prove the binary was linked
  from exactly the committed bytes, only that the documented dirty build,
  hash, behavior and source agree.
- I did not rerun the live 20 Minutes Till Dawn capture. The live 0-2
  consistency check is static against the committed excerpt/manifests.
- The guard cases that depend on `VULTRA_FRAME_SEQUENCE_TEST_DIR` silently
  skip when the variable is unset; only the three hermetic guard tests run
  unconditionally. The committed output proves the fixture cases ran on this
  machine, but a CI run without the fixture would not exercise them.
- My independent branch checks used throw-away 4x4 fixtures and, for the
  malformed-clear demonstration, a copy of the shared synthetic fixture; they
  are not live game runs and not committed evidence.
- GPU replay was exercised only through the existing two-draw fixture on this
  machine/adapter; cross-adapter and long-run behavior were not tested.
- I did not mutate source to prove the tests fail without the guards; the
  conclusions rest on the branch conditions, the positive/negative fixture
  runs, and the independent malformed-input runs.
- The working tree contains an unrelated untracked
  `docs/benchmarks/2026-12-10-live-806-810-assessment/` directory, which I did
  not read or modify; it is not part of this review.

## Required fixes

1. **M1:** Do not drop malformed in-window event lines or coerce unparsable
   `at_draw`/`dst_id`/`src_id`/`rtv_id` values to 0. Fail closed when an event
   cannot be classified or proven outside the replay window, and add a
   regression test for a malformed-color clear in the window (and preferably
   a non-numeric ID/`at_draw` case). Refresh the evidence count/hash and the
   "every event is classified" wording afterwards.

Optional follow-ups: add the L1 hermetic branch tests, correct the L2 stale
names/qualifiers, and add the L3 JSON assertion or committed sequence report.

## Implementer response

The implementer accepts the verdict and applied the required fixes.

| Finding | Response |
|---|---|
| M1 malformed events | **Fixed.** `LoadFrameEvents` now uses strict numeric parsing, requires `at_draw` and `event=`, requires a valid four-component clear color, and marks any parse failure `malformed`. `RunCapturedFrameSequence` fails closed with `unsupported-event`/`malformed frame event line` before window filtering. Regression tests cover malformed color, non-numeric `at_draw`, missing `event=`, unknown event, missing `src_id`, and non-numeric IDs. |
| L1 branch tests | **Mostly fixed.** Added tests for unknown events, missing `event=`, missing `dst_id`/`src_id`, `samples != 1`, and mixed resource IDs, plus a `FrameValidationToJson` `rtv_resource_id` assertion. A manifest-order mismatch test was not added; the order guard remains untested. |
| L2 stale docs | **Fixed.** K-066 and the T-138 evidence now describe the T-140 guards; the T-138 "skipped clears are silent" line says they are counted but not individually logged. The JSON caveat still says "read-only copies" rather than "copies/resolves"; the binary string was not regenerated after that wording note. |
| L3 JSON evidence | **Fixed.** The opt-in test asserts `"skipped_clears":1` and `"unhandled_events":0` in the serialized result, and `cli-guard-output.txt` records the executed CLI counters. |

Additional fix from the live assessment: stable resource IDs are now checked
unconditionally when present, so a two-resource capture fails closed even
without copy events. The live 806-810 capture (`docs/benchmarks/2026-12-10-live-806-810-assessment/`)
is rejected with `draw manifests disagree on rtv_resource_id`; the validator
had accepted it as one group.

Execution status: the last full suite ran 160/0 on the pre-fix build. The
review-fix build compiles 163 tests, but the freshly linked `vultra_tests.exe`
is Smart App Control-blocked (Device Guard exit 4551), so the new cases were
executed through the allowed `vultra_bench.exe` CLI on fixture copies
(`cli-guard-output.txt`): malformed color, unknown event, missing event token,
missing `src_id`, non-matching clear (`skipped=1`), MSAA clear, and mixed
resource IDs all produced the expected outcomes. The unit tests are
source-only until the test binary is allowed. Evidence hashes are in
`docs/benchmarks/2026-12-10-frame-sequence-guards/verification.txt`.
