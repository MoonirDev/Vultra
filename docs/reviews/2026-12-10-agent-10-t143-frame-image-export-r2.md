# Independent review (r2) - T-143 frame-sequence image export fixes

Reviewer: Agent 10 (independent review)
Date: 2026-12-10
Scope: commit `7c833ef` (`Fix failed-final image export and BMP close handling`),
covering `src/translate/frame_sequence.cpp`, `src/translate/image_export.cpp`
and `tests/vultra_tests.cpp`; commit `0340b86` (`Record T-143 review fixes and
refreshed image evidence`), covering the review response, status documents and
`docs/benchmarks/2026-12-10-frame-image-export/`. HEAD is `0340b86`; the working
tree was clean before this review and this file is the only file I created.

Follow-up to `docs/reviews/2026-12-10-agent-10-t143-frame-image-export.md`
(required fixes M1, M2 and the recommended L2/L3 test hardenings).

Method: diff and line-by-line review of the two commits; inspection of the
export/loop/error paths and the test harness; execution of the pinned
`build\bin\vultra_tests.exe` with
`VULTRA_FRAME_SEQUENCE_TEST_DIR=%TEMP%\vultra-20mtd-seq` (165 tests, 0
failures); execution of the pinned `build\bin\vultra_bench.exe` on the synthetic
two-draw fixture, including a corrupt-reference failed-final run, an unopenable
output path, a locked-capture setup failure and a >1 GiB capture-cap failure;
independent decode of the regenerated BMPs back to RGBA and FNV-1a comparison;
System.Drawing decode; SHA-256 verification of every evidence file and both
pinned binaries; and comparison of the fresh test output with
`tests-output.txt`. I did not modify source, tests or tracked documentation.

## Verdict: accept with required fixes

M2, L2, L3 and the evidence refresh are implemented correctly and independently
reproduced. The requested post-replay failed-final-draw case is fixed: the final
draw's own pixels are exported and the BMP content matches them. One Medium
residual remains in M1. Failures that occur *before* the final draw reaches
`RunCapturedDrawReplay` (capture cap, copy/setup failure, intermediate-size or
feed-write failure) still export the previous draw's image with
`image_exported=true` and `image_error` empty. That is the same wrong-artifact
class the original M1 finding identified, in the early-break branch it also
described. The required fix is small: only export when the final expected draw
was actually replayed, otherwise set `image_error` and write no BMP (and use the
last replayed draw's manifest extent).

## Findings

### High

None.

### Medium

**M1-R - A failure before the final draw's replay still exports the previous
draw's image and leaves `image_error` empty.**

`final_pixels` is assigned only after `RunCapturedDrawReplay` returns
(`src/translate/frame_sequence.cpp:505-525`). Every pre-replay `break` in the
loop (`:443-446`, `:453-456`, `:466-472`, `:487`, `:499-503`) leaves
`final_pixels` holding the previous successful draw's pixels. The export block
(`:543-569`) then uses `frame.draws.back()` for the extent. `frame.draws` is the
validator's list of *expected* draws, so on a pre-replay failure it still ends
with the final expected draw even though that draw never rendered. When its
extent matches the previous draw (the normal chained-sequence shape), the size
check passes and the previous draw's BMP is written with
`image_exported=true`, `image_error` empty, `success=false` and exit 2.

This is the early-break case called out in the original M1 finding. Reproduced
twice against a copy of the fixture:

1. Locking `draw_2\texture_chain.bin` with no sharing caused
   `could not copy draw 2` (`outcome=setup-failed`).
2. Adding a 1.2 GB file under `draw_2` caused
   `frame capture exceeds the 1 GiB sequence cap`
   (`outcome=unsupported-capture`).

Both runs reported `draws=1`, `success=false`, `final_rendered_checksum=
0xd3bee66eb0f86325` (draw 1), `image_exported=true`,
`image_checksum=0xd3bee66eb0f86325`, empty `image_error`, and an 8,294,454-byte
BMP whose decoded RGBA FNV is draw 1's `0xd3bee66eb0f86325` (SHA-256
`CA34C8AFD83EE93AD3028E40F9F47F0D8D1BABD785F317F8B1D15DCAB51BF659`). That is
exactly the artifact the first review rejected, reached through a different
failure point. The report is internally consistent about the exported frame
(`draws=1`, matching `final_rendered_checksum`), and exit 2 signals failure, so
this is not a false pass; it is still a misleading "final image" and contradicts
the refreshed README/status claims that a failed final draw never exports an
earlier image and that no image sets `image_error`.

