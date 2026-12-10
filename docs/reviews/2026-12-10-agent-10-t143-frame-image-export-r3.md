# Independent review (r3) - T-143 residual-M1 early-failure fix

Reviewer: Agent 10 (independent review)
Date: 2026-12-10
Scope: commit `31d1f83` (`Do not export an earlier frame after an early sequence
failure`), covering `src/translate/frame_sequence.cpp` and
`tests/vultra_tests.cpp`; commit `32dbae1` (`Record T-143 early-failure fix and
refreshed evidence`), covering the status documents, the r2 response and
`docs/benchmarks/2026-12-10-frame-image-export/`. HEAD is `32dbae1`; the working
tree was clean apart from this review file, which is the only file I created.

Follow-up to `docs/reviews/2026-12-10-agent-10-t143-frame-image-export-r2.md`,
whose only required fix was the residual M1: a failure before the final expected
draw was replayed must not export the previous draw's image.

Method: diff and line-by-line review of the sequence loop and export block;
review of the new locked-file control and the retained corrupt-reference
control; SHA-256 verification of every evidence file and both pinned binaries;
independent regeneration of the CLI BMP with the pinned `vultra_bench.exe`
before Smart App Control began blocking the binaries; independent System.Drawing
decode and FNV-1a recomputation of the regenerated BMP; a full-suite run with
`VULTRA_FRAME_SEQUENCE_TEST_DIR=%TEMP%\vultra-20mtd-seq`; and correlation of the
run's failure count with the Windows Code Integrity operational log. I did not
modify source, tests or tracked documentation.

## Verdict: accept

No High or Medium finding remains. The residual M1 is fixed: a pre-replay
failure now produces no image, `image_error="final draw was not replayed; no
image exported"`, `image_exported=false` and `image_checksum=0`, and the loop
order proves the new gate cannot pass when the final draw did not reach
`RunCapturedDrawReplay`. The corrupt-reference control still exports draw 2's
own image, the locked-file control covers the early failure, and the refreshed
evidence is hash-consistent and independently reproducible.

## Findings

### High

None.

### Medium

None.

In particular, the loop-order concern in the review request is not a finding.
`result.draws.push_back(draw)` is executed only after `RunCapturedDrawReplay`
returns (`src/translate/frame_sequence.cpp:505-521`). Every pre-replay failure
path (`:443-447`, `:453-457`, `:466-473`, `:487`, `:499-503`) breaks before that
push, and the entries loop has no `continue` that could skip a push and still
advance. Because each iteration pushes at most one draw, `result.draws.size() ==
entries.size()` is true only if every entry, including the final one, reached
`RunCapturedDrawReplay` and was pushed. A final draw that fails before replay
therefore always leaves `draws.size() < entries.size()`; a final draw that
reaches replay is pushed even when its comparison fails, which is the intended
failed-final case.

### Low

- **L1-R3 - The new control does not assert the exact failure class or error
  text.** The test checks `!early.success`, `!image_exported`,
  `image_checksum == 0`, nonempty `image_error` and no file
  (`tests/vultra_tests.cpp:7771-7775`), but not `outcome == "setup-failed"` or
  the exact gate message. The committed output and my fresh run show
  `outcome=setup-failed` and the exact message, but a future change that fails
  the sequence differently before the final draw would still satisfy the test.
  Add `CHECK_EQ(early.outcome, std::string("setup-failed"))` and an
  `image_error.find("final draw was not replayed")` check. Test hardening only.
- **L2-R3 - The locked handle is not RAII-guarded.** `lock` is closed only after
  all checks (`:7776`). If a `CHECK` between the open and the close throws (the
  harness aborts the test with an exception), the handle stays open for the
  remainder of the process and the later fixture-copy controls in the same test
  (`perturbed`, `clear`, `copy`) would fail on a sharing violation, obscuring
  the first failure. Use a small guard that calls `CloseHandle` from its
  destructor. On the passing path the handle is released before those controls,
  and both the committed output and my run show them passing, so there is no
  persistent fixture contamination.
- **L3-R3 - The new control still passes `early_image_path.string()` into the
  UTF-8 sequence API (`:7763`).** This is the unchanged r2 L1 native-encoding
  caveat; harmless on the ASCII `%TEMP%` used here. The BMP writer and CLI use
  `std::filesystem::path`/`WideFromUtf8` correctly.
