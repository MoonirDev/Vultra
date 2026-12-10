# Independent review r2 - T-142 resource-aware frame validation fixes

Reviewer: Agent 10 (independent review)
Date: 2026-12-10
Scope: commits `a52c475` (`Harden resource-aware frame validation and remove
redundant sequence check`; `frame_capture.hpp`, `frame_capture.cpp`,
`frame_sequence.cpp`, `tests/vultra_tests.cpp`), `eeab1bb` (`Refresh T-142 live
evidence and pin 164-test output`; live 806-810 assessment and status docs) and
`daa00d7` (`Record T-142 review fixes`; T-141/K-063/K-067/COMPATIBILITY rows and
the r1 response), against the required fixes in
`docs/reviews/2026-12-10-agent-10-t142-resource-aware-validation.md`. Current
HEAD is `daa00d7`; the source and tests are identical to `a52c475`.

Method: static review of all three commits, the current
`ValidateCapturedFrame`/`RunCapturedFrameSequence` paths and the affected tests;
SHA-256 verification of all 16 files listed in the live `verification.txt` and
both pinned binaries; independent JSON parsing of `frame-report.json`,
`sequence-report.json` and `run-summary.json`; an independent full run of
`build\bin\vultra_tests.exe` with
`VULTRA_FRAME_SEQUENCE_TEST_DIR=%TEMP%\vultra-20mtd-seq` (164/0, exit 0); and
read-only `build\bin\vultra_bench.exe` runs on synthetic fixture copies under
`%TEMP%\opencode\t142-r2`. The fixtures covered distinct `rtv_id` values
(10/11/12) with resource IDs 32/29/32, the same resource with different
`rtv_id` values, mixed ID coverage, present-but-empty and garbage
`rtv_id`/`rtv_resource_id` tokens, a bare key token without `=`, negative and
out-of-range numeric values, and the validator-valid two-group sequence
fixture. I did not rebuild and did not rerun the live game capture. No source,
test or tracked documentation file was modified; this review file is the only
new file.

## Verdict: accept with required fixes

The code and test fixes are correct and independently reproduced. Grouping
still follows nonzero `rtv_resource_id`, the new 10/11/12 vs 32/29/32 fixture
would fail under `rtv_id` or shape grouping, mixed coverage splits into resource
and shape groups, present-but-empty and garbage IDs fail closed, the removed
sequence loop is now redundant by construction, and the suite executed 164/0 on
the current source with both pinned binary hashes matching `build\bin`.

One Medium evidence-provenance finding remains: `run-environment.txt` still
labels the validation/sequence run with the earlier `22:33:19Z ddc25f1-dirty`
build while the committed reports, README, run-summary, verification and test
binaries are `22:46:37Z 57d96d5-dirty`. The same refresh also left a
`run-summary.json` limitation claiming the removed T-140 resource-ID check is
still defense-in-depth. Both are documentation/evidence fixes; no source or
test change is required.

## Answers to the verification questions

1. **M1 is only partly fixed.** The live README now has the correct build
   (`README.md:22`), the counts and one-group error (`README.md:41-48`), and
   labels the earlier one-group/4-pair result as pre-T-142 (`README.md:30`).
   `run-environment.txt` has the correct `target_groups=2`, `chained_pairs=3`
   and one-group sequence error, but `run-environment.txt:29` still says
   `Validation (resource-aware build 2026-12-10T22:33:19Z
   ddc25f18b1bf-dirty)` and line 36 says `Sequence (same build)`. The
   committed `frame-report.json:2` and `sequence-report.json:3` say
   `2026-12-10T22:46:37Z 57d96d59900d-dirty`, as do `README.md:22`,
   `verification.txt:6` and `run-summary.json:19`. All 16 file hashes in
   `verification.txt` match the committed files, including the stale
   `run-environment.txt`; the directory is hash-consistent but the provenance
   text is still contradictory. The r1 response's claim that
   `run-environment.txt` now carries the `22:46:37 57d96d5-dirty` build is
   therefore not accurate. This is M1 below.

