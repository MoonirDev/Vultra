# Independent review - T-137 two-draw Vulkan frame-sequence replay

Reviewer: Agent 10 (independent review)
Date: 2026-12-10

Scope: code commit `bd6ca40` ("Add Vulkan frame-sequence replay compositor":
`CMakeLists.txt`, `src/cli/main.cpp`, `src/translate/shader_probe.cpp`,
`src/include/vultra/translate/frame_sequence.hpp`,
`src/translate/frame_sequence.cpp`, `tests/vultra_tests.cpp`) and evidence/docs
commit `d342f99` ("Record two-draw Vulkan frame-sequence replay":
`TASKS.md` T-137, `PROJECT_STATE.md`, `BENCHMARKS.md`, `COMPATIBILITY.md`,
`KNOWN_ISSUES.md` K-064, `docs/GOAL_STATUS.md`, `CHANGELOG.md`, and
`docs/benchmarks/2026-12-10-frame-sequence-replay/`). Working tree at HEAD is
`d342f99`; source is unchanged from `bd6ca40`.

## Verdict: accept with required fixes

The sequence loop is coherent for the tested single-target, two-draw chain, and
the evidence is genuine: I reran the existing test binary with the recorded
fixture and reproduced the exact 155-test/2-failure output. The blocking issue
is evidence, not the write/read wiring. Because draw 1's replay matches exactly,
its rendered image is byte-identical to draw 1's captured `rtv_after.bin`,
which is byte-identical to draw 2's captured `rtv_before.bin`; replacing draw
2's copied before image with draw 1's output is therefore a content no-op. A
run that silently skipped the replacement, wrote to the wrong file, or fed the
captured after instead of the replay output would produce the same `match=1,
delta=0` result. The current evidence proves two sequential exact per-draw
replays, not that draw 2 consumed the first replay's output.

This is a **High-severity evidence/claim finding (H1)**, not a
source-correctness High. The code does write the previous output and the depth
path does read `rtv_before.bin`; a control test is needed to demonstrate
consumption. The new mode also ignores target groups (M1), and its only test is
opt-in, non-hermetic and reported as PASS when it does nothing (M2). Low
findings cover path/resource bounds, CLI/report details, and documentation
accuracy. No source/test/tracked documentation was edited; this review file is
the only created file.

## Method

- Static review of `git show bd6ca40`, `git show d342f99`, the current source,
  tests and docs. Line references are to `bd6ca40` source and `d342f99`
  docs/HEAD unless stated.
- Independent rerun of `build\bin\vultra_tests.exe` with
  `VULTRA_FRAME_SEQUENCE_TEST_DIR=%TEMP%\vultra-20mtd-seq`. The 162-line output
  was line-for-line identical to the committed `tests-output.txt`: 155 tests,
  2 failures, and the same sequence lines (`frame-sequence-replayed`, draw 1
  `game-draw-replayed` match=1 delta=0, draw 2
  `game-depth-background-replayed` match=1 delta=0).
- Recomputed the committed file SHA-256 values and the test-binary SHA-256
  (`AB4BB8EA...`); all match `verification.txt`/`run-summary.json`. The capture
  fixture is still present in `%TEMP%`; `draw_1/rtv_after.bin` and
  `draw_2/rtv_before.bin` both hash to
  `17705F08385870D0BF6B251476E2948A08BE0223559858B43ECECE2BC93ED020`.
- Confirmed the draw-1 manifest patch: the original
  `%TEMP%\vultra-20mtd-draw1-final\manifest.txt` omits `rtv_samples`; the
  synthetic and committed `manifests/draw_1.txt` add `rtv_samples=1`. The
  capture's `rtv_probe.txt` says `samples=1`, and the replay image is
  8,294,400 bytes, so the metadata correction is factual, not a pixel edit.
- Confirmed the two test failures are Smart App Control blocks, not assertion
  failures: CodeIntegrity event 3077 at 14:29:27-28 records blocks on
  `vultra_d3d11_proxy.dll` and a staged `d3d11.dll` loaded by
  `vultra_tests.exe`. This matches the documented environment.
