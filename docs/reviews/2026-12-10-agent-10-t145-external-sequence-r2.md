# Independent review r2 - T-145 external-backend frame-sequence fixes

Reviewer: Agent 10 (independent review)
Date: 2026-12-10
Scope: commit `e1fa369` (`Fix T-145 external-backend review findings and
execute the suite`), covering `src/translate/shader_probe.cpp`,
`src/translate/frame_sequence.cpp` and `tests/vultra_tests.cpp`; commit
`afc51bd` (`Record executed T-144/T-145 evidence and review fixes`), covering
`ARCHITECTURE.md`, `CHANGELOG.md`, `COMPATIBILITY.md`, `DECISIONS.md`,
`KNOWN_ISSUES.md`, `PROJECT_STATE.md`, `TASKS.md`, `docs/GOAL_STATUS.md`, the
two new evidence folders and the prior review record; commit `1e0a7f1`
(`Record T-145 implementer response`). HEAD is `1e0a7f1`; the working tree was
clean before this review file, which is the only file I created.

Context: the prior review (`docs/reviews/2026-12-10-agent-10-t145-external-sequence.md`)
required H1/R1 (external test and live-target capability), R2 (capability
wording) and R3 (translator propagation). This round is a focused follow-up:
the test/bench binaries now execute in this environment, so the review combines
a source diff with an independent runtime rerun of the suite and the two CLI
cases. I did not modify source, tests, or tracked documentation other than
creating this file.

Method: diff review of the three commits; inspection of the per-draw external
guard, the specialized replay returns, `FrameSequenceToJson` and the opt-in
test; independent execution of `build\bin\vultra_tests.exe` with
`VULTRA_FRAME_SEQUENCE_TEST_DIR=%TEMP%\vultra-20mtd-seq` (165/0), then a second
run adding `VULTRA_FRAME_SEQUENCE_SHADER_DIR=%TEMP%\vultra-20mtd-clear808\shaders`
to execute the optional external branch; CLI runs for the missing-shader-dir
and inventory cases; JSON inspection; SHA-256 verification of every evidence
file and both binaries; and an encoding check of the changed status docs.

## Verdict: accept with required fixes

H1 and the original M1 are fixed in the code and in most documentation, and the
executed evidence is reproducible: 165 tests, 0 failures; draw-log IDs 1,1,2,2
including the slot-0 hole; CLI missing-shader-dir exit 2; inventory attempt
exit 3 with `unsupported-backend` at draw 1; evidence and binary hashes match.
No High finding remains.

Two documentation fixes are still required before T-145 should be recorded as
complete:

1. The planned live-target note in `TASKS.md:212-217` still describes replaying
   the 2593-2602 `0x09bb.../0x9ca6...` run through the external backend without
   the textured-Unity-only limitation or the required per-draw generalization.
   This is the prior R2 item that was not fully applied, and it contradicts
   K-071 and the corrected 806-810 assessment README.
2. Commit `afc51bd` double-encoded non-ASCII characters in
   `COMPATIBILITY.md` and `PROJECT_STATE.md` (`"â€”"` for `"—"`, `"Â§"` for
   `"§"`) and added UTF-8 BOMs. This is a new regression in two top-level
   status documents.

## Required fixes

- **R1 (from M1) - Correct the TASKS.md planned live-target note.** At
  `TASKS.md:212-217`, state that external mode currently supports the textured
  Unity draw only, that the `0x09bb.../0x9ca6...` pair is rejected before
  translation, and that 2593-2602 needs per-draw external generalization (hash
  gate plus pipeline/descriptor support) in addition to the capture/SAC block
  lifting. The T-145 status row, K-071, the ADR addendum and the 806-810
  README already say this; the planned-target note is now the only status text
  that still reads as if the capture block were the only obstacle. The
  implementer response's statement that "the live-target note" was corrected is
  true for the 806-810 README but not for this TASKS note.
- **R2 (from M2) - Repair the doc encoding.** Re-encode `COMPATIBILITY.md` and
  `PROJECT_STATE.md` as UTF-8 without BOM and restore the original `—`, `–` and
  `§` characters (affected: `COMPATIBILITY.md:1`; `PROJECT_STATE.md:1`, `:3`,
  `:19`, `:386-387`). All other docs changed in `afc51bd` are clean; only these
  two files show the byte pattern `C3 A2 E2 82 AC E2 80 9D` (double-encoded
  em dash) and `C3 82 C2 A7` (double-encoded section sign).

