# Independent review - T-142 resource-aware frame validation

Reviewer: Agent 10 (independent review)
Date: 2026-12-10
Scope: commit `b0bb3d1` (`Group frame validation by stable render-target
resource`; `src/translate/frame_capture.cpp`, `tests/vultra_tests.cpp`), commit
`57d96d5` (`Record T-142 resource-aware validation evidence`; live 806-810
assessment and status docs), the current frame-capture/sequence code and tests,
and the T-140 r3 review (`docs/reviews/2026-12-10-agent-10-t140-frame-sequence-guards-r3.md`),
K-063/K-068.

Method: static review of both commits and the current
`ValidateCapturedFrame`/`RunCapturedFrameSequence` paths; SHA-256 verification of
all 15 files listed in the live `verification.txt`; independent JSON parsing of
`frame-report.json`, `sequence-report.json` and `run-summary.json`; an
independent full run of `build\bin\vultra_tests.exe` with
`VULTRA_FRAME_SEQUENCE_TEST_DIR=%TEMP%\vultra-20mtd-seq` (164/0, exit 0); and
read-only CLI runs of the pinned `build\bin\vultra_bench.exe`
`--translation-frame-validate` / `--translation-frame-sequence` on five
synthetic fixture copies under `%TEMP%\opencode\t142-review`. The fixtures
covered distinct `rtv_id` values alongside resource IDs, mixed ID coverage,
same-resource grouping, no IDs at all, and two draws alternating resources. I
did not rebuild and did not rerun the live game capture. No source, test, or
tracked documentation file was modified; this review file is the only new
tracked file.

## Verdict: accept with required fixes

The code change is correct and independently reproduced: `ValidateCapturedFrame`
keys target groups by `rtv_resource_id` when it is nonzero, falls back to
format/extent/samples only when it is absent, and the per-group chain counts are
right for the live 32/29/32/29/32 capture (2 groups, 3 chained pairs). The
sequence's one-group preflight rejects that capture before replay, and the new
test fails under the old shape-only grouping. The 164-test suite executed
164/0, and both current binaries embed the reported
`2026-12-10T22:33:19Z ddc25f18b1bf-dirty` build string.

One Medium evidence-integrity finding must be fixed before the evidence is
accepted: the T-142 evidence README still records the pre-T-142 one-group/4-pair
validator result, and `run-environment.txt` also records that result plus the old
"draw manifests disagree" sequence error, contradicting the regenerated reports
in the same directory. No source or test change is required. The remaining
findings are Low coverage/documentation follow-ups.

## Answers to the verification questions

1. **The grouping key is correct.** The key is
   `res:<rtv_resource_id>|<format>|<w>|<h>|<samples>` for a nonzero ID and
   `shape:<format>|<w>|<h>|<samples>` otherwise
   (`src/translate/frame_capture.cpp:232-242`). The prefixes prevent a resource
   key from colliding with a shape key, and the shape fields remain part of the
   resource key, which is conservative: if a resource's captured metadata
   changes mid-range, it becomes a second group and the sequence rejects rather
   than silently chaining mismatched views. Shape-only fallback is required for
   older captures: the T-136 manifests carry neither `rtv_id` nor
   `rtv_resource_id`, and the T-137 fixture has no `rtv_resource_id` (the
   opt-in test adds `rtv_id` only at runtime). Treating mixed ID coverage as an error would be
   defensible, but the current split is safe for the replay gate: an ID draw and
   a no-ID draw can never share a key (the prefixes differ), so a mixed capture
   reports at least two groups and the sequence rejects it at the one-group
   preflight. K-068 and the JSON caveat disclose this. My mixed-coverage fixture
   (resources 32, no ID, 32, same shape and pixels) returned
   `valid=true`, `target_groups=2`, `chained_pairs=1`; the sequence then returned
   `unsupported-capture` / one-group. See L2 for the missing regression test and
   the silent malformed-ID fallback.

