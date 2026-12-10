# Independent review - T-137 frame-sequence replay fixes (round 2)

Reviewer: Agent 10 (independent review)
Date: 2026-12-10

Scope: commit `7264358` ("Add perturbed-feed control and harden frame sequence":
`src/include/vultra/translate/frame_sequence.hpp`,
`src/translate/frame_sequence.cpp`, `src/cli/main.cpp`,
`tests/vultra_tests.cpp`) and commit `acc998b` ("Address T-137 review and record
perturbed-feed control": the review response in
`docs/reviews/2026-12-10-agent-10-t137-frame-sequence.md` and the evidence/docs
updates under `docs/benchmarks/2026-12-10-frame-sequence-replay/`,
`TASKS.md`, `PROJECT_STATE.md`, `BENCHMARKS.md`, `COMPATIBILITY.md`,
`CHANGELOG.md`). Working tree is at HEAD `acc998b`; no source, test or tracked
documentation was edited by this review. This file is the only file created.

## Verdict: accept with required fixes (Low severity; no High/Medium)

H1 and M1 are closed. The perturbed-feed control is a real, non-vacuous control:
inverting the first replay's rendered RGB before writing draw 2's
`rtv_before.bin` makes draw 2's final comparison fail on all 2,073,600 pixels,
while the normal run remains exact. The sequence now rejects multi-target and
partially chained frames before creating a temp tree or invoking Vulkan, and a
real hermetic A/B/A test covers that rejection. M2 is accepted as a documented
limitation: the hermetic rejection test is genuine, but the positive sequence
path is still opt-in and the harness still reports `PASS` when the opt-in test
returns early; the benchmark README now says so explicitly.

The remaining required fixes are Low-severity documentation, test-strength and
reporting corrections, listed at the end. They matter because the implementer
response overstates "fixed" for the K-064 18 MB figure and per-draw validation
aggregation, and the perturbed test does not assert the all-pixel count it is
used to claim. The 1 GiB copy cap is also per-draw rather than total, but that
residual is accepted for the local, user-selected-capture use case. No source
correctness High or Medium remains.

## Method

- Static review of `git show 7264358`, `git show acc998b`, the current source at
  HEAD, the test code, the prior review, and the committed evidence/docs.
- Independent rerun of the existing `build\bin\vultra_tests.exe` with
  `VULTRA_FRAME_SEQUENCE_TEST_DIR=%TEMP%\vultra-20mtd-seq`. The 164-line output
  is line-for-line identical to the committed `tests-output.txt` (the
  PowerShell capture is UTF-16 and the committed file is UTF-8, so the file
  bytes differ only in encoding): 156 tests, 2 failures, normal and perturbed
  sequence lines, both sequence tests passing.
- A second rerun with `VULTRA_FRAME_SEQUENCE_TEST_DIR` unset: still 156 tests,
  2 failures, the opt-in test prints `[ PASS ]` without executing, and the
  hermetic rejection test still runs and passes.
- Recomputed the test-binary SHA-256 (`E6B383C8...`) and all four evidence-file
  SHA-256 values; they match `verification.txt`/`run-summary.json`. Confirmed
  the 72,434,747-byte fixture, the 8,294,400-byte chain images and the
  `17705F08...` chain hash; confirmed the committed manifests match the fixture.
- Checked `%TEMP%` for leftovers after both runs: no
  `vultra-frame-sequence-*` or `vultra-frame-seq-reject-*` directories.
- Confirmed the two test failures are Smart App Control blocks via CodeIntegrity
  event 3077 (proxy DLL and staged `d3d11.dll` at 14:49:43-44 and 14:50:07 for
  this rerun; the same events exist for the 14:46 recorded run).
- No rebuild was performed. The CLI remains unexecuted because of the
  documented Smart App Control block; argument parsing, exit codes and JSON are
  code-inspected only.

## Findings

### High

None.

### Medium