- Measured the fixture size and checked for leftover sequence temp directories
  after the rerun (none). Tested `std::filesystem::copy` behavior separately in
  a throwaway `%TEMP%` directory with a directory junction; see L1.
- Did not run `vultra_bench.exe` (Smart App Control/Device Guard block); the
  CLI argument parsing, exit paths and JSON serialization are code-inspected
  only. The temp `sequence-output.txt` in the fixture shows the Device Guard
  block message from the attempted CLI run, matching the documentation.

## Findings

### H1 (new, High - evidence/claim) - the committed run cannot distinguish the composite from replaying draw 2 from its captured before

The sequence copies each draw directory first
(`src/translate/frame_sequence.cpp:120-135`), then, for every draw after the
first, replaces `target/rtv_before.bin` with `previous_pixels`
(`frame_sequence.cpp:136-142`). `previous_pixels` is set from the replay result
at `frame_sequence.cpp:163`. Draw 1's replay is exact (`match=1`, `delta=0`),
so its `rendered_pixels` equal draw 1's captured `rtv_after.bin`. The fixture
has draw 1 after == draw 2 before (SHA-256
`17705F08...3ED020`; `README.md:38-39`, `verification.txt:8-11`). The write is
therefore content-identical to the `rtv_before.bin` already present in the
copied draw 2 directory.

The test (`tests/vultra_tests.cpp:7328-7333`) checks `success`/`final_match`,
`draw_count`/`matched_draws`, the final mismatch count and final checksum
equality; it never inspects the bytes handed to draw 2. It would pass
unchanged if:

- the replacement at `frame_sequence.cpp:136-142` were removed or skipped, so
  draw 2 used its copied captured before;
- the write went to a different path and the copied captured before survived;
- `previous_pixels` were set from `draw.after` (the captured reference) rather
  than `replay.rendered_pixels`.

The depth path does consume the file when present: it reads `rtv_before.bin`
(`src/translate/shader_probe.cpp:2265`), size-checks it
(`shader_probe.cpp:2311-2315`) and uploads it before the draw
(`shader_probe.cpp:8018`). So the implementation is plausible and the ordering
is correct. But the committed run does not prove the feed; it proves that the
existing sprite and depth per-draw replays are still exact, which was already
established. The chain equality is necessary for a valid frame, and it is
exactly why this fixture cannot distinguish the two behaviors: for any exact
draw 1, the fed image equals the captured after, which must equal draw 2's
before. A second exact two-draw fixture would have the same problem. More
generally, for the single-target exact chains the new mode is intended to
support, every dispatched path folds `pixels_match` into `success`
(`shader_probe.cpp:6191-6195`, `6652`, `9445-9447`, `7260-7261`), so a
successful sequence run implies every intermediate rendered image equals its
captured after, which the validator requires to equal the next draw's before.
Under the current success semantics the replacement is redundant in every
successful single-target run; only a deliberately perturbed/control run (which
the sequence would currently classify as a failure) or a testable seam can
exercise it.

Required fix: add a non-vacuous control or a testable seam. For example, refactor
the sequence to accept an injectable replay function (or a test-only feed
override), run a fake draw 1 that returns known non-reference pixels, and
assert that the fake draw 2 receives those exact bytes and that a perturbed
feed changes draw 2's final result. Alternatively, run a negative control that
overwrites the intermediate with a sentinel and shows the final image no longer
matches the captured after (and, if possible, matches an independently
rendered draw 2 over the sentinel). Record that control in the evidence. Until
then, the docs should say "two exact per-draw replays with a content-identical
handoff; consumption is code-inspected but not demonstrated", not "first
two-draw Vulkan composite".

No source-correctness High: the write at `frame_sequence.cpp:136-142` and the
read at `shader_probe.cpp:2265` are present and ordered correctly.

### M1 (new, Medium - sequence soundness) - target groups are ignored and a validator-valid multi-group range can be fed across targets

`ValidateCapturedFrame` groups draws by format/extent/samples
(`src/translate/frame_capture.cpp:230-244`) and marks a frame valid when
`chained_pairs > 0` and `chain_mismatches == 0`
(`frame_capture.cpp:252-259`). It does not require one target group or that
every adjacent pair chains. A three-draw range A,B,A (or A,B,B) can therefore
return `valid=true` with `target_groups=2` and `chained_pairs=1`.

