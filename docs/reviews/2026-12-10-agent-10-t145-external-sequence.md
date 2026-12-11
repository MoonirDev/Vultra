# Independent review - T-145 external-backend frame-sequence replay

Reviewer: Agent 10 (independent review)
Date: 2026-12-10
Scope: commit `dde36e1` (`Thread the external DXBC backend through frame-sequence
replay`), covering `src/cli/main.cpp`,
`src/include/vultra/translate/frame_sequence.hpp`,
`src/translate/frame_sequence.cpp` and `tests/vultra_tests.cpp`; commit
`6e34c20` (`Record T-145 external-backend sequence plumbing as source-only`),
covering `ARCHITECTURE.md`, `CHANGELOG.md`, `COMPATIBILITY.md`, `DECISIONS.md`,
`KNOWN_ISSUES.md`, `PROJECT_STATE.md`, `TASKS.md` and `docs/GOAL_STATUS.md`.
HEAD is `6e34c20`; the working tree was clean before this review file, which is
the only file I created.

Context: T-143 image export is accepted; T-144 draw-log IDs are accepted as
source-only. T-145 threads the existing external DXBC draw path through the
frame-sequence replay and its CLI. The test/bench binaries are Smart App
Control-blocked (Device Guard 4551), so this is a static, source-only review. I
did not execute `vultra_tests`, `vultra_bench`, a capture, Vulkan or the
external `dxbc-spirv` wrapper, and I did not attempt a Smart App Control
workaround.

Method: diff review of both commits; line-by-line inspection of
`RunCapturedFrameSequence`, `FrameSequenceToJson`, the sequence CLI validation
and dispatch, `RunCapturedDrawReplay`, `LoadShaderFromInventory`, and the
specialized depth/sprite/color replay entry points; cross-check of the opt-in
test against the documented T-137 fixture and the planned 2593-2602 live
target; review of the ADR-062 addendum and all status/known-issues wording. No
source, tests or tracked documentation were modified.

## Verdict: accept with required fixes

The parameter plumbing is correct, the CLI validation matrix is coherent, and
the source-only status is honest about execution. Two issues must be fixed
before T-145 can be accepted as source-complete:

1. The only proposed external-sequence success path is not replayable with the
   documented T-137 fixture, and the planned 2593-2602 target is rejected by
   the per-draw external gate before translation. The test/docs therefore
   overstate what this change validates (H1).
2. The new per-draw `translator` JSON field is empty for the hand-written
   depth/sprite/color paths because `RunCapturedDrawReplay` discards the
   translator when it returns a specialized replay result (M1).

The sequence failure path, image-export handling, shader-directory UTF-8
handling and inventory lookup are correct. Runtime verification remains
outstanding and must not be claimed until the binaries can run.

## Required fixes

- **R1 (from H1) - Make the external success test and the live-target plan
  match the actual per-draw capability.** Either use a sequence fixture whose
  every draw is the supported textured Unity pair and has a matching inventory,
  or change the `VULTRA_FRAME_SEQUENCE_SHADER_DIR` branch to expect the mixed
  chain to fail at the depth-background draw and remove the unconditional
  `external.success` check. If the 2593-2602 `0x09bb.../0x9ca6...` target
  remains the goal, record the required per-draw generalization (hash gate plus
  pipeline/descriptor support) as explicit follow-up work; threading the flag
  alone cannot replay it.
- **R2 (from H1) - Correct the capability wording.** `TASKS.md:160`, the
  planned-target note at `TASKS.md:212-217`, the 806-810 assessment README at
  `docs/benchmarks/2026-12-10-live-806-810-assessment/README.md:84-93`, K-071,
  the sequence caveat and the ARCHITECTURE paragraph should state that the
  external sequence path currently supports only the textured Unity per-draw
  path, and that the 2593-2602 target is blocked on per-draw support, not just
  on Smart App Control.
- **R3 (from M1) - Preserve the translator on specialized replay returns.**
  Propagate `translator` (and `shader_dir`, for consistency) from
  `RunCapturedDrawReplay`'s local result into the result returned by
  `RunCapturedDepthBackgroundReplay`, `RunCapturedApertureSpriteReplay` and
  `RunCapturedColorDrawReplay`, or set the field in each specialized function.
  Add source-only assertions for `hand-written`/`external-backend` and for the
  new JSON fields.

## Findings by severity

### High

#### H1 - The external success test and the planned 2593-2602 target are not replayable through the current per-draw external gate