None. M2 is downgraded to Low: the hermetic rejection test is real and the
no-skip behavior is documented honestly, so the original Medium's risk (a test
that silently does nothing while the docs call it a pass) is mitigated even
though the positive path is still not hermetic.

### Low

#### L1 (required) - the perturbed test asserts only one mismatched pixel, while the claim is all 2,073,600

`tests/vultra_tests.cpp:7344-7346` checks:

```cpp
CHECK(!perturbed.success);
CHECK(!perturbed.final_match);
CHECK(perturbed.final_mismatched_pixels > 0);
```

The committed evidence line (`tests-output.txt:151`) and
README/BENCHMARKS/TASKS/CHANGELOG say the perturbed run fails on all 2,073,600
pixels. The test would pass with a
feed implementation that changed one pixel, so the "all pixels" claim is
evidence-backed but not test-enforced. The fixture is fixed at 1920x1080; the
test already hardcodes `draw_count == 2`, so asserting
`perturbed.final_mismatched_pixels == 2073600u` (or `1920u * 1080u`) is
consistent and closes the gap. Alternatively, soften the docs to "nonzero
mismatch". This does not weaken H1: any nonzero mismatch already proves the feed
is consumed rather than ignored.

#### L2 (required) - validation cleanliness is aggregated but not a valid gate, and the depth path never sets it

`src/translate/frame_sequence.cpp:199-200` now ANDs
`replay.validation_clean` into `result.validation_clean`, and
`FrameSequenceToJson` serializes `validation_requested`/`validation_clean`
(`frame_sequence.cpp:245-246`). However:

- The depth-background replay's success condition is only
  pipeline/render/pixels_match (`src/translate/shader_probe.cpp:9445-9450`); it
  records `validation_error_count` at `shader_probe.cpp:9470` but never assigns
  `validation_clean`. The field therefore remains its default `true` even when
  validation errors occurred.
- The sequence's own `success` (`frame_sequence.cpp:223-224`) does not include
  `result.validation_clean`, so a `--translation-frame-sequence --validation`
  run can report `success=true` and `validation_clean=true` with depth-draw
  validation errors.
- The sequence JSON has no `validation_enabled` or `validation_error_count`
  field, despite the prior L2 asking for counts.

The tested run uses `validation=false`, so this is not exposed by the committed
evidence. It is a pre-existing depth-path defect that the new aggregate field
makes more visible. Fix by setting the depth path's `validation_clean` from the
instance's error count and including it in `success` (and serializing the error
count), or remove/qualify the field and state that `--validation` is
informational rather than a gate.

#### L3 (required) - JSON audit fields are zero on the multi-target rejection they are meant to explain

The new guard (`frame_sequence.cpp:108-115`) returns before the assignments at
`frame_sequence.cpp:116-121` and before `draw_count` is set at line 128. A
rejected multi-target frame therefore serializes `range:"0-0"`,
`target_groups:0`, `chained_pairs:0`, `draw_count:0`, `gpu_index:-1` and
`validation_requested:false`, even when `frame.txt` has a range and the caller
passed a GPU index or `--validation`. The hermetic test checks only `outcome` and the error string;
it does not inspect the result fields. Populate the range/group/pair fields
(and, if retained, the requested GPU/validation flags) immediately after the
validator succeeds and before the group guard. This is exactly the audit case
M1 asked the report to expose.

#### L4 (required) - K-064 still says 18 MB and singular "the sequence test passes"

`KNOWN_ISSUES.md:984-994` still contains the old text:

- "The 18 MB binary captures are existing local single-draw captures" - the
  measured fixture is 72,434,747 bytes; the benchmark README/run-summary/
  verification now say ~72 MB, but K-064 does not.
- "the sequence test passes" - there are now two sequence tests, and the
  perturbed-feed control is the new evidence. K-064 does not mention the
  multi-target guard, the hermetic reject test or the perturbed control.

The prior review's L3 named K-064 explicitly, so the implementer response's
"docs use ~72 MB" is only true for the benchmark evidence, not the known-issues
entry. Correct K-064 in the next documentation pass. `docs/GOAL_STATUS.md:123-127`
is also now behind the evidence (it describes the exact normal chain but not the
perturbed control or the single-group guard); that is a lower-priority wording
update, not a factual error.

