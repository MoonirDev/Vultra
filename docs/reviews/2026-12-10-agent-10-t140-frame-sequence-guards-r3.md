# Independent follow-up review - T-140 frame-sequence guards (r3)

Reviewer: Agent 10 (independent review)
Date: 2026-12-10
Scope: commit `813bf75` (`Require rtv_id on clears and reject signed or trailing
event fields`), commit `40cf0f6` (`Record executed 163-test T-140 evidence`), the
current `src/translate/frame_sequence.cpp` and `tests/vultra_tests.cpp`, and the
evidence under `docs/benchmarks/2026-12-10-frame-sequence-guards/` and
`docs/benchmarks/2026-12-10-live-806-810-assessment/`. The baseline is the r2
review `docs/reviews/2026-12-10-agent-10-t140-frame-sequence-guards-r2.md` and
its M1 finding plus L1-L4 follow-ups. Previously accepted T-136/T-137/T-138/T-139
behavior was not re-reviewed except where T-140 depends on it.

Method: static review of both commits and the current source/tests/docs; SHA-256
checks of every committed evidence artifact against `verification.txt` and
`run-summary.json`; a count of `VULTRA_TEST` registrations; an independent full
run of the pinned `build\bin\vultra_tests.exe` with
`VULTRA_FRAME_SEQUENCE_TEST_DIR=%TEMP%\vultra-20mtd-seq` (exit 0, 163/0); and
independent read-only CLI runs of the pinned `build\bin\vultra_bench.exe`
`--translation-frame-sequence` on a copy of the two-draw fixture under
`%TEMP%\opencode\t140-r3`. The CLI runs covered no events, the review's exact
missing-`rtv_id` clear, negative and leading-plus `at_draw`, trailing color
components, whitespace-separated trailing tokens, a trailing empty color comma,
overflow in `at_draw`/`rtv_id`/`dst_id`, a matching and a non-matching clear, and
a missing-`rtv_id` clear outside the replay window. No source, test, or tracked
documentation file was modified; this review file is the only new tracked file.

## Verdict: accept

The r2 required fix is implemented and independently reproduced: a clear event
without `rtv_id` is now marked malformed and rejected with `unsupported-event`
before window filtering, with both a regression case and a CLI case. The parser
hardening (`std::from_chars`, signed/overflow rejection, trailing color
rejection) is real, the 163-test suite executed 163/0 on the pinned binary, and I
re-ran that binary myself with 163/0. The evidence hashes are internally
consistent, the prior 160/0 and blocked outputs are retained, the JSON caveat and
`LoadClearEvents` references are fixed, and the live 806-810 provenance is
clarified. I found no new High or Medium finding. The remaining items are Low
documentation/coverage/hardening follow-ups, not blockers.

## Answers to the verification questions

1. **M1 residual is fixed.** `LoadFrameEvents` tracks `saw_rtv` per line
   (`src/translate/frame_sequence.cpp:162`), sets it when the `rtv_id` token is
   present (`:188-192`), and marks a clear malformed when `!saw_rtv`
   (`:239-241`). The malformed scan in `RunCapturedFrameSequence`
   (`:324-331`) runs before the `at_draw` window loop (`:333-334`), so a clear
   without `rtv_id` fails with `unsupported-event` / `malformed frame event
   line` regardless of whether it is in the window. The regression case is in
   `frame_sequence_rejects_malformed_events`
   (`tests/vultra_tests.cpp:7771-7772`), and the CLI case is
   `[clear-missing-rtv-id]` in `cli-guard-output.txt:3`. My CLI run of
   `at_draw=2 event=clear color=1.000000,0.000000,0.000000,1.000000` returned
   exit 3, `outcome=unsupported-event`, `error=malformed frame event line`,
   `applied=0`, `skipped=0`. An out-of-window variant (`at_draw=99`) also
   returned `unsupported-event`, proving the rejection precedes window filtering.
2. **`ParseEventU32` is strict.** It uses `std::from_chars` over the whole token
   and rejects any error or leftover character
   (`src/translate/frame_sequence.cpp:121-132`). Negative (`-1`) and leading-plus
   (`+1`) values are rejected; values above `UINT32_MAX` return
   `result_out_of_range` and are rejected; whitespace inside the value is not
   possible because the line is tokenized on whitespace, and `at_draw= 2` /
   `rtv_id= 1` leave an empty value and are rejected. The malformed table covers
   `at_draw=-1` (`tests/vultra_tests.cpp:7773-7774`); I also confirmed overflow
   in `at_draw`, `rtv_id` and `dst_id` through the CLI, all
   `unsupported-event / malformed frame event line`. The color reader rejects a
   nonempty fifth comma-separated component
   (`color=1.0,0.0,0.0,1.0,0.5`; test at `:7775-7776`, CLI `[color-trailing]`)
   and rejects fewer than four components. See L1 for one residual strictness
   nuance.