`RunCapturedFrameSequence` then feeds the immediately previous draw's rendered
pixels unconditionally (`frame_sequence.cpp:163`); it never reads
`frame.target_groups`, checks group identity, or requires
`frame.chained_pairs == entries.size() - 1`. For A,B,A it can write target A's
image into target B's `rtv_before.bin` and then B's image into A's. If the
intervening draw fully overwrites the target, the sequence can even report
success from cross-target state; otherwise it fails a capture the validator
called valid. The docs' "stable target identity not captured" caveat is honest,
but the new mode should fail closed rather than feed across groups.

Required fix: require `frame.target_groups == 1` and
`frame.chained_pairs == entries.size() - 1` before replaying (or implement
per-group previous images), and include `range`, `target_groups`,
`chained_pairs` and the grouping caveat in the sequence report. Even a single
metadata group does not prove one resource: the validator's key is only
format/extent/samples (`frame_capture.cpp:230-234`), and its own report says
different resources with the same shape are conflated
(`frame_capture.cpp:284-287`). The docs already disclose the stable-identity
limit; the sequence should at least fail closed on multiple groups and repeat
that caveat. The tested two-draw fixture has one group and one pair, so this is
not the tested case.

### M2 (new, Medium - test coverage/hermeticity) - the only test is opt-in, external and reports PASS when it does nothing

`frame_sequence_replays_opt_in_chain` returns immediately when
`VULTRA_FRAME_SEQUENCE_TEST_DIR` is absent (`tests/vultra_tests.cpp:7312-7315`).
The harness has no skip state; `main` prints `[ PASS ]` for every function that
returns without throwing (`tests/vultra_tests.cpp:7857-7875`). The default
155-test run therefore counts the test as a pass without executing any sequence
code. `README.md:73-74` calls this "skipped"; that is not the harness behavior.
The committed `tests-output.txt` is from a run where the environment was set
(lines 148-151), and my rerun reproduced it exactly, so the recorded run is
not fabricated. But a fresh checkout or CI has no way to reproduce it: the
fixture is an uncommitted ~72 MB `%TEMP%` tree, and the draw-1 manifest was
hand-edited for the fixture.

There is no unit test for the new function's parsing, temp copy, write
ordering, cleanup, invalid-capture path, failure propagation or JSON shape.
`frame_capture_validation_checks_rtv_chain` covers the validator, not the
sequence. The test also uses `validation=false` and does not identify the GPU,
so it does not exercise the CLI's `--validation` path or record the adapter.

Required fix: add a hermetic test for the sequence plumbing, preferably by
splitting the copy/write/feed logic behind an injectable replay function so a
small synthetic fixture can exercise it without a GPU. Make the opt-in test
report `[ SKIP ]` (or exclude it from the pass count) when the environment is
absent. Keep the real GPU chain as opt-in evidence, not the only test.

### L1 (new, Low - path/resource bounds and cleanup edges) - recursive copy follows reparse points and has no total cap

`frame_sequence.cpp:120-135` copies each draw directory recursively with
`overwrite_existing` and no cap on total bytes, file count or draw count. The
validator caps `frame.txt` at 1 MiB and each before/after image at 512 MiB
(`frame_capture.cpp:18-19`), but it does not bound extra files in the draw
directory or the total tree; the sequence copies those files too. A 162 MB
frame-range capture or a directory containing a large unrelated file would be
copied in full before any replay.

The validator rejects `dir` entries containing `..`, `:`, or a leading
separator (`frame_capture.cpp:142-147`), but it does not reject reparse points.
The sequence then re-parses `frame.txt` with its own parser
(`frame_sequence.cpp:51-91`) without repeating the path checks, so it relies on
the earlier validation (TOCTOU if the file changes). I tested MSVC
`std::filesystem::copy` with a directory junction: it materialized the junction
as a directory and copied the outside tree into the target. The copy target
stayed under the temp root in that test, but a junction in a draw directory can
make the tool copy an arbitrary outside tree (data/resource exposure). File
symlink behavior was not tested; symlink creation was unavailable in this
environment.

