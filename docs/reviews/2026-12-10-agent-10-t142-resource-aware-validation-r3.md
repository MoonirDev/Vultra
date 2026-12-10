# Independent review r3 - T-142 evidence fixes

Reviewer: Agent 10 (independent review)
Date: 2026-12-10
Scope: commit `1008631` (`Fix T-142 evidence build label and removed-guard
wording`): `run-environment.txt`, `run-summary.json`, `verification.txt`,
`BENCHMARKS.md`, `CHANGELOG.md` and the r2 review/response, against the required
fixes in
`docs/reviews/2026-12-10-agent-10-t142-resource-aware-validation-r2.md`.
Current HEAD is `1008631`; the working tree was clean before this review. The
commit changes documentation/evidence only; `src/` and `tests/` are unchanged
from `a52c475`.

Method: static diff review of `1008631`; SHA-256 verification of all 16 evidence
files listed in `verification.txt` and both pinned binaries; independent JSON
parsing of `frame-report.json`, `sequence-report.json` and `run-summary.json`;
a recursive search of the live assessment for stale `ddc25f1`/`22:33:19`/
`defense-in-depth` text; and comparison of the BENCHMARKS/CHANGELOG attribution
against the two named tests and the current `RunCapturedFrameSequence` path. I
did not rebuild, rerun the suite, or rerun the live game capture. No source,
test or tracked documentation file was modified; this review file is the only
new file.

## Verdict: accept

Both r2 required fixes are complete and hash-consistent. The validation/sequence
provenance now names the `2026-12-10T22:46:37Z 57d96d59900d-dirty` build
everywhere it should, the removed T-140 consistency loop is no longer described
as remaining defense-in-depth, the two changed evidence hashes were recomputed
correctly, all other evidence hashes still match, and the optional test
attribution now names the correct tests. I found no new High or Medium finding
and no contradiction introduced by the edits.

## Findings

### High

None.

### Medium

None.

### Low (residual, optional; unchanged from r2)

- **Malformed-input edge cases (r2 L2) remain.** `ParseU32` still accepts
  `-1`/out-of-range values via `strtoul`, and a bare key token without `=` is
  still treated as absent. These are corrupt-manifest edge cases and were
  optional in r2; this commit does not touch them.
- **Historical narrative (r2 L3) remains.** The dated T-141 section in
  `BENCHMARKS.md:3455-3458` still narrates the pre-T-142 one-group result and
  the removed guard as history. It is clearly separated from the T-142 section
  and was optional in r2.

The r2 L1 documentation-attribution item is fixed.

## Verified points

1. **The live build label is correct.** `run-environment.txt:29` now reads
   `Validation (resource-aware build 2026-12-10T22:46:37Z
   57d96d59900d-dirty):`, and line 36 says `Sequence (same build)`. The same
   build string appears in `frame-report.json:2`, `sequence-report.json:3`,
   `README.md:22`, `verification.txt:6`, `run-summary.json:19`,
   `validate-output.txt:1` and `sequence-output.txt:1`.

2. **The removed-guard wording is fixed.** `run-summary.json:91` now says
   `The validator now reports two target groups; the sequence requires one. The
   copy/resolve path still requires resource IDs.` It no longer claims the
   removed T-140 resource-ID loop remains defense-in-depth. This matches
   `src/translate/frame_sequence.cpp:383-388` (copy/resolve events fail closed
   when `sequence_resource_id` is zero) and the README wording
   (`README.md:52-53`, `:75`).

3. **The changed hashes match.** `verification.txt:54` lists
   `C157C40C8430AA883F23362C225D3A18FFBB0946D2F3F9EBCC85928DF61BAD9C
   run-environment.txt` and `:55` lists
   `B8F4CED5B7382BB56E4B1A2B6537885E7B07C525A6DED14184581336F9FEEAA4
   run-summary.json`; both match the current files. All 14 other evidence-file
   hashes (`README.md`, `frame.txt`, `frame_events-excerpt.txt`,
   `frame-report.json`, `validate-output.txt`, `sequence-report.json`,
   `sequence-output.txt`, `tests-output.txt`, `shaders/manifest.txt`, the five
   draw manifests) still match. The two binary hashes at `:58-59` match
   `build\bin\vultra_tests.exe`
   (`F1D2BEBD662B0F15D926185129D253BF381229E3E6A656507EC4E961A0BB92CD`) and
   `build\bin\vultra_bench.exe`
   (`9DA5151506816F149020269D154EEA667571F8E903503A5772E9F2211E872E11`);
   both binaries contain `57d96d59900d` and not `ddc25f18b1bf`.