2. **The per-resource chain check is correct for this validator.** Each key
   keeps its own `last_after`, and a draw is compared with the previous draw in
   the same group (`frame_capture.cpp:243-253`). For 32/29/32, the 32 group
   compares draw 2 (806) to draw 4 (808); draw 3 on resource 29 is the first
   draw in its own group and contributes no pair. That is the right semantics
   for capture coverage: a global adjacent check would mix independent targets
   and could produce false mismatches (or false matches when two resources hold
   identical pixels, as in the live capture). The validator can still return
   `valid=true` for a multi-target capture; that is consistent with its
   documented "capture coverage, not a Vulkan replay" scope
   (`src/include/vultra/translate/frame_capture.hpp:30-33`), and the sequence is
   the single-chain gate (`frame_sequence.cpp:275-282`). A legitimate frame with
   only one draw per target has no chained pair and is invalid, but such a frame
   is not a replayable single-target chain. Writes to a target between its draws
   (clear/copy) still fail the chain check, which is fail-closed; that
   pre-existing T-139 limitation is outside this change and is noted in the
   review limits.

3. **The new test proves "not shape" and "per-group chain", but not
   "specifically `rtv_resource_id`".** Under shape-only grouping the fixture
   would report `target_groups=1`, `chained_pairs=2`; the test expects
   `2`/`1`, so it fails against the old implementation. A resource grouping
   that still compared each draw to its immediately preceding ordinal would
   report 2 chained pairs, so the `chained_pairs=1` assertion also proves the
   chain is per group. The perturbation (draw 4 before `0x22` versus draw 2
   after `0x11`) yields one mismatch and invalid, as expected. However, the test
   sets `rtv_id` equal to `rtv_resource_id` (32/29/32), so an implementation
   that used `rtv_id` for grouping would pass every assertion; the JSON check
   only proves the caveat text contains "stable rtv_resource_id". I confirmed
   the current code uses the resource ID with an independent fixture whose
   `rtv_id` values are 10/11/12 and resource IDs 32/29/32: it returned 2
   groups/1 chain/valid, whereas `rtv_id` grouping would have produced 3
   groups/0 chains and an invalid capture. The live capture cannot distinguish
   the fields either, because its `rtv_id` pattern (2/1/2/1/2) happens to
   alternate like its resource IDs (32/29/32/29/32). See L1.

4. **Old captures without `rtv_resource_id` are unchanged.** The T-136 manifests
   have neither field, so every draw uses the shape key; group count and chain
   counts are identical to the old code. The T-137 opt-in fixture has no
   `rtv_resource_id` (the test adds `rtv_id` at runtime), so it also uses the
   shape key; I ran the opt-in replay test and it passed
   (`frame-sequence-replayed`, 2 draws, final match). The existing
   `frame_capture_validation_checks_rtv_chain` test has no IDs and still passes
   (1 group, 1 chained pair). The T-138 capture manifests and the T-139/T-140
   test fixtures supply `rtv_resource_id=14`, which produces one resource group
   and the same counts. The 164/0 run includes all of these. Historical
   frame-report JSON files retain the old caveat text; those are dated evidence
   and should not be rewritten.

5. **The live reports are internally correct but two evidence files are stale.**
   `frame-report.json` reports `valid=true`, `target_groups=2`,
   `chained_pairs=3`, `chain_mismatches=0`; recomputing from the committed
   manifests gives resource 32 at 806/808/810 (2 pairs) and resource 29 at
   807/809 (1 pair), total 3, and all five reported before/after checksums are
   equal. `sequence-report.json` reports `target_groups=2`, `chained_pairs=3`
   and the one-group preflight error, consistent with the code. All 15 SHA-256
   entries in `verification.txt` match the committed files, and the three JSON
   files parse. The capture-vs-report build distinction is clear in the README,
   `run-summary.json` and `verification.txt` (capture `ccc009f-dirty`; reports
   `ddc25f1-dirty`), and both current test/bench binaries embed
   `2026-12-10T22:33:19Z ddc25f18b1bf-dirty`. However,
   `README.md:29-30` still says the validator accepts the capture as "one target
   group with 4 chained pairs", and `run-environment.txt:33-41` still records
   `target_groups=1`, `chained_pairs=4` and the old
   `draw manifests disagree on rtv_resource_id` sequence error. These directly
   contradict the regenerated reports and the README paragraph a few lines
   below. Because `verification.txt` hashes those files, the directory is
   hash-consistent but semantically inconsistent. This is M1. The 164/0 run is
   not committed as a test output or pinned binary hash (L6); I reproduced it
   independently.