The sequence plumbing faithfully forwards `external_backend`, but
`RunCapturedDrawReplay` is not a general inventory-backed replay:

- With `external_backend=true`, it rejects depth-background, Aperture sprite and
  color captures before dispatch: "external draw replay currently supports the
  textured Unity draw only" (`src/translate/shader_probe.cpp:5981-5988`).
- On the remaining generic path, it rejects every captured VS/PS pair except
  the hardcoded Unity pair `0x6ac4a20eccdabf3f`/`0x376df559ebf1cde2`
  (`src/translate/shader_probe.cpp:6049-6055`) before the external translation
  branch at `:6086-6124`. Loading DXBC from the inventory does not relax that
  gate.

The documented opt-in sequence fixture is draw 1 Unity sprite
(`0x6ac4...`/`0x376d...`) followed by draw 2 depth-background
(`0x9d5a...`/`0xd8e9...`) (`docs/benchmarks/2026-12-10-frame-sequence-replay/README.md:34-37`;
also T-137 in `TASKS.md:152`). Therefore the optional branch at
`tests/vultra_tests.cpp:7715-7731` cannot succeed with the fixture the test is
documented against: draw 1 can use the external Unity path, but draw 2 is
rejected at `shader_probe.cpp:5981-5988`, the sequence wraps that as
`replay-failed` (`frame_sequence.cpp:531-536`), and `CHECK(external.success)` at
`tests/vultra_tests.cpp:7728` fails as soon as
`VULTRA_FRAME_SEQUENCE_SHADER_DIR` is set.

The same gate blocks the planned live target. `TASKS.md:212-217` and
`docs/benchmarks/2026-12-10-live-806-810-assessment/README.md:84-93` describe a
9-draw run using `vs=0x09bbfd619056e9af ps=0x9ca60359f206f3ed` and say the
external backend is the intended replay path because the inventory has
`shader_12_vs.dxbc`/`shader_13_ps.dxbc`. Those hashes are not the hardcoded
Unity pair, so every draw would be rejected before the external branch —
`unsupported-shaders` on the generic path at `shader_probe.cpp:6051-6054`, or
the specialized-capture guard at `:5981-5988` — regardless of the inventory and
regardless of whether Smart App Control lifts. The external draw evidence itself is limited
to one Unity draw with the captured cb0/cb1/cb2 layout
(`docs/benchmarks/2026-12-09-t132-external-draw-replay/README.md:98-105`), so
this is a capability gap, not merely an untested branch.

Impact: T-145's only proposed success validation cannot pass as written, and
the stated live target cannot be reached by threading the existing flags. The
"source-only/unexecuted" status is honest about execution, but the capability
wording is not. This is a required docs/test correction; if the target is to be
replayed rather than retargeted, it also requires new per-draw external work.

### Medium

#### M1 - Per-draw `translator` is dropped for specialized hand-written replay paths

`RunCapturedDrawReplay` sets `result.translator` before any early return
(`src/translate/shader_probe.cpp:5963`), so the missing-directory and
unsupported-capture failures retain the attempted translator. However, the
depth/aperture/color branches return a *different* result object from
`RunCapturedDepthBackgroundReplay` (`:5998`),
`RunCapturedApertureSpriteReplay` (`:6008`) or `RunCapturedColorDrawReplay`
(`:6017`). Those functions do not set `translator` anywhere (the only
assignments in `shader_probe.cpp` are the game-probe assignment at `:5360` and
the generic draw assignment at `:5963`).

The sequence copies `replay.translator` at `src/translate/frame_sequence.cpp:515`
and serializes it at `:648`, so for the T-137 mixed chain draw 1 reports
`hand-written` but draw 2 reports an empty string even though it replayed
through the hand-written depth path. That contradicts the T-145 claim that JSON
carries a per-draw translator for both hand-written and external paths.
`FrameSequenceDrawResult.translator` is otherwise correctly defaulted and
copied. Fix as R3.

### Low

#### L1 - A per-draw `setup-failed` is flattened into a root `replay-failed`

An empty shader directory makes `RunCapturedDrawReplay` return `setup-failed`
(`src/translate/shader_probe.cpp:5971-5974`), but the sequence maps every
per-draw failure to `replay-failed` (`src/translate/frame_sequence.cpp:531-536`).
The inner error text is preserved, so the test's
`error.find("draw-replay-shader-dir")` check passes, and this is the behavior
the new test asserts (`tests/vultra_tests.cpp:7710-7713`). The practical cost is
that the CLI exits 3 (runtime replay failure) rather than 2 (setup/unsupported)
when the inventory is missing or invalid at replay time (the empty-directory
case cannot be produced through the CLI because the validation rejects it), and
the root JSON no longer distinguishes the two classes. This is a reporting nuance, not a correctness defect; document it
or special-case `setup-failed`/`unsupported-shaders` if callers need the
distinction.