4. **No stale labels remain in the live assessment.** A recursive search for
   `ddc25f1`, `22:33:19` and `defense-in-depth` across
   `docs/benchmarks/2026-12-10-live-806-810-assessment/` returns no matches.
   The only remaining references are in the historical r1/r2 review files.

5. **The attribution is now accurate.** `BENCHMARKS.md:3470-3476` and
   `CHANGELOG.md:1839-1843` attribute the chain/mixed/malformed cases to
   `frame_capture_groups_by_resource_id` and the distinct-RTV-ID case to
   `frame_sequence_rejects_multi_group_capture`. This matches the tests:
   `tests/vultra_tests.cpp:7454-7462` uses resources 32/29/32 for both fields
   in the grouping test and covers the chain, mixed-coverage and malformed
   cases (`:7490-7523`), while `:7818-7819` uses RTV IDs 10/11/12 with
   resources 32/29/32 and asserts validation plus the sequence one-group
   rejection (`:7842-7859`).

6. **No source or test drift.** `git show --stat 1008631` contains only
   `BENCHMARKS.md`, `CHANGELOG.md`, the three evidence files and the r2 review.
   `git diff --stat a52c475 HEAD -- src tests` is empty, so the code/tests
   reviewed in r2 are unchanged.

7. **The regenerated evidence remains internally consistent.** All three JSON
   files parse; `frame-report.json` reports `valid=true`, `draw_count=5`,
   `target_groups=2`, `chained_pairs=3`, `chain_mismatches=0`;
   `sequence-report.json` reports the one-group error, `target_groups=2`, empty
   `draws`, and zero applied/skipped/unhandled events; `run-summary.json` repeats
   the counts, the 164/0 test pin and both binary hashes. `tests-output.txt` has
   164 `[ PASS ]` lines, no `[ FAIL ]`, and ends with `164 test(s), 0 failure(s)`.

8. **The capture/validation build split is coherent.** The capture build
   `2026-12-10T21:55:00Z ccc009fb636c-dirty` is labeled as the capture build
   (`run-environment.txt:4`, `README.md:21`); the validator/sequence/test build
   is `2026-12-10T22:46:37Z 57d96d59900d-dirty`. `run-summary.json:21`
   explicitly states the same split. The edits introduce no new provenance
   contradiction.

## Evidence assessment

- **Hashes:** all 16 file hashes in `verification.txt` match the committed
  assessment files, and both pinned binary hashes match `build\bin`. The
  recomputed hashes cover exactly the two files changed by `1008631`.
- **Build strings:** `57d96d59900d` is now uniform across run-environment,
  reports, output logs, README, verification, run-summary and both binaries;
  the earlier `22:33:19Z ddc25f1-dirty` label is gone from the live assessment.
- **Tests:** the committed output remains 164 PASS/0 FAIL on the pinned
  `57d96d59900d` binaries. I did not rerun the suite; source/tests are unchanged
  since the r2 review, which independently ran 164/0 on the same source.

## Review limits

- I did not rebuild. The pinned `57d96d5-dirty` binaries were produced from the
  tree that became `a52c475`; the current source/tests are identical to
  `a52c475`, but I cannot reconstruct the exact dirty bytes.
- I did not rerun the 164-test suite or the live 20MTD 806-810 capture. The live
  evidence review is static against the committed manifests, reports, outputs
  and hashes; the uncommitted ~260 MB pixel binaries were not revalidated.
- I did not re-audit the pre-existing lenient shape-field parsing or the
  r2 L2 malformed-input edge cases; they are unchanged and optional.
- This review file is the only new file in the working tree.

## Required fixes

None.