6. **No new High finding, and the only new Medium is M1.** The grouping,
   fallback and per-group chain logic are correct; `valid=true` with two groups
   is intended capture-coverage semantics and the sequence gates replay on
   `target_groups == 1`. Mixed ID coverage is fail-closed for the sequence. The
   sequence's resource-ID loop (`frame_sequence.cpp:301-321`) is now unreachable
   for any input that passes the one-group preflight: `target_groups == 1`
   implies all draws share either one resource key or one shape key, so the IDs
   cannot disagree and cannot be partially present. Keeping the loop as an
   independent invariant check is defensible, but the "defense-in-depth" claim
   in the README/run-summary is true only against a bug in grouping, not against
   an input class; the test named `frame_sequence_rejects_mixed_resource_ids`
   now fails in `ValidateCapturedFrame` and no longer exercises the loop. Keep
   it or remove it, but update the wording/test name accordingly (L3). The
   `target_groups` field still means "number of distinct target keys", not
   "number of replayable chains"; callers must check it, and the caveat no
   longer says so explicitly (L4).

7. **Low follow-ups remain.** Add a mixed-ID coverage regression; make the new
   test distinguish `rtv_id` from `rtv_resource_id`; add a direct test for the
   sequence resource guard or remove it; state that `valid` does not imply one
   target group; update the `frame_capture.hpp` comment; pin the 164/0 output;
   update the stale current-state rows (`PROJECT_STATE.md:98`, K-067,
   `COMPATIBILITY.md:50`); note the pointer-keyed ID alias limitation in K-068;
   and retain the one-live-capture/one-adapter caveat. The "same resource ID and
   shape still group" case is already covered by the new test: draws 2 and 4
   share resource 32 and the same shape, and the single chained pair proves they
   joined. The uncovered field case is a resource ID that differs from `rtv_id`.

## Findings

### High

None.

### Medium

#### M1 (Required) the T-142 evidence directory records two different outcomes

`docs/benchmarks/2026-12-10-live-806-810-assessment/README.md:29-30` still says:

```text
The frame validator accepts the capture as one target group with 4 chained
pairs, but the manifests show two different render-target resources:
```

The next paragraph correctly says the resource-aware validator reports two
groups and 3 chained pairs, and `frame-report.json` / `run-summary.json` /
`verification.txt` agree with the new behavior. The lead sentence was left
unchanged from the T-141 text and now contradicts the same README.

`run-environment.txt:29-41` is worse: its Validation block records
`target_groups=1`, `chained_pairs=4`, and its Sequence block records
`error=draw manifests disagree on rtv_resource_id`. Those are the pre-T-142
results. The file was not updated by `57d96d5`; its timestamp predates T-142,
and `verification.txt:47` hashes it as-is, so a reader cannot tell from the hash
that the content is stale.

Required fix: either label these blocks explicitly as the pre-T-142/T-141
results retained for provenance, or update them to the regenerated T-142
results; add the validator/sequence build (`ddc25f1-dirty`) to the
`run-environment.txt` build lines; and recompute the `README.md` and
`run-environment.txt` SHA-256 entries in `verification.txt`. The
`frame-report.json`, `sequence-report.json`, `validate-output.txt` and
`sequence-output.txt` contents do not need to be regenerated. No source or test
change is required.

### Low (optional follow-ups; no required fixes)

#### L1 (Low - test coverage) the new test cannot distinguish `rtv_resource_id` from `rtv_id`

`tests/vultra_tests.cpp:7461-7462` sets both `rtv_id` and `rtv_resource_id` to
the same values (32/29/32). A regression that grouped by `rtv_id` would still
produce two groups and one chain and would pass the test. The live capture also
cannot distinguish them because its `rtv_id` pattern is 2/1/2/1/2 while its
resource IDs are 32/29/32/29/32. Recommendation: set `rtv_id` to unrelated
values (for example 10/11/12) or omit it from the fixture, so the test pins the
documented stable resource identity. My independent fixture with `rtv_id`
10/11/12 and resource IDs 32/29/32 returned 2 groups/1 chain/valid; the current
code is correct, but the committed test would not catch a field swap.

#### L2 (Low - coverage) no mixed-ID coverage test; malformed IDs fall back silently