Normal cleanup works: the loop breaks on copy/write/replay failure and
`remove_all` runs at `frame_sequence.cpp:179-181`; I found no leftover
`vultra-frame-sequence-*` directories after the rerun. But `create_directories`
errors are ignored (`frame_sequence.cpp:38-49`), `remove_all` errors are ignored,
and an exception or process kill leaves the copied capture tree in `%TEMP%`.
The temp name is PID + steady-clock microseconds; collision is unlikely but not
handled.

Memory is bounded for this design: `previous_pixels` retains one rendered image,
`result.draws` retains no pixels, and the new `rendered_pixels` assignments
(`shader_probe.cpp:6160`, `6636`, `9429`, `10163`, `10880`) add one image copy
per replay. That is an offline cost, not a hot-path leak. The user-facing risk
is the unbounded recursive copy, not the pixel vector.

Required fix: use the validated entries instead of re-reading `frame.txt`,
reject reparse points or canonicalize/contain the source tree, cap total copied
bytes/file count/draw count, and check create/remove errors or use an RAII temp
guard. Low for a local CLI on user-selected captures; Medium if capture
directories are ever treated as untrusted input.

### L2 (new, Low - CLI/report/validation) - conflict guard is incomplete, multiple GPUs are silently narrowed, and validation is not aggregated

`main.cpp:1610-1629` builds `translation_mode` without
`translation_frame_sequence` (and without `translation_frame_validate`).
Consequently `--translation-frame-sequence --benchmark`, `--list-gpus` or a
bridge/presentation mode passes the "translation modes cannot be combined with
other modes" guard; the sequence block at `main.cpp:2043-2071` runs and returns
before those modes. The `translation_mode_count` guard
(`main.cpp:1638-1673`) does catch two translation modes, and the
`--draw-capture-dir` requirement (`main.cpp:1543-1546`) is correct. This is the
same `translation_mode` gap the T-136 review asked to close for frame-validate;
it remains for both modes.

`--gpus 0,1` silently uses the first index (`main.cpp:2044-2047`), unlike the
depth replay's explicit "at most one" rejection. Invalid captures and replay
failures both return 3 (`main.cpp:2067-2069`), while `--translation-frame-validate`
returns 2 for an invalid capture; the distinction is not documented. The JSON
shape (`frame_sequence.cpp:184-226`) includes success/outcome/error,
draw_count/matched_draws, final fields, per-draw fields and a good
`sequence_caveat`, but it has no `range`, `target_groups`, `chained_pairs`,
validation enabled/clean/error count, or GPU name, so the report cannot show
the M1 grouping or the validation state.

The sequence passes `validation` through to the per-draw replay, but success
does not check `replay.validation_clean` or `validation_error_count`. The depth
path's non-control success condition is only pipeline/render/pixels_match
(`shader_probe.cpp:9445-9450`); it records the error count at
`shader_probe.cpp:9470` but does not gate on it. Therefore a
`--translation-frame-sequence --validation` run can report success despite
Vulkan validation errors in the depth draw. This is a pre-existing depth-path
issue that the new sequence exposes. The tested run uses `validation=false`,
so it is not covered by evidence.

Required fix: add both frame modes to `translation_mode`, reject or document
multiple `--gpus` indices, decide and document the invalid-capture exit code,
aggregate validation cleanliness and counts into success and JSON, and add the
range/group audit fields. The CLI mode itself remains unexecuted because of the
SAC block; these are code-inspection findings.

### L3 (new, Low - documentation accuracy and evidence metadata)

- The "18 MB" figure is wrong for the two-draw fixture. The measured
  `%TEMP%\vultra-20mtd-seq` tree is 72,434,747 bytes: draw 1 is 17,771,313
  bytes, draw 2 is 54,663,206 bytes, and the four RTV files alone are
  33,177,600 bytes. The 18 MB figure describes draw 1 only.
  `README.md:45/88`, `KNOWN_ISSUES.md:984-992` and `run-summary.json:59` should
  say ~72 MB or break it down. The "not committed" statement is true.