## Findings by severity

### High

None remaining. The prior H1 is resolved: the optional external test no longer
expects the mixed Unity+depth fixture to succeed, and the capability docs now
limit external mode to the textured Unity draw (apart from the residual TASKS
note under M1).

### Medium

#### M1 - The TASKS.md planned live target still omits the per-draw limitation

`TASKS.md:212-217` still says:

> Planned live target for T-145: capture `2593-2602` and replay the 9-draw
> `0x09bb.../0x9ca6...` run through the external backend. ... The inventory has
> `shader_12_vs.dxbc`/`shader_13_ps.dxbc`. A proxy attempt produced no capture
> (SAC block).

This implies that lifting the SAC block would make the run replayable. The
external gate rejects the depth/Aperture/color captures before translation and,
on the generic path, rejects every hash pair except the Unity pair
(`src/translate/shader_probe.cpp:5981-5988`), so the `0x09bb.../0x9ca6...`
pair is rejected regardless of the inventory. K-071 (`KNOWN_ISSUES.md:1001-1012`),
the ADR addendum (`DECISIONS.md:1087`), the T-145 status row and the 806-810
README (`docs/benchmarks/2026-12-10-live-806-810-assessment/README.md:88-95`)
all state the real limitation; the planned-target note does not. This is the
same residual capability wording that R2 required, so it is a required docs
correction rather than a new code issue.

#### M2 - afc51bd double-encoded non-ASCII text in two top-level status docs

`COMPATIBILITY.md:1` now begins with a BOM followed by
`# Vultra â€” Compatibility`, and `PROJECT_STATE.md` has the same corruption in
its title (`:1`), the T-137–T-143 range and status sentence (`:3`), the
`Goal.md §26` reference (`:19`) and two em dashes at `:386-387`. Byte checks
confirm UTF-8-encoded mojibake (`C3 A2 E2 82 AC E2 80 9D` where `E2 80 94` is
expected), plus a BOM that the pre-commit files did not have. The prior
versions at `6e34c20` were clean. The text remains readable, but two primary
status documents now render broken characters, and the corruption was
introduced by the evidence/status commit. Re-encode both files and verify the
rest of the `afc51bd` docs remain clean.

### Low

#### L1 - The executed draw-log test now bypasses the draw hook

`tests/vultra_tests.cpp:6448-6462` calls
`vultra::translate::detail::LogDraw` directly for all four entries instead of
issuing real `DrawIndexed` calls. This still exercises the new ID logic with a
real WARP context and real RTVs (including the slot-0-hole case), and the
evidence README honestly says the calls are direct. However, this is the only
test that installs the draw hooks (`:6404`), and the hook forwarding
(`device_wrapper.hpp:3290` and the sibling draw entry points) now has no
logging assertion. T-144's ID logic is covered; the production hook wiring is
not. Either add one real-draw assertion in a fresh test/context or record in
K-070 that the executed test covers `LogDraw` directly rather than the hook
path. The commit's reason (avoid perturbing draw-hook/frame-ordinal state) is
legitimate; the coverage limit should just be explicit.

#### L2 - The optional external test accepts any vertex-translation failure as "backend unavailable"

`tests/vultra_tests.cpp:7741-7749` treats any error containing
`unsupported-backend` or `external vertex shader translation failed` as the
unavailable-backend outcome, then derives the expected draw count from that
boolean. The draw-count logic is correct for the two documented outcomes, and
the recorded CLI case shows the expected `unsupported-backend`. But a different
vertex translation failure at draw 1 (timeout, invalid SPIR-V, backend crash)
would also satisfy the check and pass, masking a real regression. Narrow the
accepted outcome to `unsupported-backend` if that is the only expected
environment failure, or assert the translation outcome/detail explicitly.

The same branch was not executed by the committed evidence run: the recorded
suite sets only `VULTRA_FRAME_SEQUENCE_TEST_DIR` (see
`docs/benchmarks/2026-12-10-frame-sequence-external/verification.txt:7-10`),
so the `VULTRA_FRAME_SEQUENCE_SHADER_DIR` block was skipped. I ran it
independently with the 806-810 inventory and it passed with
`unsupported-backend` at draw 1, but the committed output does not show that
branch. Recording a run with both variables set, or noting that the branch is
source-only in this environment, would close the transparency gap. The
textured-Unity-only rejection arm remains unexecuted because the backend is
unavailable; its source logic is correct.

#### L3 - Carried-over Low notes from the prior review