#### L5 (required) - CMake indentation and the `--draw-capture-dir` help text are unchanged

The prior L3 items remain: `CMakeLists.txt:448-449` still has
`frame_capture.cpp`/`frame_sequence.cpp` without the surrounding two-space
indentation, and `src/cli/main.cpp:166` still describes `--draw-capture-dir` only
as "Directory produced by VULTRA_DRAW_FULL_DIR/VULTRA_DRAW_FULL_INDEX", while the
frame modes expect a frame directory containing `frame.txt` and `draw_<n>`
subdirectories. Trivial, but they are part of the prior review's required L3
cleanup.

#### L6 (accepted residual) - the 1 GiB cap is per draw, not total; the copy still trusts a re-read frame.txt and follows reparse points

`frame_sequence.cpp:142-162` computes `source_bytes` anew for each draw and
aborts only if that draw exceeds 1 GiB. A frame with N draws can therefore copy
up to N GiB, and there is no file-count or draw-count cap. The response's "the
sequence copy is capped at 1 GiB" is imprecise; it is a per-draw cap. An
iterator error is also reported as the same "exceeds the 1 GiB sequence cap"
message, conflating a permission/enumeration failure with the size limit.

The sequence still re-parses `frame.txt` with its own parser
(`frame_sequence.cpp:122-127`) instead of using the validated entries, and its
parser does not repeat the validator's `..`/`:`/leading-separator checks
(`frame_capture.cpp:142-147`). A file change between validation and parsing is a
TOCTOU path escape; a directory junction still makes the recursive copy follow
an outside tree (the implementer response acknowledges the junction residual).
The cap bounds the copied bytes per draw but does not reject the reparse point.
For a local CLI operating on user-selected captures this remains Low; it would
be Medium if captures were treated as untrusted input. The RAII guard itself is
correct and no temp directories were left behind, but `MakeTempDirectory`
(`frame_sequence.cpp:38-49`) still ignores `create_directories` failure and
always returns a non-empty path, so the `if (temp_root.empty())` check at
line 130 is dead.

#### L7 (accepted residual) - CLI exit-code split and report fields are code-inspected only; the mismatch outcome is unreachable

The code now rejects multiple `--gpus` indices
(`src/cli/main.cpp:2046-2049`), includes both frame modes in `translation_mode`
(`main.cpp:1628-1629`) and in the translation-mode count
(`main.cpp:1668-1669`), and returns 2 for `unsupported-capture`/`setup-failed`
versus 3 for other failures (`main.cpp:2073-2080`). This matches the response,
but the CLI is still unexecuted and no committed doc states the 2/3 split. The
`frame-sequence-mismatch` branch (`frame_sequence.cpp:225-228`) remains dead
because `result.outcome` is initialized to `"frame-sequence-replay"` at line
100, so a mismatch is reported as `replay-failed` like any other replay failure.
The JSON also has `gpu_index` but no GPU name and no validation count; the test
runs with `gpu_index=-1` and prints no adapter, so the RTX 5060 claim in the
README/run-summary is inferred from the default selection order
(`SelectReplayGpu` returns the first usable GPU; the local Vulkan log enumerates
RTX 5060 [0], RTX 3050 [1], AMD [2]) rather than recorded by the test. Copying
`replay.vulkan_gpu` into the sequence draw result/JSON would make that
self-contained.

#### L8 (accepted residual) - the positive sequence path is still opt-in and not hermetic

`frame_sequence_replays_opt_in_chain` still returns immediately when
`VULTRA_FRAME_SEQUENCE_TEST_DIR` is absent (`tests/vultra_tests.cpp:7312-7315`);
the harness has no skip state and prints `[ PASS ]` for every returning test
(`tests/vultra_tests.cpp:7922-7939`). The benchmark README now states this
correctly (`README.md:80-81`), and the new hermetic test covers validation and
group rejection without Vulkan. The copy/write/feed/failure-propagation/JSON
path still has no hermetic test, and the positive path still depends on the
uncommitted ~72 MB fixture. This is the residual part of M2; accepted as
documented for this experimental increment, not a false claim.