- `README.md:73-74` says the full suite without the opt-in environment is
  "155 tests with the sequence test skipped"; the harness prints
  `[ PASS ]`, not a skip. The recorded run did execute (lines 148-151), but the
  default-suite wording should match the harness.
- `COMPATIBILITY.md:47` says the opt-in test replayed a "20MTD sprite then
  depth-background chain" without saying the frame directory is synthetic from
  two separate single-draw captures and that the draw-1 manifest was edited.
  `README.md:31-43`, `run-environment.txt:7-23` and K-064 do disclose this;
  add a short clause to the compatibility row so the row is self-contained.
- `README.md:11-12` ("It is the first two-draw Vulkan composite") overclaims
  the demonstrated result until H1 is addressed. Use "first two-draw sequence
  with a content-identical handoff" or state the feed is not yet controlled.
- The adapter/driver is not recorded anywhere in the evidence.
  `run-summary.json` says `one_adapter: true`, but the test invokes the
  sequence with `gpu_index = -1`, the test output does not print the GPU, and
  `FrameSequenceToJson` has no GPU field. "One adapter" is an assertion, not a
  captured environment detail. The test output also prints per-draw
  match/delta/mismatch counts but not the final FNV checksum values; the
  committed evidence records the SHA-256 chain, while the replay checksum
  equality exists only as the test's assertion.
- `CMakeLists.txt:449` adds `frame_sequence.cpp` without the surrounding
  two-space indentation. The `--draw-capture-dir` help text
  (`main.cpp:166-170`) describes a single-draw capture directory; the frame
  sequence expects a frame directory with `frame.txt` (pre-existing wording,
  but now more visible).
- The 155/2 status itself is accurate. I counted 155 registered
  `VULTRA_TEST` entries, reran 155/2, and confirmed the two failures are
  CodeIntegrity 3077 blocks on the proxy DLLs. `PROJECT_STATE.md:69/94`,
  K-064 and the benchmark README name the two failures correctly.

## Verified-correct points

- The frame validation precondition is enforced before any copy or replay
  (`frame_sequence.cpp:100-105`). An invalid frame returns
  `unsupported-capture` with the validator error and creates no temp tree.
- `frame.txt` is parsed after validation; entries carry the frame ordinal and
  directory, and the sequence uses the frame ordinal for the temp target name
  (`frame_sequence.cpp:106-124`). The validator already checks range/count,
  contiguous ordinals, `rtv_ok`, before/after presence and size, and the
  pixel chain (`frame_capture.cpp:93-261`).
- The first draw uses its copied captured before; each later draw has its
  copied before replaced before the replay starts (`frame_sequence.cpp:136-143`).
  A copy or write failure sets `setup-failed` and breaks before the replay; the
  copy error names the draw ordinal, while the write error is generic. Neither
  continues with stale data.
- The per-draw loop checks both `replay.success` and
  `!replay.rendered_pixels.empty()` (`frame_sequence.cpp:156-161`). A failed or
  image-less intermediate draw breaks the loop, so no later draw consumes
  stale `previous_pixels`.
- The final fields are taken from the last attempted draw
  (`frame_sequence.cpp:165-172`), and success requires every frame entry to
  have been replayed plus the final match (`frame_sequence.cpp:173-174`).
  For the current dispatched paths, `success` includes `pixels_match`
  (generic Unity `shader_probe.cpp:6191-6195`; color `6652`; depth `9445-9447`;
  aperture `7260-7261`), so an intermediate mismatch also breaks the loop. The
  `frame-sequence-mismatch` branch at `frame_sequence.cpp:175-178` is effectively
  dead because `result.outcome` is initialized to `"frame-sequence-replay"` at
  `frame_sequence.cpp:99`; it is a harmless code smell, not a new defect.
- The depth replay reads and size-checks `rtv_before.bin`
  (`shader_probe.cpp:2265`, `2311-2315`) and uploads it to the color image
  (`shader_probe.cpp:8018`), so the feed is consumed when present.
- Cleanup runs on every exit after the temp root is created
  (`frame_sequence.cpp:179-181`). Copy, write and replay failures all reach
  this cleanup; I found no leftover sequence temp directories after the rerun.