The prior L1 (`setup-failed` flattened to root `replay-failed`), L2
(`translator` records the attempted path even before translation), L4
(opt-in-only test, no direct `FrameSequenceToJson` assertion) and L5
(capture-directory narrow-path handling) are unchanged. None is a T-145
regression; the translator attempted-path semantics remain acceptable because
`outcome`/`error` are authoritative.

## Prior-finding disposition

| Finding | Status |
|---|---|
| H1 external success/planned target overstate capability | **Fixed in code and most docs.** The test now expects failure at draw 1 (backend unavailable) or draw 2 (textured-Unity-only), and K-071, the ADR addendum, ARCHITECTURE, the sequence caveat, the T-145 status row and the 806-810 README state the limitation. The TASKS.md planned-target note is the residual miss (M1). |
| R2 capability wording | **Mostly fixed; M1 remains.** No longer claims a successful external replay. |
| R3/M1 translator on specialized returns | **Fixed and verified.** `RunCapturedDrawReplay` copies `translator` and `shader_dir` from its local result onto the depth (`shader_probe.cpp:5998-6003`), Aperture (`:6012-6017`) and color (`:6025-6030`) results. The opt-in test asserts both sequence draws report `hand-written` (`tests/vultra_tests.cpp:7710-7712`), and an independent CLI run shows both per-draw JSON translators as `hand-written`. |

## Verified-correct points

1. **H1 test behavior is correct.** The optional block
   (`tests/vultra_tests.cpp:7724-7751`) asserts `!external.success`,
   `outcome="replay-failed"`, either `unsupported-backend` /
   `external vertex shader translation failed` or `textured Unity draw only`,
   the expected draw count (1 for the draw-1 failure, 2 for the draw-2
   rejection) and draw 1's `external-backend` translator. The source fits both
   documented outcomes. I executed the unavailable-backend arm: the suite
   passed with the error at draw 1.

2. **M1/R3 is fixed end-to-end.** The specialized returns now carry the
   attempted translator and shader directory. The depth draw in the T-137
   fixture reports `hand-written`, not an empty string, and the JSON serializer
   emits the field (`src/translate/frame_sequence.cpp:648`). Independent CLI
   JSON for the hand-written sequence:

   ```text
   draw 1 outcome=game-draw-replayed translator=hand-written
   draw 2 outcome=game-depth-background-replayed translator=hand-written
   ```

3. **Executed suite evidence reproduces.** `vultra_tests.exe` with
   `VULTRA_FRAME_SEQUENCE_TEST_DIR=%TEMP%\vultra-20mtd-seq` reports
   `165 test(s), 0 failure(s)`. The draw-log output contains four entries with
   `rtv_id`/`rtv_resource_id` 1,1,2,2; the fourth entry has only slot 1 bound
   and still logs ID 2, confirming the slot-0 hole behavior. The second run with
   `VULTRA_FRAME_SEQUENCE_SHADER_DIR` also reports 165/0 and prints
   `frame-sequence-external ... unsupported-backend ... translator=external-backend`.

4. **CLI behavior matches the evidence.** Missing shader dir:
   `--draw-replay-external-backend requires --draw-replay-shader-dir <dir>`,
   exit 2. 806-810 inventory: exit 3, `outcome=replay-failed`,
   `external_backend=true`, error
   `draw 1 did not produce a replay image: external vertex shader translation
   failed (unsupported-backend)`, draw 1 outcome `translation-failed`,
   translator `external-backend`. Both were re-run independently and match
   `docs/benchmarks/2026-12-10-frame-sequence-external/`.

5. **Evidence hashes match.** Every file hash in both new verification files
   matches the committed artifact: `tests-output.txt`
   `605CA9D3...DB0E435`, draw-log excerpt `8F879120...471601`,
   `cli-missing.txt` `53FF81FE...90EB6`, `cli-mixed.txt`
   `641F5653...1AA5C`, `sequence-report.json` `2677771B...F2F3CC8`.
   `vultra_tests.exe` `D6C9A0C6...8D868D3` and `vultra_bench.exe`
   `E8860D12...4AAE18C` match the recorded binary hashes. The updated 806-810
   README hash `E9A59369...A767220` also matches.

6. **"Executed plumbing" is not an overclaim.** Every status sentence pairs it
   with "no successful external replay" and the exact `unsupported-backend`
   result; the evidence README says the wrapper exists but the backend is
   unsupported. The optional test branch was not in the recorded run, but the
   docs present that branch as conditional coverage, not as executed success,
   and the CLI inventory case is executed failure-path evidence. No successful
   external translation, replay or 2593-2602 capture is claimed.