Required fix: gate the export on the final expected draw having been replayed,
for example `result.draws.size() == entries.size()` plus
`result.draws.back().ordinal == entries.back().first`. If the sequence ended
before that, set `image_error` (for example "final draw did not produce a replay
image") and do not call `WriteBmp32`. Use `result.draws.back()` rather than
`frame.draws.back()` for the export extent so the pixels and extent always
identify the same draw. Add a regression test for a pre-replay final-draw
failure (a no-sharing lock on a non-validated draw-2 file is deterministic on
Windows) or, if exporting the last good frame is intentionally kept as a
diagnostic, document and name it explicitly; the current docs promise the
opposite. The post-replay failed-final case already required by M1 is fixed and
must remain unchanged.

### Low

- **L1 - The prior L1 `path::string()` issue remains.** The opt-in test still
  passes `image_path.string()` and `failed_image_path.string()` into the UTF-8
  `RunCapturedFrameSequence` API (`tests/vultra_tests.cpp:7654`, `:7726`). The
  2x2 test already used `std::filesystem::path`; that was not the L1 case. On an
  ASCII `%TEMP%` this is harmless. Use `platform::Utf8FromWide(path.wstring())`
  or take a `std::filesystem::path` in the sequence API. The CLI path remains
  correct.
- **L2 - The 2x2 header test still omits a few fields from the original L2
  list.** It now checks planes, compression, image size, both PPM fields, the
  zero color/important fields and the top-row alpha (`:7597-7619`), but not
  `bfReserved1/2`, the top-right green pixel, zero-extent rejection or the
  >`INT32_MAX` extent rejection. The implementation is correct for all of
  these; this is test hardening only.
- **L3 - The failed-final BMP content is not read back in the test.** The normal
  1920x1080 test decodes the written payload and matches FNV, which is the
  requested L3 fix. The corrupt-reference control only checks the pre-write
  `image_checksum` and `image_exported` (`:7725-7746`); a writer that emitted
  the wrong buffer while preserving the checksum field would not be caught.
  I decoded the failed-final BMP independently and it is correct, so this is a
  test-strength nit, not a defect.
- **L4 - The failed-final error text contradicts the export.** The loop sets
  `error = "draw N did not produce a replay image: ..."` whenever
  `!replay.success` (`frame_sequence.cpp:526-530`), including the fixed case
  where the draw did produce pixels and the BMP was written. The JSON therefore
  says `image_exported=true` and `error="did not produce a replay image"`. Say
  `"draw N replay failed"` when pixels exist, and reserve the current wording
  for the empty-pixels case.
- **L5 - `final_pixels` duplicates the full frame.** The assignment at
  `frame_sequence.cpp:525` copies every attempted draw's pixels, and a
  successful draw is then copied again into `previous_pixels` at `:533`. On the
  1920x1080 fixture that is two 8.3 MB copies per draw and two live full-frame
  buffers. It is acceptable for this experimental size but avoidable with a
  move/shared buffer or a final-draw flag; note it as a memory follow-up.
- **L6 - Partial-file removal is best-effort.** `fail_output` closes and then
  removes the path (`image_export.cpp:75-81`); the close-failure path removes
  after `file.close()` (`:105-111`). There is no double-close/remove bug: the
  stream is closed before removal and the destructor is a no-op after a
  successful close. However, `std::filesystem::remove` uses an `error_code` that
  is ignored, and if `close()` itself failed while leaving the Windows handle
  open, removal can fail and the truncated file can remain. The README/K-069
  say partial files are removed unconditionally. The important M2 contract (no
  false success) is met; make the cleanup wording best-effort or report a
  cleanup error.
- **L7 - The corrupt-reference fixture restore is good but not crash-safe.**
  The `BinaryRestore` RAII object restores `draw_2/rtv_after.bin` on block exit
  and on a thrown `CHECK`; I verified the fixture SHA-256 was unchanged after
  the suite and the later clear/copy tests still passed. The corruption and
  restore writes are unchecked, the original `ifstream` is still open when the
  file is truncated for corruption, and a killed test process would leave the
  external fixture corrupted. Consider running the case on a copied fixture or
  checking the writes.
- **L8 - Evidence wording/hash-bookkeeping nits.** `run-summary.json:18` still
  says "T-143 changes were uncommitted at link time" while `verification.txt`
  correctly says the review fixes were uncommitted; the reviewed build is
  `a8df25eeb3c0-dirty` linked from HEAD `a8df25e`. `TASKS.md` states "165
  tests, 0 failures" twice in the T-143 row. Both are documentation tidiness,
  not evidence errors.
- **L9 - Known follow-ups remain valid.** BMP only (no PNG), one title/adapter,
  synthetic fixture only (no live full-frame capture), and file export is not
  swapchain presentation or overlay. They are still marked experimental in the
  evidence README and K-069.

### Not a finding

- **M2's double-close/remove paths are clean.** `fail_output` closes before
  removing; the close-failure path closes once and then removes; the
  `ofstream` destructor does not double-close a successfully closed stream. The
  only residual is best-effort cleanup (L6).
- **Exporting a failed final draw's own image with `image_exported=true` and
  `success=false` is acceptable and documented.** The corrupt-reference run
  exits 3, reports `outcome=replay-failed`, `image_checksum ==
  final_rendered_checksum`, and writes the failed draw's actual pixels. The
  original M1 requirement explicitly allowed this if documented; the evidence
  README does document it. The only issue is the `error` wording (L4).
- **The user-supplied output path is not a path-traversal boundary.** This is
  unchanged from the first review: the local CLI user supplies the path and the
  process writes it with normal filesystem permissions.

## Verified-correct points

1. **M1 requested replay-failure case is fixed.** `final_pixels` is assigned
   from every draw that reaches `RunCapturedDrawReplay`, including failures,
   and is assigned from an empty vector when no pixels are returned
   (`frame_sequence.cpp:521-525`). The export uses `final_pixels`, not
   `previous_pixels` (`:543-566`). The corrupt-reference test asserts
   `image_exported`, `image_checksum == final_rendered_checksum` and
   `image_checksum != draw 1's rendered checksum` (`tests/vultra_tests.cpp:
   7740-7746`). I reproduced the CLI: exit 3, `success=false`,
   `outcome=replay-failed`, `image_exported=true`, `image_checksum=
   final_rendered_checksum=0xf2c6d30f04050f96`, draw 1 `=0xd3bee66eb0f86325`,
   BMP SHA-256 `B7AAD88A...`, decoded RGBA FNV `0xf2c6...`. The failed final
   draw's own image is written, not draw 1's. The "no pixels" branch
   (`final_pixels.empty() -> image_error`) is correct by inspection for an
   attempted draw; the pre-replay gap is M1-R.

2. **M2 is fixed for the stated contract.** `WriteBmp32` writes, checks
   `good()`, flushes, checks `good()`, closes, checks `fail()` and removes the
   path on write/flush/close failure (`image_export.cpp:70-112`). The header
   contract "returns false ... on file failure" is now accurate. I verified the
   open-failure path dynamically: exit 2, `image_exported=false`,
   `image_error="could not open the BMP output"`, no partial file. A real
   disk-full/close failure was not simulated (see review limits); the code
   inspection shows no double-close or use-after-close.

3. **L2 is fixed for the requested fields.** The 2x2 test checks `biPlanes=1`,
   `biCompression=0`, `biSizeImage=16`, both PPM fields `=2835`, the zero
   color/important fields, the top-row alpha `=255` and the existing signature,
   size, offset, DIB size, width, height, bit count, BGRA order and bottom-up
   rows. The expected values match the implementation and the BMP spec. The
   remaining omissions are L2 above.

4. **L3 is fixed.** The 1920x1080 test reads the written BMP, verifies the
   `54 + 1920*1080*4` size, converts bottom-up BGRA back to top-down RGBA and
   compares the FNV-1a-64 of the decoded payload with `image_checksum`
   (`tests/vultra_tests.cpp:7669-7690`). The suite passes, and I repeated the
   same decode independently: `0xf2c6d30f04050f96`.

5. **Fixture restore works.** The corrupt-reference test restores
   `draw_2/rtv_after.bin` through `BinaryRestore` at block exit, including on a
   thrown `CHECK` (the harness uses `throw`). The fixture SHA-256 was
   `07E12C83...` before and after the full suite, and the later perturbed/clear/
   copy cases all passed, so the restore happens before subsequent tests.

6. **The suite is 165/0.** Fresh run with the required environment variable:
   165 tests, 0 failures, including `bmp32_export_header_and_pixels` and
   `frame_sequence_replays_opt_in_chain`. The fresh output content is
   line-for-line identical to `tests-output.txt` (211 lines, zero differences);
   my capture was UTF-16 because PowerShell `Tee-Object` encoded it that way,
   which is why its byte hash differs. The committed `tests-output.txt` is
   UTF-8 and its recorded hash matches.

7. **The evidence is internally consistent and reproducible.** Details in the
   table below. The CLI run is ASCII with no NULs, the recorded hashes all
   match, the regenerated BMP is byte-identical, the header matches
   `bmp-header.txt`, System.Drawing loads it as 1920x1080 `Format32bppRgb` with
   pixel (0,0) `ARGB(255,35,31,32)`, and the build string is
   `Vultra 0.1.0 (Release, build 2026-12-10T23:15:53Z a8df25eeb3c0-dirty)`.

8. **No BMP is committed.** `git ls-files '*.bmp'` is empty; the generated
   files I used live under `%TEMP%`. The review did not modify tracked files.

## Evidence assessment

| Artifact | Recorded | Independent check |
|---|---|---|
| Test output | `7F00F99C...`; 165 tests, 0 failures; failed-final line | Hash matches; fresh run 165/0 with the same 211 lines, including `frame-sequence-failed-final ... image_checksum=f2c6... first_rendered=d3be...` |
| CLI output | `4AB9BC86...`; 2603 bytes | Hash matches; ASCII (no NUL/non-ASCII); build string and image fields match the sequence report |
| Sequence report | `1B40173C...` | Hash matches; `success=true`, 1920x1080, `image_exported=true`, `image_checksum=final_rendered=0xf2c6...`, empty `image_error` |
| BMP header | `5569F0FA...`; 54 bytes | Hash matches; regenerated header is byte-identical (`BM`, size `0x7E9036`, off 54, DIB 40, 1920x1080, planes 1, 32 bpp, BI_RGB, image size `0x7E9000`, PPM 2835) |
| BMP file | 8,294,454 bytes; SHA-256 `B7AAD88A...` | Regenerated with the CLI: exact size and SHA-256; decoded RGBA FNV `0xf2c6...` |
| Decoder | `9ACDFAA2...`; `Format32bppRgb`, pixel (0,0) | Hash matches; System.Drawing reproduced width/height/format/pixel |
| README | `2EB6D1CC...` | Hash matches |
| Run summary | `4F517EB1...`; build `2026-12-10T23:15:53Z a8df25eeb3c0-dirty` | Hash matches; head `a8df25e`, binary prints the same build string; `source_identity` wording is L8 |
| Test binary | `30440077...` | Current `build\bin\vultra_tests.exe` matches; ran it |
| Bench binary | `A94A34C9...` | Current `build\bin\vultra_bench.exe` matches; ran it |
| BMP committed? | No | `git ls-files '*.bmp'` empty; no repo BMP found |

The failed-final control's BMP is not retained by the test, so I reproduced it
with a copy of the fixture: the corrupt-reference failure exports draw 2's
image (SHA-256 `B7AAD88A...`, FNV `0xf2c6...`), while the pre-replay setup
failure exports draw 1's image (SHA-256 `CA34C8AF...`, FNV `0xd3be...`) and is
M1-R. The latter is the same SHA-256 the original review recorded for the old
wrong-frame artifact.

## Review limits

- I did not rebuild from source. I used the pinned binaries, whose SHA-256
  values match the evidence, and the fresh runs show the new test/control. A
  clean warnings-as-errors rebuild was not independently performed.
- I did not simulate a disk-full, quota, network-share or close-time I/O
  failure. M2 is verified by code inspection plus the open-failure path; L6 is
  the best-effort cleanup caveat.
- I did not run with a non-ASCII `%TEMP%`; L1 is based on the Windows
  `path::string()` native-encoding behavior.
- I did not run the live 20MTD capture, a live full-frame replay, or a
  multi-adapter configuration. The evidence fixture is the synthetic two-draw
  sequence.
- I did not dynamically exercise the attempted-draw-returned-no-pixels branch
  (the code path that sets `image_error`); that branch is clear by inspection.
  I did dynamically exercise pre-replay failures (M1-R).
- The test binary ran without a Smart App Control block in this review; the full
  suite completed once with the required environment variable.

## Implementer response

The implementer accepts the verdict and applied the required residual-M1 fix.

| Finding | Response |
|---|---|
| M1 early failures still export an earlier frame | **Fixed and executed.** The export block now runs only when `result.draws.size() == entries.size()` and the sequence reached the final expected draw; otherwise it sets `image_error = "final draw was not replayed; no image exported"` and leaves `image_exported=false`/`image_checksum=0`. Extent comes from the completed sequence. Added a locked-file control (`draw_2/texture_chain.bin` opened with no sharing): `setup-failed`, `image_exported=0`, checksum 0, nonempty `image_error`, no file. The post-replay corrupt-reference case still exports draw 2's image. |
| Low follow-ups | The sequence test's `.string()` path is still ACP-native; the BMP writer API uses `std::filesystem::path`. The failed-final error text remains "did not produce a replay image" for the no-pixels case; the corrupt-reference case exports the attempted image. `final_pixels` duplicates one frame while exporting. Partial-file removal is best-effort. These are recorded as Low. |

The suite remains 165/0; the BMP is byte-identical (`B7AAD88A...`).