- The CLI requires `--draw-capture-dir` for the new mode
  (`main.cpp:1543-1546`), counts the mode in the multi-translation-mode guard
  (`main.cpp:1638-1673`) and writes the JSON report with a non-zero exit on
  failure (`main.cpp:2050-2071`). The `--scan-steam` and `--scheduler-plan`
  guards include the new mode (`main.cpp:1376`, `2610`).
- The opt-in test's checks are meaningful for what they assert: both draws
  succeeded and matched, the final mismatch count is zero, and the final
  checksums agree (`tests/vultra_tests.cpp:7328-7333`). It correctly uses
  `CHECK`, so a missing render/mismatch fails the test.
- The recorded test run is authentic: the 162-line output is identical to my
  rerun, the test binary SHA-256 matches, the committed evidence-file hashes
  match, and the draw-1/draw-2 chain hash equality is confirmed. The two
  failures are the documented SAC blocks, confirmed by CodeIntegrity 3077.
- The draw-1 `rtv_samples=1` patch is a factual metadata correction: the
  original capture omits the field, the probe says `samples=1`, and the replay
  image is 8,294,400 bytes. The README/run-environment disclose the edit; this
  is not a hidden pixel change.
- The documentation repeatedly states the important limitations: host-memory
  intermediate, not full-frame, no clears/copies/resolves/stable target
  identity, captured-state replay, bench CLI blocked, captures from an earlier
  session, and binaries not committed. The `sequence_caveat` in the JSON says
  the same. Those caveats are accurate; H1 is about the additional "composite"
  claim, not the stated limits.

## Evidence assessment

What the committed evidence proves:

- `ValidateCapturedFrame` accepts this two-draw fixture; the frame and
  per-draw manifests are internally consistent and the chain bytes are equal.
- The sprite draw and the depth-background draw each replay exactly through the
  existing per-draw Vulkan paths, with `max_delta=0` and zero mismatched
  pixels.
- `RunCapturedFrameSequence` executes end-to-end on the fixture, copies the
  captures to temp, replays both draws, reports `frame-sequence-replayed`, and
  cleans up the temp tree.
- The test suite status is 155/2, and the two failures are the documented SAC
  proxy-DLL blocks.

What it does not prove:

- That draw 2 consumed draw 1's *replay* output. The fed bytes are identical to
  the captured before already present in draw 2's copied directory, so the run
  is consistent with a no-op feed, a wrong-path write, or feeding the captured
  after. This is H1.
- That the sequence behaves correctly for a multi-target or partially chained
  frame. The validator can accept such frames; the sequence feeds across
  groups. This is M1.
- That the default test suite exercises the feature. The opt-in test returns
  PASS without the external fixture; the only executed run depends on
  uncommitted `%TEMP%` captures. This is M2.
- That the CLI mode, its conflict guard, its exit codes, its JSON serialization
  or its `--validation` behavior work. `vultra_bench.exe` remains blocked; the
  test calls the library function directly.

The evidence is authentic, not fabricated: the rerun, hashes and SAC events
agree. The defect is that the central new claim is not discriminated by the
test. A valid exact chain has the property that draw 1's rendered output equals
its captured after equals draw 2's captured before; therefore a second exact
fixture alone cannot prove the feed. A perturbed-feed control or an injectable
replay seam is required.

## Required fixes before T-137 is accepted as complete

1. **H1:** add and record a non-vacuous feed control (perturbed intermediate or
   injectable replay sink) showing draw 2 consumes draw 1's replay output, or a
   unit test that asserts the exact bytes handed to draw 2. Until then, remove
   or qualify the "composite" claim in README/GOAL_STATUS/COMPATIBILITY and
   describe the run as two exact replays with a content-identical handoff.
2. **M1:** require a single target group and full chaining
   (`target_groups == 1`, `chained_pairs == draw_count - 1`) before replay, or
   implement per-group previous images; expose range/groups/pairs in the
   sequence result and JSON.