There is no test where some draws carry `rtv_resource_id` and others do not.
K-068 describes the split behavior, and my mixed fixture confirmed it
(`valid=true`, 2 groups, 1 chain; sequence one-group rejection), but a
regression test would pin it. There is also no hermetic sequence test that a
validator-valid two-group resource-ID capture (the new grouping fixture) is
rejected by the one-group preflight; the live capture is the only coverage of
that path, while the existing multi-target sequence test uses differing shapes
rather than resource IDs. Separately, `ParseU32` returns false for a present
but malformed numeric value, leaving the field at 0; a corrupt
`rtv_resource_id=garbage` therefore silently falls back to shape grouping
instead of failing, and `strtoul` truncates out-of-range values rather than
rejecting them. If the field is meant to be trusted when present, use a strict
parse; otherwise document that malformed/out-of-range equals absent.

#### L3 (Low - dead guard/evidence wording) the sequence resource-ID loop is unreachable after the preflight

`frame_sequence.cpp:301-321` cannot fire for any capture that passes
`target_groups == 1`: a single key means all draws have the same nonzero
resource ID or all have none, so neither "disagree" nor "only some carry" is
reachable. The old mixed-ID test was changed to expect the validator's
`frame capture is invalid: no consecutive draws chain on the same target`
(`tests/vultra_tests.cpp:7810-7814`), so the loop's own error strings are no
longer exercised. Keeping the loop as a redundant invariant is acceptable, but
the README/run-summary "defense-in-depth" wording should say what it defends
against, and the test name/comment should no longer imply it tests the sequence
guard. Alternatively, move the loop above the one-group preflight if the
specific errors are desired, and test it directly.

#### L4 (Low - semantics/documentation) `valid=true` with `target_groups=2` is not explained in the caveat

The frame validator intentionally accepts a multi-target capture as long as each
group chains (`frame-report.json:93`), and the CLI exits 0 for the live capture.
The sequence rejects it, so replay is safe. The old caveat warned that the chain
check was "necessary but not sufficient proof of a single target"; the new
caveat only describes resource/shape grouping and mixed-ID splits. Recommend
stating that `valid` does not imply a single replayable target and that callers
must require `target_groups == 1` for sequence replay.

#### L5 (Low - code comment) the header still describes adjacent-ordinal chaining

`src/include/vultra/translate/frame_capture.hpp:30-33` says "consecutive draws
on the same target chain (draw N's rtv_after equals draw N+1's
rtv_before)". With resource grouping, draw N+1 may be on another target; the
check compares the next draw in the same group. Update the comment to avoid
implying adjacent ordinals.

#### L6 (Low - evidence completeness) the 164/0 run is not pinned

The T-142 commit records "164 tests, 0 failures" in five status documents
(TASKS, PROJECT_STATE, BENCHMARKS, CHANGELOG, COMPATIBILITY) but adds no
`tests-output.txt` and no binary hashes to the evidence directory, unlike the
T-140 evidence. I reproduced 164/0 with the current binary (164 PASS, 0 FAIL),
and both binaries embed the same `ddc25f1-dirty` build string as the reports, so
the claim is true. Pinning the output and hashes would make it reproducible
without relying on the current `build\bin` state.

#### L7 (Low - documentation consistency) current-state rows still describe the pre-T-142 behavior

`PROJECT_STATE.md:98` (T-141 row) and K-067 (`KNOWN_ISSUES.md:1008-1011`) still
say the validator accepts the live capture as one target group; `COMPATIBILITY.md:50`
says the same. K-063 (`KNOWN_ISSUES.md:971-985`) still says the validator groups
only by format/extent/samples and conflates same-shape targets; that remains
true for the T-136 capture and for any capture without stable IDs, but it
should be qualified now that the live T-141 capture with `rtv_resource_id` is
split into two groups. TASKS T-141 is a historical task entry and is acceptable,
but the current-state tables should mark those rows "pre-T-142" or update them
to the two-group behavior so they do not contradict the new T-142 rows.

#### L8 (Low - scope/limits) one live capture/adapter; pointer-keyed IDs can alias

The live assessment is one title, one range, one adapter; the ~260 MB pixel
binaries and full 3,207-line event log are not committed, so the live
`valid=true` chain cannot be rerun from the repository. This is disclosed in
the README/run-summary. Separately, `ResourceId` is keyed by raw pointer and
never removes released resources, so a resource allocated at a reused address
can inherit an old ID (the T-140 guard README already notes pointer-keyed
aliasing). T-142 now relies on that ID for target grouping; K-068 should repeat
the alias limitation. Not a new defect in this change, but relevant to the
strength of the grouping claim.

## Verified-correct points