3. **The 163-test evidence is real and reproducible.** `tests-output.txt`
   contains 163 `[ PASS ]` lines and ends with `163 test(s), 0 failure(s)`; it
   includes the new missing-`rtv_id`, negative `at_draw`, trailing color and
   missing-`at_draw` malformed lines (`:173-191`). The prior 160/0 output is
   retained as `tests-output-prefix-160.txt` (160 PASS lines, 160/0), and the
   blocked attempt is retained as `tests-output-blocked.txt`. The hashes in
   `verification.txt` and `run-summary.json` match the committed files, and both
   `vultra_tests.exe` (`4FAAFC9C...`) and `vultra_bench.exe` (`65E48309...`)
   are pinned and match the current binaries. I ran the pinned test binary with
   the documented environment variable and got exit 0, 163/0; my output was
   line-for-line identical to `tests-output.txt` (207 lines). The build string
   `2026-12-10T22:22:39Z 23434c34c2e8-dirty` is honest about being a dirty build
   at `23434c3`; the bench JSON from the same build embeds that exact string.
4. **The caveat and stale names are fixed.** The code caveat now says
   "read-only copies/resolves are left to the per-draw capture"
   (`src/translate/frame_sequence.cpp:594-597`), and the live
   `sequence-report.json` carries the same wording. The old `LoadClearEvents`
   name is gone from `KNOWN_ISSUES.md` (K-065 now says `LoadFrameEvents`) and
   from the T-138 `run-summary.json`; the only remaining occurrences are
   historical review documents. The live README now says the earlier
   `at_draw=808` clear came from the separate 0-2 process-wide log and did not
   reproduce, and that the live capture's copy events mean it does not isolate
   the unconditional resource-ID branch (the mixed-ID CLI fixture does). See L5
   for a minor README build-line ambiguity.
5. **No new High/Medium finding.** (a) Requiring `rtv_id` on clears does not
   break genuine old logs: the first clear-event writer commit (`af49735`)
   already emitted `rtv_id=...` in the clear line
   (`src/translate/device_wrapper.hpp:2977-2982`), and every committed
   `event=clear` line (T-138 excerpt/verification/tests, T-139/T-140 tests)
   includes it. A pre-`af49735` build recorded no clear events at all, so there
   is no writer-produced clear line without `rtv_id`. (b) `from_chars` rejects a
   leading `+`, a leading `-`, and leading whitespace; whitespace after `=` is
   rejected by tokenization. (c) The malformed scan is deliberately global: a
   malformed line outside the window or for an unrelated process-wide event
   still fails the sequence (my `at_draw=99` missing-`rtv_id` case). That was
   already the r2-accepted fail-closed policy; the new clear requirement widens
   the set of lines that trigger it, but only for corrupt/manual/legacy-shaped
   lines. It remains a Low availability trade-off, not a compatibility break.
6. **Low follow-ups remain as expected.** There is still no dedicated
   manifest-order test; the fixture is still one title/adapter; the suite has no
   explicit `ParseEventU32` overflow regression (the code and CLI handle it); and
   a whitespace-separated trailing token or a trailing empty color comma is
   still accepted (L1). The T-140 README and run-summary disclose the
   manifest-order and one-title/adapter limits.

## Findings

### High

None.

### Medium

None.

### Low (optional follow-ups; no required fixes)

#### L1 (Low - parser hardening) a trailing empty color component or a whitespace-separated trailing token is still accepted

The r2 case `color=1.0,0.0,0.0,1.0,garbage` is now rejected, and a nonempty
fifth component is rejected. However, the line parser still ignores tokens
without `=`, and the color reader treats a trailing comma as whitespace. My CLI
runs of:

```text
at_draw=2 event=clear rtv_id=1 color=1.000000,0.000000,0.000000,1.000000,
at_draw=2 event=clear rtv_id=1 color=1.000000,0.000000,0.000000,1.000000 garbage
```

both applied the clear (`applied=1`; the run then failed on the expected pixel
mismatch, not on parsing). These are not reachable from the normal writer format
(`%u` and `%.6f` with no trailing comma or keyless token), so this is Low
hardening only. The T-140 README's "exactly four color components" wording is
accurate for the color value but does not cover an ignored keyless token on the
same line.

#### L2 (Low - documentation consistency) several status docs still say "read-only copies" rather than "copies/resolves"