2. **L1 is functionally fixed, though not in the test the docs name.** The
   dedicated `frame_capture_groups_by_resource_id` test still sets
   `rtv_id` equal to `rtv_resource_id` (32/29/32) at
   `tests/vultra_tests.cpp:7454-7462`, so it alone cannot distinguish a field
   swap. The new `frame_sequence_rejects_multi_group_capture` fixture does use
   RTV IDs 10/11/12 with resources 32/29/32
   (`tests/vultra_tests.cpp:7818-7819`) and asserts `valid=true`,
   `target_groups=2`, `chained_pairs=1` (`:7844-7846`). Grouping by `rtv_id`
   would produce three groups and zero chained pairs (invalid); shape grouping
   would produce one group and two chains. My independent fixture reproduced
   2 groups/1 chain/valid, and a same-resource/different-`rtv_id` fixture
   produced 1 group/2 chains, confirming the resource field is the key. The
   suite therefore catches a field swap, but `BENCHMARKS.md:3470-3473` and
   `CHANGELOG.md:1839-1842` incorrectly attribute the distinct IDs to
   `frame_capture_groups_by_resource_id`. See L1.

3. **L2 is substantially fixed.** The 32/29/32 test adds mixed coverage by
   erasing draw 3's `rtv_resource_id=29` and asserts a second (shape) group
   with one chain (`tests/vultra_tests.cpp:7499-7513`). The malformed case
   appends `rtv_resource_id=x` and requires invalid with
   `malformed rtv_resource_id` (`:7515-7523`). The renamed
   `frame_sequence_rejects_multi_group_capture` builds a validator-valid
   two-group resource-ID capture and expects the one-group preflight error
   (`tests/vultra_tests.cpp:7806-7860`; output at `tests-output.txt:172-173`).
   Independently, present-but-empty `rtv_id=`/`rtv_resource_id=` and garbage
   tokens fail closed with exit 2. Out-of-range and negative numeric values are
   still accepted via `strtoul`, and a bare key token without `=` is treated as
   absent; see L2.

4. **L3 is fixed correctly.** The sequence resource-ID consistency loop is
   gone; `sequence_resource_id` is now the first nonzero ID
   (`src/translate/frame_sequence.cpp:301-309`) and is used for the copy/resolve
   requirement and write comparison (`:383-400`). The one-group preflight
   (`:275-282`) implies all draws share one resource key or all use the shape
   key, so IDs cannot disagree or be partially present. `resource_id_count`
   has no remaining references; `sequence_resource_id` and the two
   `has_*` flags in the validator are all used. I did not rebuild, but the
   static walk found no dead variables introduced by the change. The sequence
   always calls `ValidateCapturedFrame` first, so there is no normal path that
   bypasses the validator; a future grouping bug could still defeat the
   one-group invariant, but the loop would not have defended against a
   validator that returned a wrong group count.

5. **L4/L5 are fixed.** The header comment
   (`src/include/vultra/translate/frame_capture.hpp:30-35`) now describes
   per-group chaining and states that `valid` does not imply a single replayable
   target. The JSON caveat says the same
   (`src/translate/frame_capture.cpp:305-310`, reproduced in
   `frame-report.json:86`). The live verification repeats it
   (`verification.txt:18-19`).

6. **L6 is fixed.** `tests-output.txt` has 164 `[ PASS ]` lines, no
   `[ FAIL ]`, and ends with `164 test(s), 0 failure(s)`
   (`tests-output.txt:208`). Both binary hashes are pinned in
   `verification.txt:57-59` and `run-summary.json:100-103`; the current
   `build\bin\vultra_tests.exe` SHA-256
   `F1D2BEBD662B0F15D926185129D253BF381229E3E6A656507EC4E961A0BB92CD` and
   `build\bin\vultra_bench.exe` SHA-256
   `9DA5151506816F149020269D154EEA667571F8E903503A5772E9F2211E872E11` match.
   Both binaries contain `57d96d59900d` and no `ddc25f18b1bf`. My independent
   run produced 164 PASS/0 FAIL with exit 0 on the current source.

7. **L7 is fixed for the rows named in the r1 review.** TASKS T-141
   (`TASKS.md:156`), PROJECT_STATE T-141 (`PROJECT_STATE.md:98`),
   COMPATIBILITY T-141 (`COMPATIBILITY.md:50`), K-063
   (`KNOWN_ISSUES.md:981-987`) and K-067 (`KNOWN_ISSUES.md:1011-1020`) now say
   the one-group result was pre-T-142/historical and point to the two-group/T-142
   behavior. K-068 (`KNOWN_ISSUES.md:1001-1009`) correctly describes mixed-ID
   splitting and the `valid` caveat. The BENCHMARKS T-141 section
   (`BENCHMARKS.md:3450-3461`) still narrates the old one-group/4-pair result
   and the `draw manifests disagree on rtv_resource_id` rejection without a
   pre-T-142 qualifier; it is a dated historical section, so I list it as a Low
   clarity item rather than a required fix.