1. **The grouping key matches the intended design.** Resource ID takes precedence
   when nonzero; shape fields are retained; the prefix keeps resource and shape
   keys distinct (`frame_capture.cpp:232-242`). My `rtv_id`-distinct fixture
   confirmed grouping follows `rtv_resource_id`, not `rtv_id`, and not shape.
2. **The live counts are correct.** 806/808/810 on resource 32 give two pairs;
   807/809 on resource 29 give one; total 3 chained pairs, 2 groups, 0
   mismatches; all five before/after checksums are the same in the report, so
   the pairs chain and the checker's result is internally consistent.
3. **The sequence fails closed on multi-group captures.** The one-group
   preflight (`frame_sequence.cpp:275-282`) rejects the live capture and my
   mixed/alternating fixtures before any replay; the sequence report's
   `target_groups=2`, empty `draws`, and `unsupported-capture` outcome are
   consistent with that path.
4. **The new test is discriminating against the old implementation.** With
   shape-only grouping the same fixture yields 1 group and 2 chained pairs;
   the test requires 2/1. The perturbation produces one mismatch and invalid,
   and the test's expected error text matches the code's `draw chain mismatch`.
5. **Old/no-ID behavior is preserved.** The T-136/T-137 fixtures use shape
   grouping; the opt-in two-draw replay test passed in my run
   (`frame-sequence-replayed`, final match); the existing
   `frame_capture_validation_checks_rtv_chain` test passed; the T-138/T-139
   fixtures with `rtv_resource_id=14` still form one group.
6. **The 164/0 claim is real and tied to the reported build.** My run produced
   164 PASS / 0 FAIL with exit 0. `vultra_tests.exe` SHA-256
   `5E18134425942FAE59C858739D1025B68B07F4FF7CF9904FF0E1A68676F20479` and
   `vultra_bench.exe` SHA-256
   `2E67FE4D486197A37EF31850DAC05F6401EECA3593D234368162A181EC711CE0` both
   embed `2026-12-10T22:33:19Z ddc25f18b1bf-dirty`; the new
   `frame_capture_groups_by_resource_id` and
   `frame_capture_validation_checks_rtv_chain` tests both show PASS.
7. **The regenerated live reports are correct.** `frame-report.json` and
   `sequence-report.json` match the committed manifests and the current code;
   `run-summary.json` repeats the same counts and error; the three JSON files
   parse. The capture/report build distinction is honest in the README,
   verification and run-summary.
8. **The T-142 status entries accurately describe the change.** BENCHMARKS,
   CHANGELOG, TASKS, PROJECT_STATE's new T-142 row, COMPATIBILITY's new T-142
   row and GOAL_STATUS say two groups/3 pairs and the sequence preflight; the
   CHANGELOG correctly says the validator *originally* accepted one group.
   Only the older T-141 rows and the evidence files listed in M1 are stale.

## Evidence assessment

- **Hashes:** all 15 SHA-256 entries in
  `docs/benchmarks/2026-12-10-live-806-810-assessment/verification.txt:33-48`
  match the committed files (README, frame.txt, event excerpt, frame/sequence
  reports and outputs, shader manifest, five draw manifests, run-environment,
  run-summary). The directory is hash-consistent.
- **Frame report:** `valid=true`, `draw_count=5`, `target_groups=2`,
  `chained_pairs=3`, `chain_mismatches=0`; the `draws` array lists resources
  32/29/32/29/32 with identical before/after checksums; the caveat names
  `rtv_resource_id` and the shape fallback.
- **Sequence report:** `success=false`, `outcome=unsupported-capture`,
  `target_groups=2`, `chained_pairs=3`, `draws=[]`, and the one-group preflight
  error; `applied_clears=0`, `skipped_clears=0`, `unhandled_events=0`, which is
  what the code does before touching events or Vulkan.
- **Builds:** capture `2026-12-10T21:55:00Z ccc009fb636c-dirty`; validator/
  sequence reports `2026-12-10T22:33:19Z ddc25f18b1bf-dirty`; the current
  test and bench binaries embed the latter. The reports' timestamps
  (22:33:52Z) and the validator/sequence log timestamps (16:33:51/52 local) are
  consistent.
- **Stale artifacts:** `README.md:29-30` and `run-environment.txt:33-41` record
  the pre-T-142 one-group/4-pair result and the old "disagree" error. This is
  the only required fix (M1); the authoritative reports are correct.