## Verified-correct points

- **H1 control is real and non-vacuous.** `RunCapturedFrameSequence` takes
  `perturb_intermediate`, sets `previous_pixels` from
  `replay.rendered_pixels` (`frame_sequence.cpp:213`), copies that to `feed`,
  inverts the RGB bytes only for the second draw (`frame_sequence.cpp:173-184`),
  and writes the result over the copied `target/rtv_before.bin`
  (`frame_sequence.cpp:185`). The depth replay reads `rtv_before.bin`
  (`shader_probe.cpp:2265`), size-checks it (`shader_probe.cpp:2311-2315`) and
  uploads it into the color image (`shader_probe.cpp:8017-8018`); the rendered
  pixels are the readback, not the reference (`shader_probe.cpp:9425-9429`).
  The normal test checks `success`, `final_match`, `draw_count=2`,
  `matched_draws=2`, zero final mismatch and final checksum equality
  (`tests/vultra_tests.cpp:7328-7333`). The committed run and my rerun both
  show draw 1 and draw 2 `match=1 delta=0 mism=0`, final
  `frame-sequence-replayed`, and the perturbed run `replay-failed final_match=0
  mism=2073600`. The black-box control proves draw 2 consumes the bytes written
  to its `rtv_before`; the source of those bytes being the first replay (rather
  than its byte-identical captured after) is established by the one-line
  assignment at `frame_sequence.cpp:213` and by the code review, not by the
  control alone. The normal run remains exact.
- **M1 guard is before any temp/Vulkan work.** The single-group and full-chain
  check is at `frame_sequence.cpp:108-115`, before `MakeTempDirectory` at
  line 129 and before `RunCapturedDrawReplay` at line 191. The hermetic test
  builds a three-draw A/B/A frame with formats 28/27/28 and
  `target_groups=2` (`tests/vultra_tests.cpp:7378-7383`); the validator returns
  valid with one chained pair (draw 0 after == draw 2 before within group 28),
  and the sequence rejects it as `unsupported-capture` with the "one target
  group" error (`tests/vultra_tests.cpp:7384-7388`). The missing-range case is
  also rejected as `unsupported-capture` with a `range=` error
  (`tests/vultra_tests.cpp:7390-7397`). The test runs in the default suite
  without the GPU fixture and without the env var, so it genuinely exercises
  the pre-Vulkan path. The A/B/A frame also fails the
  `chained_pairs + 1 == draw_count` condition (1 + 1 != 3), so the test does
  not isolate which side of the OR fires; under the current validator a
  multi-target frame cannot satisfy full chaining, so the combined guard is
  correct, but a future test could isolate the group condition.
- **M2 is honestly documented.** The opt-in test still returns early without
  the env var, and my no-env rerun shows `[ PASS ]
  frame_sequence_replays_opt_in_chain` with no sequence output, 156 tests and
  the same 2 failures. The benchmark README says "the harness has no separate
  skip status, so it reports a pass" (`README.md:80-81`). The hermetic test is
  registered normally and passes in both runs.
- **Low fixes present.** `translation_mode` and the mode count include
  `translation_frame_validate` and `translation_frame_sequence`
  (`main.cpp:1628-1629`, `1668-1669`); more than one `--gpus` index is rejected
  with exit 2 (`main.cpp:2046-2049`); unsupported/setup failures return 2 and
  other replay failures return 3 (`main.cpp:2073-2080`); the JSON has `range`,
  `target_groups`, `chained_pairs`, `validation_requested`, `validation_clean`,
  `gpu_index`, `perturbed_feed`, and per-draw `validation_clean`
  (`frame_sequence.cpp:241-260`, `274`); the copy scan has a 1 GiB per-draw cap
  (`frame_sequence.cpp:142-162`); the temp directory is removed by an RAII guard
  (`frame_sequence.cpp:135-141`); the benchmark README/run-summary use ~72 MB,
  the no-skip wording, the separate-capture/manifest-edit context and RTX 5060,
  `COMPATIBILITY.md:47` repeats the context, and `verification.txt` carries the
  ~72 MB figure and the hashes.