8. **No new High or Medium code finding.** Present-but-empty IDs are rejected;
   mixed coverage is fail-closed for replay because it always creates at least
   two keys; removing the loop does not open a bypass because the sequence
   always validates first. The remaining malformed-input gaps are the
   out-of-range/negative `strtoul` acceptance and the bare-key fallback, which
   are corrupt-input edge cases, not proxy output (the writer always emits
   `rtv_id=%u rtv_resource_id=%u`,
   `src/translate/device_wrapper.hpp:1751`). See L2.

## Findings

### High

None.

### Medium

#### M1 (Required) the live evidence still names a different validator build and a removed guard

`docs/benchmarks/2026-12-10-live-806-810-assessment/run-environment.txt:29`
says:

```text
Validation (resource-aware build 2026-12-10T22:33:19Z ddc25f18b1bf-dirty):
```

and line 36 says `Sequence (same build)`. The counts and error below those
lines are the regenerated ones, but the build is the pre-refresh T-142 build.
The committed `frame-report.json:2` and `sequence-report.json:3` both say
`Vultra 0.1.0 (Release, build 2026-12-10T22:46:37Z 57d96d59900d-dirty)`;
`README.md:22`, `verification.txt:6`, `run-summary.json:19` and both pinned
binaries agree. A reader cannot tell whether the run-environment block describes
the committed reports or a separate earlier run, and the hash in
`verification.txt:54` matches the stale text.

The same evidence refresh also left `run-summary.json:91` saying
`The T-140 resource-ID check remains defense-in-depth.` Commit `a52c475`
removed that check; the README was updated to say the sequence's copy/resolve
path still requires resource IDs (`README.md:52-53`, `:74-75`), but the
run-summary limitation was not. If the sentence means the remaining
copy/resolve ID requirement, it should say that explicitly.

Required fix: update `run-environment.txt:29` to
`2026-12-10T22:46:37Z 57d96d59900d-dirty` (or label the block explicitly as
the earlier `ddc25f1` run and point at its own outputs), update
`run-summary.json:91` to describe the remaining copy/resolve requirement
instead of the removed loop, and recompute the `run-environment.txt` and
`run-summary.json` SHA-256 entries in `verification.txt:54-55`. No source or
test change is required.

### Low (optional follow-ups; no required fixes)

#### L1 (Low - test/doc precision) the docs attribute the distinct-ID fixture to the wrong test

`BENCHMARKS.md:3470-3473` says a new test builds draws with distinct RTV IDs
(10/11/12) and resources 32/29/32, checks two groups and one chain, perturbs the
second 32 draw, and covers mixed/malformed IDs. `CHANGELOG.md:1839-1842`
attributes the distinct IDs to `frame_capture_groups_by_resource_id`
specifically. That test
(`tests/vultra_tests.cpp:7443-7525`) still uses 32/29/32 for both fields
(`:7454-7462`); it does the perturbation, mixed and malformed cases, but not
distinct RTV IDs. The distinct-ID fixture and the two-group assertions are in
`frame_sequence_rejects_multi_group_capture`
(`tests/vultra_tests.cpp:7806-7860`). Coverage is real, but the docs and the r1
response should name the right test, or the grouping test should be changed to
use 10/11/12. `TASKS.md:157`, `PROJECT_STATE.md:99` and
`COMPATIBILITY.md:51` use the generic "tests use distinct RTV vs resource IDs",
which is accurate.

#### L2 (Low - malformed-input edge cases) present-but-empty is rejected, but out-of-range/negative and bare-key tokens are not

The new checks use `fields.find(...)` to detect presence and `ParseU32` to parse
(`src/translate/frame_capture.cpp:196-209`). `ParseU32` uses `std::strtoul` and
only rejects no-conversion/trailing text (`:54-63`). I verified:

- `rtv_id=` and `rtv_resource_id=` present-but-empty: invalid, exit 2, error
  `draw N has a malformed ...`.
- `rtv_id=x` and `rtv_resource_id=x`: invalid, exit 2.
- `rtv_resource_id=-1`: accepted as 4294967295, exit 0; `rtv_resource_id=4294967296`:
  accepted as 4294967295, exit 0 (both validated as two groups/one chain in my
  fixture).
- A bare `rtv_resource_id` token without `=` is ignored by `ParseManifest`,
  treated as absent, and falls back to shape grouping; my fixture returned
  valid/two groups/one chain.
- Duplicate keys are last-wins; a later `rtv_resource_id=99` overrides an
  earlier `29`.