3. **M2:** add a hermetic test for the sequence plumbing and failure paths, and
   make the opt-in test report SKIP or be excluded from the pass count when
   `VULTRA_FRAME_SEQUENCE_TEST_DIR` is absent. Keep the GPU chain as opt-in
   evidence.
4. **L1:** use the validated entries instead of re-reading `frame.txt`, reject
   reparse points or contain the source tree, cap total copied bytes/file
   count/draw count, and make temp cleanup error-checked/RAII.
5. **L2:** add `translation_frame_sequence` (and `translation_frame_validate`)
   to the `translation_mode` conflict guard; reject or document multiple
   `--gpus`; decide the invalid-capture exit code; aggregate validation
   cleanliness/counts; add range/group/validation/GPU fields to the JSON.
6. **L3:** correct the 18 MB figure to ~72 MB or break it down; fix the
   "skipped" wording; add the synthetic/separate-capture/manifest-edit clause
   to `COMPATIBILITY.md:47`; record the adapter/driver; fix the CMake
   indentation and the `--draw-capture-dir` help text.

## Review limits

- Static review plus an independent rerun of the existing test binary; no
  rebuild and no source/test/tracked-doc edits. The only repository file created
  is this review.
- `vultra_bench.exe` was not executed; the CLI argument parsing, exit codes,
  JSON writing and `--validation` behavior are code-inspected, not run.
- I did not implement or run a perturbed-feed control; H1 follows from the
  byte-identity of draw 1 after and draw 2 before and from the code path. A
  future control should be run on the same adapter as the recorded chain.
- I did not independently recompute the replay pixels; I relied on the test's
  comparison plus the SHA-256 chain hashes. The test's comparison code is part
  of the reviewed source.
- One title, two draws, one adapter. The actual sequence was not run against a
  multi-target frame or a reparse-point capture; a standalone copy test with a
  directory junction was run (L1). File symlinks, process-crash temp leaks and
  GPU/driver variation were not exercised. The captures are external and not
  committed; the adapter name is not recorded in the evidence.
- The two SAC failures were confirmed from CodeIntegrity events and the test
  output, not by debugging the proxy tests.

## Implementer response

The implementer accepts the verdict and applied the required fixes.

| Finding | Response |
|---|---|
| H1 | **Fixed.** `RunCapturedFrameSequence` now takes a test-only `perturb_intermediate` flag. The opt-in test runs the normal sequence (both draws exact) and a perturbed sequence that inverts the first replay's RGB before writing draw 2's `rtv_before`. Draw 2's final comparison fails on all 2,073,600 pixels (`final_match=0`, `mismatched=2073600`), proving draw 2 consumes the first replay's output rather than a captured-before no-op. The normal run still matches. |
| M1 | **Fixed.** The sequence requires `target_groups == 1` and `chained_pairs + 1 == draw_count`; A/B/A or any multi-target frame is rejected before replay. A hermetic test covers a three-draw A/B/A frame and the missing-range case. |
| M2 | **Partially fixed.** A hermetic `frame_sequence_rejects_invalid_or_multi_target` test covers the validation and target-group rejection paths without Vulkan. The positive GPU test remains opt-in via `VULTRA_FRAME_SEQUENCE_TEST_DIR`; without it the test returns early and the harness reports a pass (it has no separate skip status), which the README now states. The ~72 MB fixture remains uncommitted and the draw-1 manifest still needs the `rtv_samples=1` metadata patch. |
| Lows | **Fixed or documented.** `translation_mode` now includes both frame modes; multiple `--gpus` is rejected; unsupported/setup failures exit 2 and mismatches exit 3; the JSON carries range, target groups, chained pairs, validation requested/clean, GPU index and perturbed-feed state; per-draw validation is aggregated; the sequence copy is capped at 1 GiB; the temp directory is cleaned with an RAII guard; the docs use ~72 MB, the skip wording, the separate-capture/manifest-edit context and the RTX 5060 adapter. Recursive junction following remains a Low residual; the 1 GiB cap bounds the copy. |

The CLI remains Smart App Control-blocked (Device Guard exit 4551); the opt-in
test harness executes the same function. Test status: 156 tests, 2 failures
(both SAC proxy-DLL blocks); both sequence tests pass, including the perturbed
control.