- **Test/evidence status is authentic.** The committed `tests-output.txt` is
  line-for-line identical to my rerun: 156 tests, 2 failures, normal sequence
  lines 148-150, perturbed line 151, `[ PASS ]` for both sequence tests at
  152-153, and `156 test(s), 2 failure(s)` at 164. The two failures are the documented
  Smart App Control blocks on `staged_proxy_stages_and_cleans_up` and
  `d3d11_proxy_exports`; CodeIntegrity 3077 events confirm the proxy/staged-DLL
  blocks for both the recorded and rerun executions.
- **Evidence hashes and fixture.** Test binary SHA-256
  `E6B383C8B0B54CE3AB4127BCFDDF40E585911ACCF41C7672A3EC3452FC3AF08E`; file
  hashes match `verification.txt` (`frame.txt` `A23D...`, `tests-output.txt`
  `1565...`, `manifests/draw_1.txt` `F860...`, `manifests/draw_2.txt`
  `CEBB...`); the fixture is 72,434,747 bytes; `draw_1/rtv_after.bin` and
  `draw_2/rtv_before.bin` are both 8,294,400 bytes and hash to
  `17705F08...3ED020`; the committed manifests match the fixture; cleanup left
  no sequence temp directories.

## Evidence assessment

What the evidence proves:

- The normal two-draw sequence replays both draws exactly and reports
  `frame-sequence-replayed` with zero final mismatched pixels.
- The perturbed-feed control changes draw 2's result: inverting the first
  replay's RGB before the handoff makes the final comparison fail on all
  2,073,600 pixels. A skipped/no-op/wrong-path feed would leave the copied
  captured before in place and still match, so the control is genuinely
  non-vacuous for the handoff.
- The validator/sequence reject an A/B/A multi-target frame and a missing-range
  frame before building a temp copy or replaying; the hermetic test runs
  without the GPU fixture.
- The test suite status is 156 tests with the same 2 SAC proxy-DLL failures;
  both sequence tests pass, and the opt-in test still reports `PASS` when the
  env var is absent.

What it does not prove:

- That draw 2's feed source is `replay.rendered_pixels` rather than the
  byte-identical captured after; that is code-inspected at
  `frame_sequence.cpp:213`. The control proves consumption of the written feed,
  not the provenance of the bytes.
- That the claimed 2,073,600 mismatch count is enforced by the test (L1).
- That `--validation` is clean or that a validation error gates sequence
  success (L2); the tested run uses `validation=false`.
- That the CLI's argument/conflict/exit-code/JSON behavior works end-to-end;
  `vultra_bench.exe` remains SAC-blocked and the test calls the library
  directly.
- That a multi-target rejection report is self-describing (L3); the fields are
  zeroed on that path.
- That the fixture is 18 MB (it is ~72 MB); K-064 is stale (L4).
- That the actual test adapter is recorded in the run output; RTX 5060 is
  inferred from the default selection order and the local Vulkan log, not
  printed by the test (L7).

The evidence is authentic, not fabricated: the rerun is line-for-line
identical, the hashes match, the fixture chain matches, the temp cleanup works,
and the two failures are the documented SAC blocks.

## Required fixes (Low severity)

1. **L1:** assert the claimed all-pixel perturbation result, e.g.
   `CHECK_EQ(perturbed.final_mismatched_pixels, 2073600u)`, or change the
   docs/commit wording to "nonzero mismatch".
2. **L2:** make `validation_clean` meaningful for the depth path (set it from
   the instance error count and include it in `success`), or remove/qualify the
   field and state that `--validation` is not a success gate; add
   `validation_error_count` to the sequence report if counts are claimed.