The code and live `sequence-report.json` caveat are fixed, but `TASKS.md:155`,
`PROJECT_STATE.md:97`, `BENCHMARKS.md:3435`, `COMPATIBILITY.md:49`,
`KNOWN_ISSUES.md:1014`, `CHANGELOG.md:1805` and the T-138
`README.md:88` still describe only read-only copies. The guard also ignores
read-only resolves. This is wording, not a behavioral error; the T-140 README
uses the correct phrase.

#### L3 (Low - coverage) manifest-order test and overflow regression are absent; one title/adapter fixture

There is still no dedicated regression for the manifest order/count guard
(`src/translate/frame_sequence.cpp:289-300`); the T-140 README discloses that the
validator normally rejects such captures first. The malformed table has negative
`at_draw` but no `4294967296` overflow case; the code and CLI handle it. The
fixture remains one title (20MTD) and one adapter, disclosed in the T-140
run-summary and README.

#### L4 (Low - evidence labeling) dirty build provenance and a confusing summary key

The 163/0 run was linked from a dirty `23434c3` tree; the run-summary and
verification disclose this honestly, and I reproduced 163/0 with the pinned
binary, but the exact dirty source state is not recorded as a diff. Separately,
`run-summary.json` has `executed.last_full_suite` pointing at the 160/0 output
while `hashes.last_full_suite_output_sha256` is the 163/0 output hash; the labels
invite a misread even though both values are correct. This is Low evidence
clarity.

#### L5 (Low - live assessment clarity) the README's "What was run" build line is the sequence-report build, not the capture build

`docs/benchmarks/2026-12-10-live-806-810-assessment/README.md:21` lists build
`2026-12-10T22:22:39Z 23434c34c2e8-dirty` under "What was run" alongside the
capture environment variables. `verification.txt` correctly distinguishes
`Capture: 2026-12-10T21:55:00Z ccc009fb636c-dirty` from
`Sequence run: 2026-12-10T22:22:39Z 23434c34c2e8-dirty`, and
`run-summary.json:21` says the capture ran on the `ccc009f-dirty` build. The
README's `at_draw=808` provenance and its "does not isolate the unconditional
branch" wording are fixed; only the build line could be labeled "sequence report
build" to avoid implying the capture itself ran on 22:22:39. `KNOWN_ISSUES.md`
K-067 (`:1004-1006`) also summarizes the earlier clear as "did not reproduce
because draw ordinals shift" without the separate-0-2-log detail now in the
assessment.

## Verified-correct points

1. **The r2 M1 residual is closed.** `saw_rtv` is tracked, a clear without
   `rtv_id` is malformed, and the malformed scan precedes the window filter
   (`src/translate/frame_sequence.cpp:162`, `:188-192`, `:239-241`, `:324-331`,
   `:333-334`). The test case and CLI case exist and reproduce.
2. **The parser is genuinely strict for the normal event grammar.**
   `std::from_chars` rejects `-1`, `+1`, overflow, empty values and trailing
   characters. The color reader rejects nonempty trailing components and fewer
   than four components. The malformed table covers truncated color, missing
   `rtv_id`, negative `at_draw`, nonempty trailing color, missing `at_draw`,
   missing `event=`, unknown event, nonnumeric `at_draw`, missing copy
   `src_id`, and nonnumeric `dst_id`.
3. **The malformed rejection is fail-closed and ordered correctly.** Unknown
   events are rejected in-window as `unsupported-event`; malformed lines are
   rejected before any window filtering, so an out-of-window malformed line
   cannot be silently ignored.
4. **Genuine old captures are not broken by the `rtv_id` requirement.** The
   writer has emitted `rtv_id` on every clear line since clear events were
   introduced (`src/translate/device_wrapper.hpp:2977-2982`); the T-138 live
   excerpt, T-138 test output, and T-139/T-140 fixtures all carry it. A capture
   with no clear events (or no `rtv_resource_id`, when no copy/resolve needs it)
   still replays; my no-events run returned exit 0,
   `frame-sequence-replayed`, `final_match=true`.
5. **The 163-test suite executed and is reproducible.** `tests-output.txt` has
   163 PASS lines and 163/0; the prior 160/0 output and blocked attempt are
   retained; the test/bench binary hashes are pinned and match. My independent
   run of the pinned test binary returned 163/0 with line-identical output.
6. **The evidence hashes are internally consistent.** All five T-140 file
   hashes and both binary hashes match `verification.txt`/`run-summary.json`;
   all live 806-810 file hashes match its `verification.txt`. The live
   `sequence-report.json` and `sequence-output.txt` hashes match the regenerated
   report.
7. **The JSON caveat and stale function name are fixed in the places the r2
   review named.** The code caveat says "copies/resolves"
   (`src/translate/frame_sequence.cpp:594-597`), the live report carries the same,
   and `KNOWN_ISSUES.md`/T-138 evidence use `LoadFrameEvents`.