These require a corrupt or hand-edited manifest; the proxy always writes a
decimal `%u` value, so they do not affect live captures. The blanket
"malformed IDs fail closed" wording in TASKS T-142, PROJECT_STATE, K-068 and
COMPATIBILITY is therefore slightly stronger than the implementation. Either
qualify it (non-numeric/empty) or make `ParseU32` reject sign/errno/values above
`UINT32_MAX`, and optionally reject bare key tokens. The malformed `rtv_id`
path is also untested; only `rtv_resource_id` is patched in the test.

#### L3 (Low - historical narrative) the BENCHMARKS T-141 section and README attribution still read as pre-T-142

`BENCHMARKS.md:3455-3458` still says the validator accepted the live capture as
one group with 4 chained pairs and that the T-140 unconditional resource-ID
guard rejects it with `draw manifests disagree on rtv_resource_id`. The section
is dated T-141 and the later T-142 section corrects it, so it is a historical
record; adding "pre-T-142" / "originally" would avoid a reader treating the old
error as current. Separately, `README.md:43` and `:89` call the one-group
preflight "T-140"; the preflight predates T-140 (it was required by T-137), so
those labels are a pre-existing misattribution. Optional clarity only.

## Verified-correct points

1. **Grouping key is correct.** `ValidateCapturedFrame` uses
   `res:<resource_id>|<format>|<w>|<h>|<samples>` for a nonzero ID and
   `shape:<format>|<w>|<h>|<samples>` otherwise
   (`src/translate/frame_capture.cpp:244-254`). The prefixes prevent collisions,
   and the shape fields stay in the resource key, which is conservative. My
   distinct-ID fixture returned 2 groups/1 chain/valid; a same-resource,
   different-`rtv_id` fixture returned 1 group/2 chains, and the 10/11/12 vs
   32/29/32 fixture returned 2/1.
2. **The live counts are correct.** 806/808/810 on resource 32 give two pairs;
   807/809 on resource 29 give one; total 3 chained pairs, 2 groups, 0
   mismatches. The report's five before/after checksums are identical, so the
   per-group chains are internally consistent.
3. **The sequence fails closed on multi-group captures.** The one-group
   preflight (`src/translate/frame_sequence.cpp:275-282`) rejects the live
   capture and my distinct-ID/mixed fixtures before replay; the sequence report's
   `target_groups=2`, empty `draws`, and `unsupported-capture` outcome match the
   code path.
4. **The removed loop is redundant for validated captures.** With one group,
   every draw has either the same nonzero resource ID or no ID; the first
   nonzero scan therefore cannot miss a disagreement. The copy/resolve path uses
   `sequence_resource_id`, and the existing copy/resolve tests still pass.
   `resource_id_count` is gone and no new dead variable is visible statically.
5. **Mixed coverage and malformed IDs behave as documented for the common
   cases.** The mixed-ID fixture is valid as a two-group capture (2 groups/1
   chain) and the sequence rejects it; present-but-empty and garbage IDs fail
   closed. The caveat and K-068 correctly say mixed coverage is not a
   single-target sequence and `valid` does not imply a single replayable target.
6. **The 164/0 claim is real and pinned.** The committed output has 164 PASS/0
   FAIL and ends with `164 test(s), 0 failure(s)`; both pinned binary hashes
   match the current `build\bin`; both binaries embed
   `2026-12-10T22:46:37Z 57d96d59900d-dirty`; my independent run passed 164/0
   with exit 0.
7. **The L7 rows are corrected.** TASKS T-141, PROJECT_STATE T-141,
   COMPATIBILITY T-141, K-063 and K-067 now mark the one-group result as
   pre-T-142 and describe the two-group/preflight behavior. The BENCHMARKS
   T-141 section remains a historical narrative (L3).
8. **The regenerated reports are internally correct.** `frame-report.json`
   reports `valid=true`, `draw_count=5`, `target_groups=2`, `chained_pairs=3`,
   `chain_mismatches=0`; `sequence-report.json` reports the one-group error,
   `target_groups=2`, empty `draws`, and zero applied/skipped/unhandled events;
   the build string is `57d96d5-dirty` in both, matching the README,
   verification, run-summary and test binaries. Only `run-environment.txt`
   names the earlier build (M1).

## Evidence assessment

- **Hashes:** all 16 SHA-256 entries in
  `docs/benchmarks/2026-12-10-live-806-810-assessment/verification.txt:39-55`
  match the committed files (README, frame.txt, event excerpt, frame/sequence
  reports and outputs, tests-output, shader manifest, five draw manifests,
  run-environment, run-summary). The two binary hashes at `:57-59` match the
  current `build\bin` binaries. The directory is hash-consistent; M1 is a
  semantic provenance defect, not a hash mismatch.