3. **L3:** populate `range_start/range_end`, `target_groups`, `chained_pairs`,
   `draw_count`, `gpu_index` and `validation_requested` before the group guard
   so a rejected multi-target report is auditable, and optionally copy
   `vulkan_gpu` from the per-draw replay.
4. **L4:** correct `KNOWN_ISSUES.md` K-064 from 18 MB to ~72 MB and from
   "the sequence test passes" to both sequence tests including the perturbed
   control; refresh `docs/GOAL_STATUS.md` wording while there.
5. **L5:** fix the `CMakeLists.txt` indentation and the
   `--draw-capture-dir` help text for the frame-directory form.

Accepted residual Lows (documented; not blocking this experimental increment):
the per-draw 1 GiB cap/total and reparse/TOCTOU behavior (L6); the CLI
exit-code/report code-inspection and the unreachable mismatch outcome (L7); and
the opt-in positive-path/hermeticity limitation (L8).

## Review limits

- Static review plus reruns of the existing test binary; no rebuild and no
  source/test/tracked-doc edits. This review file is the only repository file
  created.
- `vultra_bench.exe` was not executed (Smart App Control/Device Guard block);
  the CLI conflict guards, exit codes, JSON serialization, GPU selection and
  `--validation` behavior are code-inspected, not run.
- The `--validation` path was not executed; the validation finding (L2) is a
  code-inspection result plus the pre-existing depth-path behavior.
- One fixture, one title, one adapter. The adapter is inferred from the default
  GPU order and prior evidence, not printed by the sequence test.
- The test binary was linked at 14:46:38; the 14:46:41 bench log for the same
  build reports `d342f99-dirty` (2026-12-10T20:46:17Z), before commit `7264358`
  was created at 14:46:52. The working-tree content is the committed source,
  but the evidence is not a clean build at the commit hash. The test output
  includes the new tests and matches the committed source.
- The perturbed control was exercised only through the test binary; I did not
  run an independent harness or a fresh capture. The exact 2,073,600 count is
  observed in the evidence, not asserted by the test.

## Implementer response

The implementer accepts the verdict and applied the five Low corrections.

| Finding | Response |
|---|---|
| 1 | **Fixed.** The opt-in test now asserts `perturbed.final_mismatched_pixels == 2073600` exactly, not just `> 0`. |
| 2 | **Fixed.** The depth path sets `validation_error_count` and `validation_clean`; the sequence aggregates per-draw validation errors and requires `!validation || validation_clean` for success. The JSON carries `validation_requested`, `validation_clean`, `validation_error_count` and per-draw values. |
| 3 | **Fixed.** Range, target groups, chained pairs, draw count, GPU index and validation flags are populated before the multi-target guard, so a rejection report is auditable. |
| 4 | **Fixed.** K-064 now says ~72 MB, both sequence tests pass, and the perturbed-feed control is described. |
| 5 | **Fixed.** CMake indentation is corrected and the `--draw-capture-dir` help text mentions the range/sequence capture. |

Accepted residual Lows: the 1 GiB cap is per draw, recursive copy still follows
junctions and re-parses `frame.txt` without the validator's path checks,
`MakeTempDirectory` ignores creation failure, the CLI exit-code/JSON path is
code-inspected only (CLI remains SAC-blocked), and the adapter is inferred from
default selection order. The test binary was linked before the final commit, so
the evidence remains timing-based; the committed source matches the working
tree. Test status: 156 tests, 2 SAC proxy-DLL failures; both sequence tests
pass, including the exact 2,073,600-pixel perturbed control.

Post-review CLI execution: the sequence CLI later ran successfully with
`--validation` (build `2026-12-10T21:03:45Z 64b6dbf64eb4-dirty`), exit 0,
`frame-sequence-replayed`, final checksum `0xf2c6d30f04050f96`,
`validation_clean=true`, 0 errors. The proxy DLL remains Smart App
Control-blocked for new game capture. The exit-code/JSON path is therefore
executed, not just code-inspected.