#### L2 - `translator` is populated even when no translation was attempted

Because the field is set at the top of `RunCapturedDrawReplay`, a draw that
fails on the missing-directory guard or on an unsupported capture type still
reports `translator="external-backend"`. The draw's `outcome`/`error` remain
authoritative, so this is acceptable if the field is understood as the
*attempted* path; the JSON caveat or a consumer note could say so.

#### L3 - Sequence caveat and ARCHITECTURE wording omit the textured-Unity limit

The JSON caveat says "the optional external backend translates captured DXBC
from shader_dir" (`src/translate/frame_sequence.cpp:633-641`) and ARCHITECTURE
says it translates "captured DXBC from an inventory instead of the hand-written
shader paths" (`ARCHITECTURE.md:441-443`). Both are true only for the supported
textured Unity draw. Qualify them as part of R2.

#### L4 - The new logic has no default-run test and no direct JSON/CLI assertions

The only new test code is inside `frame_sequence_replays_opt_in_chain`
(`tests/vultra_tests.cpp:7681-7732`), which returns immediately unless
`VULTRA_FRAME_SEQUENCE_TEST_DIR` is set. Even inside the opt-in test, the new
branch checks `external.external_backend` (a stored flag, true by construction)
and `external.success`, but never asserts the translator value, the per-draw
outcomes, or that `FrameSequenceToJson` emits `external_backend`, `shader_dir`
and per-draw `translator`. A GPU-free synthetic `FrameSequenceToJson` test
would cover the serialization contract even while the binaries are blocked.
The CLI validation matrix is source-correct but also untested.

#### L5 - `shader_dir` UTF-8 is correct; capture-directory narrow paths remain a pre-existing caveat

The CLI stores `--draw-replay-shader-dir` as UTF-8 (argv is converted with
`Utf8FromWide` at `src/cli/main.cpp:746`), the sequence stores and forwards the
same string, and `LoadShaderFromInventory` converts it with
`platform::WideFromUtf8` (`src/translate/shader_probe.cpp:5830-5835`), so a
non-ASCII inventory path is handled correctly. The copied temp draw directories
do not need to contain the inventory, and the inventory is read from the
original `shader_dir`, so the copy does not break lookup. Separately, the
sequence still builds `std::filesystem::path base(capture_dir)` from UTF-8 bytes
(`src/translate/frame_sequence.cpp:288`) and calls `target.string()` when
invoking the per-draw replay (`:509`); a non-ASCII capture or temp path can be
misinterpreted. That is pre-existing sequence behavior, not a T-145 regression,
but it is adjacent to the UTF-8 review question and should be tracked if
non-ASCII capture paths matter.

## Verified-correct points

1. **Header, implementation and CLI parameter order are consistent.**
   `RunCapturedFrameSequence` appends `shader_dir` and `external_backend` with
   defaults after `image_path` (`frame_sequence.hpp:65-68`), the definition
   matches (`frame_sequence.cpp:257-260`), and the CLI passes
   `frame_sequence_image, draw_replay_shader_dir, draw_replay_external` in that
   order (`src/cli/main.cpp:2066-2069`).

2. **The per-draw call passes the new arguments in the correct positions.**
   `RunCapturedDrawReplay(target.string(), validation, false, false, false,
   gpu_index, shader_dir, external_backend)` (`frame_sequence.cpp:508-510`)
   matches the declaration `(capture_dir, validation, control,
   perturb_texture, perturb_ubo, gpu_index, shader_dir, external_backend)`
   (`shader_probe.hpp:260-266`). The sequence stores both values in its result
   (`frame_sequence.cpp:265-266`) and copies `replay.translator` into each draw
   (`:515`).

3. **The JSON root fields and per-draw field are emitted.**
   `external_backend` and `shader_dir` are written at
   `frame_sequence.cpp:609-610`, the caveat mentions the external backend at
   `:633-641`, and each draw writes `translator` at `:648`. The schema version
   stays 1; adding fields is backward compatible. The value gap for specialized
   paths is M1, not a missing emission.