- **L4-R3 - The response's extent wording is imprecise.** The export still uses
  `frame.draws.back()` for the extent (`frame_sequence.cpp:551-552`), not
  `result.draws.back()` as suggested in r2; `FrameSequenceDrawResult` carries no
  extent. With the new gate every entry, including the final one, was replayed,
  and the `expected != final_pixels.size()` check (`:556-561`) ties the pixels
  to that manifest extent, so the pixels and extent identify the same draw. The
  response's "Extent comes from the completed sequence" should say "from the
  manifest of the completed final draw"; documentation nit, not a defect.
- **L5-R3 - Unchanged r2 L4 wording remains for the corrupt-reference case.**
  `result.error` still says the draw "did not produce a replay image" even when
  its attempted image is exported, while `image_exported=true`. This is the
  pre-existing Low, accepted in r2; the failed-final test and evidence do not
  rely on that string.

## Verified points

1. **The export gate and early-failure branch are correct.**
   `src/translate/frame_sequence.cpp:543-576` enters the export block only when
   `image_path` is nonempty. It sets the exact required error and writes no file
   when `result.draws.size() != entries.size() || result.draws.empty()`
   (`:545-550`). `image_exported` and `image_checksum` keep their defaults
   (`frame_sequence.hpp:53-58`), so they are `false`/`0`; `image_width/height`
   stay `0` and no `WriteBmp32` call occurs. On the normal path it takes the
   extent from the final manifest draw, rejects an empty or wrong-size
   `final_pixels`, computes the FNV checksum and only then writes the BMP
   (`:551-573`). `result.success` independently requires
   `draws.size() == entries.size()` (`:577-579`). I confirmed the loop order
   argument above by inspecting every `break` and the single `push_back`.

2. **The locked-file control covers the early failure and releases the handle.**
   The control opens `draw_2/texture_chain.bin` with `GENERIC_READ`, share mode
   `0`, `OPEN_EXISTING` (`tests/vultra_tests.cpp:7750-7757`), runs the sequence
   with an image path, prints the result, and asserts no success, no export,
   checksum 0, a nonempty `image_error` and no BMP (`:7762-7775`), then closes
   the handle before the later perturbed/clear/copy controls (`:7776-7778`).
   The committed output line is
   `frame-sequence-early-fail success=0 outcome=setup-failed image_exported=0
   image_checksum=0000000000000000 image_error=final draw was not replayed; no
   image exported`, and my fresh run produced the same line. The later controls
   in my run also printed their expected results, so the lock did not contaminate
   them. The r2 requirement is met; L1-R3/L2-R3 are hardening only.

3. **The corrupt-reference failed-final case still exports draw 2's image.**
   The final draw reaches `RunCapturedDrawReplay`, is pushed
   (`frame_sequence.cpp:521`), and assigns `final_pixels` from its own
   `rendered_pixels` (`:525`) before the comparison-failure break (`:526-531`).
   The size gate passes because all entries were replayed, so the export is
   draw 2's attempted image, not `previous_pixels`. The test still asserts
   `image_exported`, `image_checksum == final_rendered_checksum`, and
   `image_checksum != draws.front().rendered_checksum`
   (`tests/vultra_tests.cpp:7740-7746`). The committed line is
   `image_checksum=f2c6d30f04050f96 final_rendered=f2c6d30f04050f96
   first_rendered=d3bee66eb0f86325`, matching the required values. The
   `image_error` is empty in this case, as documented.

4. **The evidence is hash-consistent and the image is independently
   reproducible.** Every hash recorded in `verification.txt`/`run-summary.json`
   matches the corresponding file and both pinned binaries. I regenerated the
   CLI BMP with the pinned `vultra_bench.exe` before SAC blocked further
   execution: exit 0, 1,920x1,080, 8,294,454 bytes, SHA-256
   `B7AAD88AC4367EC104929563BDDC8F776081FEE52F8ADBEF810081D1BB9ECCAC`, header
   byte-identical to `bmp-header.txt` (`BM`, size `0x7E9036`, offset 54, DIB 40,
   width 1920, height 1080, planes 1, 32 bpp, `BI_RGB`, image size `0x7E9000`,
   PPM 2835). System.Drawing loaded the regenerated file as 1920x1080
   `Format32bppRgb` with pixel (0,0) `ARGB(255,35,31,32)`, matching
   `decoder-check.txt`; my independent bottom-up BGRA-to-RGBA decode gave FNV-1a
   `0xf2c6d30f04050f96`, matching `image_checksum` and
   `final_rendered_checksum`. The CLI build string is
   `Vultra 0.1.0 (Release, build 2026-12-10T23:25:11Z 0340b860e3b1-dirty)`,
   matching `verification.txt` and `run-summary.json`; all evidence text files
   are ASCII with no NULs. No BMP is tracked (`git ls-files '*.bmp'` is empty).