- **Test output:** the full suite passed 164/0 in my run; the output includes
  `frame_capture_groups_by_resource_id`, the existing chain test, the opt-in
  replay test, and the mixed-resource test with the new validator error.
- **Not committed:** the live pixel binaries (~260 MB) and the full 3,207-line
  event log. The committed excerpt has 48 in-range copy events and no
  clear/resolve; no copy writes resource 29 or 32, so the preflight, not an
  event guard, is what rejects the live capture.

## Review limits

- I did not rebuild. I reviewed `b0bb3d1` statically and ran the pinned
  `build\bin\vultra_tests.exe` and `build\bin\vultra_bench.exe`. Both embed the
  reported `ddc25f1-dirty` build string, but I cannot reconstruct the exact
  dirty tree bytes; the commit was made about two minutes after the binary
  timestamps.
- I did not rerun the live 20MTD 806-810 capture or the validator on its
  uncommitted pixel binaries. The live evidence review is static against the
  committed manifests, reports, outputs and verification hashes.
- The fixture CLI runs used synthetic 4x4 captures on this machine, not a live
  game run. They prove the grouping/count/error behavior, not replay correctness
  for the live capture (which has unsupported shader pairs anyway).
- I did not mutate source or tests to prove the sequence guard is unreachable;
  the proof is static (one group implies one key) and supported by the mixed
  fixture rejecting at the preflight.
- I did not re-review the pre-existing T-139 interaction where a real
  between-draw clear on the same resource would fail the validator's chain check
  before the sequence can apply it; that predates T-142 and is not changed by
  this commit.
- The working tree was clean before this review; this review file is the only
  new tracked file.

## Required fixes

1. **M1:** resolve the contradictory pre-T-142 results in the live assessment.
   Either label `README.md:29-30` and `run-environment.txt:29-41` explicitly as
   the retained T-141/pre-T-142 results (with the capture build) and point to
   the regenerated T-142 reports, or update them to
   `target_groups=2`/`chained_pairs=3` and the one-group sequence error. Add the
   validator/sequence build (`ddc25f1-dirty`) to `run-environment.txt`, and
   recompute the `README.md` and `run-environment.txt` SHA-256 entries in
   `verification.txt`.

No source or test changes are required. The Low findings above are optional
coverage, code-comment, test-strength and status-documentation follow-ups.

## Implementer response

The implementer accepts the verdict and applied the required fix plus the practical low follow-ups.

| Finding | Response |
|---|---|
| M1 stale live evidence | **Fixed.** The live README/run-environment now record the T-142 results (`target_groups=2`, `chained_pairs=3`, one-group sequence error), label the pre-T-142 result as historical, add the `22:46:37 57d96d5-dirty` build, and refresh all hashes. The 164/0 test output and both binary hashes are pinned in the live assessment. |
| L1 test can't distinguish rtv_id grouping | **Fixed.** The 32/29/32 fixture now uses distinct RTV IDs 10/11/12, so grouping by `rtv_id` would report 3 groups; the test asserts 2. |
| L2 mixed-ID/malformed coverage | **Fixed.** Added mixed ID coverage (one draw without `rtv_resource_id` splits into a shape group) and malformed `rtv_id`/`rtv_resource_id` fail-closed checks. Added `frame_sequence_rejects_multi_group_capture` for a validator-valid two-group capture. |
| L3 redundant sequence loop | **Fixed.** Removed the unreachable resource-ID consistency loop; the one-group preflight now guarantees equal IDs when present. The copy/resolve path uses `sequence_resource_id`. The misleading test name/comment is gone. |
| L4 valid vs single target | **Fixed.** The grouping caveat and header comment state that `valid` means per-group chains are consistent, not that the frame has a single replayable target. |
| L5 header comment | **Fixed.** The `FrameCaptureValidation` comment describes resource-ID grouping and the valid-vs-single-target distinction. |
| L6 164/0 not pinned | **Fixed.** `tests-output.txt`, `vultra_tests.exe` and `vultra_bench.exe` hashes are in the live assessment verification. |
| L7 stale status docs | **Fixed.** T-141 rows, K-063/K-067 and COMPATIBILITY now mark the pre-T-142 one-group result as historical and point to the T-142 grouping. |

Remaining low gaps: one live capture/adapter and pointer-keyed ID aliasing (documented in K-065/K-068). The suite executed 164/0 on the review-fix build.