4. **The CLI validation matrix is coherent and does not regress draw/live-shared
   modes.** `--draw-replay-external-backend` is accepted only with draw,
   sequence or live-shared (`main.cpp:1452-1456`); it requires a non-empty
   shader directory in all three modes (`:1457-1462`); a shader directory
   without the external flag is still rejected (`:1463-1466`); external plus
   control/perturbation is rejected (`:1467-1471`); sequence plus
   `--draw-replay-control` is rejected by the existing requires-one-of check
   (`:1567-1574`), and sequence plus texture/UBO perturbation is rejected by
   the draw-replay-only checks (`:1583-1590`). The mode-count guard still
   prevents combining sequence with another translation mode (`:1684-1687`),
   sequence still requires `--draw-capture-dir` (`:1555-1558`), and sequence
   still accepts at most one GPU (`:2058-2061`). The newly extended error
   message and usage text list sequence correctly
   (`src/cli/main.cpp:98`, `:168`, `:1454`).

5. **The empty-shader-directory test expectation is correct.**
   `RunCapturedDrawReplay` returns `setup-failed` with the
   "external draw replay requires --draw-replay-shader-dir <dir>" text
   (`shader_probe.cpp:5971-5974`); the sequence wraps it as `replay-failed` and
   includes that text (`frame_sequence.cpp:531-536`). The test's
   `!success`/`replay-failed`/substring checks at
   `tests/vultra_tests.cpp:7710-7713` match the source. The sequence does not
   validate the inventory up front, so the failure is reported on the first
   draw rather than at sequence setup; that is the L1 nuance.

6. **The optional success branch is gated and does not run by default.**
   It only runs when `VULTRA_FRAME_SEQUENCE_SHADER_DIR` is set and non-empty
   (`tests/vultra_tests.cpp:7715-7717`), and the enclosing test itself returns
   early without `VULTRA_FRAME_SEQUENCE_TEST_DIR` (`:7684-7685`). The gating is
   correct; the branch's expected success is H1.

7. **External failures mid-sequence fail closed and do not export an earlier
   image.** The loop pushes each attempted draw, then breaks on a failed replay
   (`frame_sequence.cpp:511-536`). `final_pixels` is overwritten with the last
   attempted draw's pixels, never left at an earlier draw (`:527-530`). If the
   failing draw did not reach the end of the entry list, the draw count is
   short and no image is exported (`:550-554`); if the final draw produced no
   pixels, `image_error="final draw produced no replay image"` (`:558-559`);
   the BMP path is only reached with the final draw's own pixels
   (`:560-579`). This matches the accepted T-143 behavior. A later external
   failure after earlier successes therefore cannot silently export an earlier
   frame.

8. **Copied temp directories can still find the external inventory.**
   `shader_dir` is forwarded unchanged to every per-draw call; it is not
   expected to live under the copied capture directory. Each copied manifest
   retains the original VS/PS hashes, and the inventory lookup is by those
   hashes from the original `shader_dir`, so the copy does not invalidate
   lookup. The code does not mutate the manifest or the shader binaries during
   the copy.

9. **Source-only status is honest about execution.** `TASKS.md:160`,
   `PROJECT_STATE.md:102`, `COMPATIBILITY.md:54`, `KNOWN_ISSUES.md:1001-1011`,
   `CHANGELOG.md:1875-1884` and `docs/GOAL_STATUS.md:143-148` state that the
   test/bench binaries are Smart App Control-blocked, that the 2593-2602
   capture produced no files, and that no execution or pass count is claimed.
   The DECISIONS addendum (`DECISIONS.md:1085`) explicitly limits the external
   path to an alternative per-draw translation path rather than arbitrary
   shader coverage. The "build compiles" statement is a build claim from the
   commit context; I did not rebuild or link, so I cannot independently confirm
   it, but it is not a test-execution claim. The capability wording is the
   remaining honesty issue in H1/R2.

## Question-by-question summary

1. **Is the parameter plumbing correct end-to-end?** Yes. Defaults and
   definition match, the CLI call order is correct, and the per-draw call
   supplies `shader_dir`/`external_backend` in the declared 7th/8th positions.
   The result fields are stored and serialized. The only translator value gap
   is M1, on specialized replay returns.
2. **Does CLI validation allow sequence mode without breaking draw/live-shared
   modes?** Yes. External without a shader directory, shader directory without
   external, external plus control/perturbation, sequence plus
   control/perturbation, and sequence combined with another translation mode
   are all rejected. Draw and live-shared retain their previous rules. The
   checks are source-correct but have no dedicated test (L4).