- **Reports:** all three JSON files parse. `frame-report.json` has the correct
  2/3/0 counts and the new valid-vs-single-target caveat; `sequence-report.json`
  has the one-group error and empty `draws`; `run-summary.json` repeats the
  counts, the 164/0 test pin and both binary hashes. Recomputing from the
  committed manifests gives resource 32 at 806/808/810 (2 pairs) and resource 29
  at 807/809 (1 pair), total 3.
- **Builds:** capture `2026-12-10T21:55:00Z ccc009fb636c-dirty`; validator,
  sequence and tests `2026-12-10T22:46:37Z 57d96d59900d-dirty`. The report
  timestamps (22:47:25Z) and the output logs are consistent. The binaries embed
  the 57d96d5 string; `ddc25f1` appears only in `run-environment.txt:29` (M1).
- **Tests:** `tests-output.txt` has 164 PASS lines, no FAIL lines, and the final
  `164 test(s), 0 failure(s)`; it includes
  `frame_capture_groups_by_resource_id`, the existing chain test, the opt-in
  replay output, and `frame-sequence-multi-group` /
  `frame_sequence_rejects_multi_group_capture`. My independent run reproduced
  164/0 on the current source.
- **Not committed:** the live pixel binaries (~260 MB) and full 3,207-line event
  log. The committed excerpt has 48 in-range copy events and no clear/resolve;
  no copy writes resource 29 or 32, so the preflight, not an event guard, rejects
  the live capture.

## Review limits

- I did not rebuild. The pinned binaries are a `57d96d5-dirty` build made from
  the tree that became `a52c475`; the current HEAD source/tests are identical to
  `a52c475` (`git diff --stat a52c475 HEAD -- src tests` is empty), but I cannot
  reconstruct the exact dirty bytes.
- I did not rerun the live 20MTD 806-810 capture or validate its uncommitted
  pixel binaries. The live evidence review is static against the committed
  manifests, reports, outputs, tests-output and hashes.
- The CLI fixtures are synthetic 4x4 captures on this machine; they prove
  grouping, count and fail-closed behavior, not live replay correctness. The
  live capture has unsupported shader pairs and cannot replay as a five-draw
  chain anyway.
- I did not mutate source or tests to prove the sequence guard is unreachable;
  the proof is static (one group implies one key) and supported by the
  validator-valid multi-group fixture rejecting at the preflight.
- I did not re-review the pre-existing T-139 interaction where a real
  between-draw clear on the same resource would fail the validator's chain check
  before the sequence can apply it; that predates T-142 and is unchanged.
- I did not audit the lenient parsing of the shape fields
  (`rtv_format`/`rtv_width`/`rtv_height`/`rtv_samples`), which still default to
  zero on malformed values; it is pre-existing and outside the T-142 ID
  hardening.
- The working tree was clean before this review; this review file is the only
  new file.

## Required fixes

1. **M1:** update `docs/benchmarks/2026-12-10-live-806-810-assessment/run-environment.txt:29`
   to `2026-12-10T22:46:37Z 57d96d59900d-dirty` (or label the block as the
   earlier `ddc25f1` run with its own outputs), update
   `run-summary.json:91` to remove the claim that the removed T-140 resource-ID
   check remains defense-in-depth, and recompute the `run-environment.txt` and
   `run-summary.json` SHA-256 entries in `verification.txt:54-55`.

No source or test changes are required. The Low findings above are optional
test-strength, malformed-input, documentation-accuracy and historical-narrative
follow-ups.

## Implementer response

The implementer accepts the verdict and applied the required evidence fixes.

| Finding | Response |
|---|---|
| M1 run-environment build label | **Fixed.** `run-environment.txt` now names the `2026-12-10T22:46:37Z 57d96d59900d-dirty` validation/sequence build, matching the reports and binaries. Its SHA-256 in `verification.txt` was recomputed. |
| M1 run-summary defense-in-depth text | **Fixed.** The limitation now says the sequence's copy/resolve path still requires resource IDs, not that the removed T-140 consistency loop remains. The `run-summary.json` SHA-256 was recomputed. |
| Optional test attribution | **Fixed.** `BENCHMARKS.md` and `CHANGELOG.md` now attribute the distinct-RTV-ID case to `frame_sequence_rejects_multi_group_capture` and the chain/mixed/malformed cases to `frame_capture_groups_by_resource_id`. |

The executed suite remains 164/0 on the same build; no source or test change was needed.