8. **The live 806-810 assessment is honest about its scope.** It is a capture
   plus fail-closed assessment, not a successful replay; the validator accepted
   a two-resource capture; the resource-ID guard rejected it with
   `draw manifests disagree on rtv_resource_id`; no in-window clear reproduced;
   the 48 in-range events are copies; no replay was attempted. The README now
   says the earlier `at_draw=808` clear came from the separate 0-2 log and that
   the live capture does not isolate the unconditional branch.
9. **The status docs disclose the executed 163/0 run.** `PROJECT_STATE.md`,
   `TASKS.md`, `BENCHMARKS.md`, `COMPATIBILITY.md`, `KNOWN_ISSUES.md`,
   `CHANGELOG.md` and `GOAL_STATUS.md` all say the review-fix build executed
   163/0 and that an earlier build was intermittently SAC-blocked; none claims
   the 163 tests are still unexecuted. Historical review documents are the only
   places that still describe the pre-fix blocked state, which is appropriate.

## Evidence assessment

- `tests-output.txt` (`DA1D537D...`) is the 163-test run. It contains 163 PASS
  lines, the new malformed cases at `:173-191`, and `163 test(s), 0 failure(s)`
  at `:207`. My independent run of the pinned binary produced the same 207 lines
  and the same 163/0 result; the byte hash differed only because my PowerShell
  capture was UTF-16, not because of content.
- `tests-output-prefix-160.txt` (`F2F94BDE...`) is the retained 160/0 run, with
  160 PASS lines and no mixed-ID/malformed/MSAA tests. This is the same content
  the r2 review saw as the old `tests-output.txt`.
- `tests-output-blocked.txt` (`428B7961...`) is the retained Device Guard
  attempt; it matches the earlier block message. The current pinned test binary
  is no longer blocked, which I confirmed by running it.
- `cli-guard-output.txt` (`E905673F...`) lists the new
  `[clear-missing-rtv-id]`, `[negative-at-draw]` and `[color-trailing]` cases
  with exit 3/`unsupported-event`, plus the previously reviewed cases. My
  independent CLI runs on a fixture copy reproduced every listed outcome,
  including `[nonmatching-clear]` success with `skipped=1` and
  `[mixed-resource-ids]` unsupported-capture.
- `verification.txt` pins the test binary (`4FAAFC9C...`) and bench binary
  (`65E48309...`), both matching the current files. The bench JSON from the same
  build embeds `Vultra 0.1.0 (Release, build 2026-12-10T22:22:39Z
  23434c34c2e8-dirty)`, tying the CLI evidence to the reported build. The test
  binary itself does not print a build banner, so the build string for the
  163/0 run rests on the same-build bench string, the pinned hashes and the
  line-identical reproduction.
- The live 806-810 `verification.txt` hashes all match the committed files,
  including the regenerated `sequence-report.json` (`3551C6D4...`) and
  `sequence-output.txt` (`081CD486...`). The report's caveat now says
  "copies/resolves"; its `draws` array is empty and its outcome is
  `unsupported-capture`, consistent with the README's no-replay statement.
- The full 3,207-line live event log and the ~260 MB draw binaries remain
  uncommitted and are disclosed. The live capture was not rerun for this review.

## Review limits

- I did not rebuild. I reviewed `813bf75` statically and ran the pinned
  `build\bin\vultra_tests.exe` and `build\bin\vultra_bench.exe`. The 163/0
  binary was linked from a dirty `23434c3` tree; the commit `813bf75` was made
  about two minutes later. The run-summary discloses the dirty build, and the
  observed test output matches the committed test cases, but I cannot
  reconstruct the exact dirty tree bytes.
- I did not rerun the 160/0 binary; it has been overwritten by the 163-test
  build. I verified the retained 160/0 output's hash, 160 PASS lines and ending.
- I did not rerun the live 20MTD 806-810 capture. The live assessment review is
  static against the committed excerpt, manifests, reports and verification
  files; the full event log and draw binaries are unavailable.
- The CLI runs used a copy of the synthetic two-draw fixture on this machine and
  adapter; they are not live game runs. The success-path replay uses the same
  accepted T-137/T-139 Vulkan paths, not a new capture.
- I did not mutate source or tests to prove the guards fail without the fixes.
  The M1 verification rests on the current branch conditions, the committed
  regression test and independent CLI runs.
- The working tree was clean before this review; this review file is the only
  new tracked file.

## Required fixes

None. The r2 required fix (clear without `rtv_id` fails closed before window
filtering, with regression/CLI evidence and refreshed 163-test evidence) is
verified. The Low findings above are optional hardening, documentation
consistency, coverage and provenance-clarity follow-ups.