7. **The capability limit is documented in the right places.** K-071
   (`KNOWN_ISSUES.md:1001-1012`), ADR addendum 2 (`DECISIONS.md:1087`),
   ARCHITECTURE (`:440-445`), the JSON sequence caveat
   (`src/translate/frame_sequence.cpp:633-641`), the external evidence README
   (`:44-52`) and the 806-810 README (`:88-95`) all state that external mode
   supports only the textured Unity draw, that depth/Aperture/color and other
   pairs are rejected before translation, and that 2593-2602 needs per-draw
   generalization. Only the TASKS planned-target note remains (M1).

8. **Fail-closed image and sequence behavior is intact.** The suite's
   `frame-sequence-failed-final`/`frame-sequence-early-fail` output still shows
   that a failed final draw exports only its own attempted image and an early
   failure exports none. The external draw-1 failure leaves `draws` at one
   attempted draw with no exported image, as documented.

9. **Evidence provenance is honestly labeled.** Both `run-summary.json` files
   record `head_at_link=6e34c20` and "dirty build: T-145 changes were
   uncommitted at link time"; the build string is
   `2026-12-11T00:14:23Z 6e34c202122c-dirty`. The binary hash and observed
   behavior match the committed test changes. The evidence is not presented as
   a clean rebuild of HEAD.

## Evidence assessment

- Executed by this review: `vultra_tests.exe` twice (plain opt-in fixture and
  with `VULTRA_FRAME_SEQUENCE_SHADER_DIR` set), the sequence CLI missing-dir
  and inventory cases, JSON parsing, file/binary hashing, and encoding checks.
- Not executed: a successful external DXBC translation/replay (the backend is
  unsupported in this environment), the draw-2 textured-Unity-only rejection
  arm (requires an available backend), the 2593-2602 live capture (no files),
  a full 806-810 replay, or a Vulkan validation run specific to this increment.
- The committed evidence suite did not set
  `VULTRA_FRAME_SEQUENCE_SHADER_DIR`, so the new external test assertions were
  skipped in the recorded output; my second run executed them and passed. This
  is a recording gap, not a false claim.
- I did not rebuild the binaries. The evidence build is a dirty pre-commit tree
  at `6e34c20`; its behavior matches the committed test changes (draw-log
  printf, translator assertions, external failure handling), but exact
  source-to-artifact reproducibility for HEAD was not independently
  established.
- The T-137 fixture (`%TEMP%\vultra-20mtd-seq`) and the 806-810 inventory
  (`%TEMP%\vultra-20mtd-clear808\shaders`) are external temp artifacts, not
  committed; the hashes and manifests in the repository were cross-checked
  against them.
- The external wrapper exists but reports `unsupported-backend`; no successful
  translation evidence exists for this increment, and none is claimed.

## Review limits

- The external backend is unavailable, so the success path and the
  textured-Unity-only rejection arm cannot be exercised here.
- The 2593-2602 capture produced no files; there is no live sequence replay to
  inspect.
- No clean rebuild or link of HEAD was performed; the review relies on the
  matching evidence binary plus the source diff.
- The review is limited to HEAD `1e0a7f1` and the three commits in scope. The
  T-137/T-132 capture directories are outside the repository; their contents
  were taken as documented.
- This review file is the only change I made; source, tests and tracked
  documentation are untouched.

## Implementer response

The implementer accepts the verdict and applied the required fixes.

| Finding | Response |
|---|---|
| M1 stale planned live-target note | **Fixed.** TASKS now states that the 2593-2602 target needs per-draw external generalization first; the external backend currently supports the textured Unity draw only, so the 0x09bb/0x9ca6 pair is rejected before translation. The SAC block is noted separately. |
| M2 encoding regression | **Fixed.** `COMPATIBILITY.md` and `PROJECT_STATE.md` are UTF-8 without BOM; the em dash, en dash and section sign are restored as single code points. No `U+00C2/U+00C3/U+00E2` mojibake remains. |

Low observations: the draw-log test calls `LogDraw` directly, so `DrawIndexed`→`LogDraw` forwarding is not separately asserted; the ID logic itself is tested. The optional external test accepts any vertex-translation failure as backend-unavailable. Both are documented as test-scope limitations.

Executed evidence remains 165/0; no source/test changes were needed for these fixes.