3. **Are the JSON fields and per-draw translator correct?** The root
   `external_backend`/`shader_dir` fields and the per-draw
   `translator` emission are correct. The translator is populated for the
   generic textured path (both hand-written and external attempts) but is lost
   for specialized hand-written depth/sprite/color returns (M1).
4. **Is the opt-in test correct?** The empty-shader-directory case is correct;
   the sequence wraps the per-draw `setup-failed` as `replay-failed` and
   preserves the shader-dir text. The optional success branch is correctly
   gated and does not run by default, but it is not runnable against the
   documented T-137 mixed fixture and its unconditional success check is H1.
5. **Any High/Medium finding?** Yes: H1 (external success test/live target
   versus the Unity-only per-draw gate) and M1 (translator dropped for
   specialized paths). Mid-sequence failure handling, image export, shader-dir
   UTF-8 handling and inventory lookup are correct. The copied temp directories
   do not need to carry the inventory. The pre-existing narrow capture-dir
   handling is a Low caveat (L5).
6. **Is the source-only status honest?** The execution status is honest: no
   test/bench run, pass count or live capture is claimed, and the SAC block is
   stated. The "build compiles" claim is unverified by this review. The
   capability description overstates the success path and the 2593-2602 target
   (H1), so the wording needs R2.

## Evidence assessment (source-only)

- No binaries were executed: `vultra_tests`, `vultra_bench`, the capture proxy,
  the external `dxbc-spirv` wrapper and Vulkan were not invoked. The test/bench
  binaries are Smart App Control-blocked; I did not attempt a workaround.
- No build or link was performed by this review. The statement that the code
  compiles is taken from the commit context and the status documents; it is not
  independently verified here.
- The optional external success branch was not run. The conclusion that it
  fails with the documented fixture is a source-level deduction from the
  fixture description (`docs/benchmarks/2026-12-10-frame-sequence-replay/README.md:34-37`),
  the external rejection branch (`shader_probe.cpp:5981-5988`) and the test's
  unconditional `CHECK(external.success)` (`tests/vultra_tests.cpp:7728`). If a
  different Unity-only fixture were supplied through the same environment
  variables, the branch could become valid; none is documented or available in
  the tree.
- The 2593-2602 capture produced no files (per the commit/status documents), so
  there is no T-145 live sequence report to inspect. No T-145 test output or
  benchmark JSON exists in this change; the evidence is the diff and the
  existing T-132/T-137 documents.
- The ~72 MB T-137 capture binaries are not committed. I did not inspect the
  actual capture directories or inventory; the fixture hashes and paths are
  taken from the committed manifests and READMEs.
- The external backend's GPU, validation and translation behavior is not
  exercised. The review is a static correctness and honesty assessment, not a
  runtime acceptance.

## Review limits

- Smart App Control prevents executing the test and bench binaries; no runtime
  result, pass count or live capture can be produced or independently checked.
- No access to the external `dxbc-spirv` backend, Vulkan device, or the actual
  T-137/T-132 capture and inventory directories; those remain external
  artifacts described by the repository documents.
- The H1 success-branch failure is inferred from the documented fixture. If the
  fixture or environment changes, the finding should be re-evaluated against the
  new capture.
- The review is limited to HEAD `6e34c20` and the two commits in scope; later
  changes to the per-draw external path, the test fixture, or the test/bench
  environment may resolve H1 or change the required fixes.
- This review file is the only change I made; source, tests and tracked
  documentation are untouched.

## Implementer response

The implementer accepts the verdict and applied the required fixes.

| Finding | Response |
|---|---|
| H1 external success/planned target overstate capability | **Fixed.** The optional external test no longer expects success on the mixed Unity+depth fixture; it accepts either an unavailable-backend failure at draw 1 or the textured-Unity-only rejection at draw 2. The docs, ADR addendum, K-071 and the live-target note state that external mode currently supports the textured Unity draw only and that 2593-2602 needs per-draw external generalization, not just the SAC block lifting. |
| M1 translator empty for specialized paths | **Fixed.** The depth, Aperture and color replay results now propagate `translator` and `shader_dir`; the opt-in test asserts both sequence draws report `hand-written`. |
| Caveat/ARCHITECTURE wording | **Fixed.** Both state the textured-Unity limitation. |

Executed evidence: 165 tests, 0 failures on build `2026-12-11T00:14:23Z`; the draw log shows IDs 1,1,2,2 including the slot-0 hole. CLI missing-shader-dir exits 2; the 806-810 inventory attempt exits 3 with `unsupported-backend` at draw 1. No successful external replay is claimed.