5. **The test evidence is the claimed 165/0 run.** `tests-output.txt` (SHA-256
   `CAB4A7A0...`) ends with `165 test(s), 0 failure(s)`, contains the new
   early-fail line, and still contains the failed-final line. Its SHA-256 and
   the binary hashes match `verification.txt`/`run-summary.json` and the current
   `build\bin` files. My fresh run of the pinned binary with the required
   environment variable completed 165 tests with 2 failures; the Code Integrity
   log records exactly two SAC blocks of `build\bin\vultra_live_render.dll`
   during that run, and those are the DLL loads asserted by
   `live_renderer_abi_errors` and `live_renderer_rejects_malformed_capture`.
   Those two environment failures account for the count, so
   `frame_sequence_replays_opt_in_chain` and the other 163 tests passed.
   Subsequent invocations were SAC-blocked, so I could not repeat a clean
   all-green run; the hash-matched committed output remains the clean evidence.

6. **The status documents match the implemented behavior.** `README.md`,
   `verification.txt`, `run-summary.json`, `KNOWN_ISSUES.md` K-069,
   `BENCHMARKS.md`, `CHANGELOG.md`, `COMPATIBILITY.md`, `PROJECT_STATE.md` and
   `TASKS.md` all now state that an early copy/setup failure exports no image
   and sets `image_error`, while a failed final draw exports its own attempted
   image. I found no contradictory claim in the updated rows.

## Evidence assessment

| Artifact | Recorded | Independent check |
|---|---|---|
| `tests-output.txt` | SHA-256 `CAB4A7A0...`; 165 tests, 0 failures | Hash matches; ASCII; contains the early-fail and failed-final lines; my fresh frame-sequence run matched those lines |
| `cli-output.txt` | SHA-256 `B3BF59C8...`; 2,603 bytes | Hash matches; ASCII; build string and image fields match the sequence report |
| `sequence-report.json` | SHA-256 `BECEE289...` | Hash matches; `success=true`, 1920x1080, `image_exported=true`, `image_checksum=final_rendered=0xf2c6...`, empty `image_error` |
| `bmp-header.txt` | SHA-256 `5569F0FA...`; 54 bytes | Hash matches; regenerated header byte-identical |
| BMP file | 8,294,454 bytes; SHA-256 `B7AAD88A...` | Regenerated with the pinned CLI: exact size and SHA-256; decoded RGBA FNV `0xf2c6...` |
| `decoder-check.txt` | SHA-256 `9ACDFAA2...`; `Format32bppRgb`, pixel (0,0) | Hash matches; System.Drawing reproduced width/height/format/pixel on the regenerated BMP |
| `README.md` | SHA-256 `04241F37...` | Hash matches |
| `run-summary.json` | SHA-256 `BABF73FD...`; build `2026-12-10T23:25:11Z 0340b860e3b1-dirty` | Hash matches; binary prints the same build string |
| Test binary | SHA-256 `72AE5195...` | Current `build\bin\vultra_tests.exe` matches; ran it |
| Bench binary | SHA-256 `952F095F...` | Current `build\bin\vultra_bench.exe` matches; ran it for the BMP regeneration |
| BMP committed? | No | `git ls-files '*.bmp'` empty; generated files live under `%TEMP%` |

## Review limits

- I did not rebuild from source. I used the pinned binaries, whose SHA-256
  values match the evidence; a clean warnings-as-errors rebuild was not
  independently performed.
- The only fresh full-suite run overlapped briefly with an unrelated CLI replay
  and reported the two environment failures described above; Smart App Control
  then blocked every subsequent test-binary launch, so I could not obtain a
  second clean all-green run. The frame-sequence assertions and evidence lines
  were reproduced, and the committed output is hash-verified.
- After SAC blocked `vultra_bench.exe`, I could not re-run the corrupt-reference
  and locked-file cases through the CLI. Those behaviors are verified by code
  inspection, the committed test output, and my fresh in-process test run; the
  normal CLI BMP was regenerated and decoded before the block.
- I did not dynamically exercise every early-break path (capture cap,
  intermediate-size mismatch, intermediate feed-write failure). They all break
  before `push_back`, so the same gate applies by inspection.
- I did not run a live game/full-frame capture, a multi-adapter configuration,
  or a non-ASCII `%TEMP%`; the fixture remains the synthetic two-draw sequence.
- I did not modify source, tests or tracked documentation; this file is the only
  file I created.
