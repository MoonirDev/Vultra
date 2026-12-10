# Independent review - T-143 frame-sequence image export

Reviewer: Agent 10 (independent review)
Date: 2026-12-10
Scope: commits `effd553` (`Export the final frame-sequence image as BMP`),
`f24dc44` (`Record T-143 frame image export evidence`) and `fa5bff2` (`Use
filesystem paths for BMP export and refresh evidence`), covering
`CMakeLists.txt`, `src/include/vultra/translate/image_export.hpp`,
`src/translate/image_export.cpp`,
`src/include/vultra/translate/frame_sequence.hpp`,
`src/translate/frame_sequence.cpp`, `src/cli/main.cpp`, `tests/vultra_tests.cpp`
and `docs/benchmarks/2026-12-10-frame-image-export/`. HEAD advanced to
`a8df25e` (`Add BMP decoder check to T-143 evidence`) during the review; that
commit changes evidence only, so it is included in the evidence assessment and
does not change the source/test review. The working tree was clean before this
review; this file is the only file I created.

Method: diff review of the three commits and `a8df25e`; line-by-line review of
`WriteBmp32`, the sequence export block, the CLI option/exit paths and the new
tests; independent regeneration of the 1920x1080 BMP through the evidence
binary and comparison of its header, size, SHA-256, pixel bytes and FNV checksum
against `draw_2/rtv_after.bin`; System.Drawing decode; SHA-256 verification of
all evidence files and both pinned binaries; byte-for-byte comparison of a fresh
165-test run with `tests-output.txt`; and a negative run that forces the final
draw to fail. I did not rebuild from source, rerun the live game capture, test
multiple adapters or simulate a disk-full/close failure. I did not modify
source, tests or tracked documentation.

## Verdict: accept with required fixes

The BMP format, successful-path integration, evidence and documentation are
substantially correct. I independently reproduced the exact BMP header, size,
SHA-256, pixel payload, FNV checksum, decoder result and 165/0 test output.
Two Medium issues must be fixed before acceptance: the export can silently write
the previous draw's frame as the "final" frame when the last draw fails, and
`WriteBmp32` can report success without observing a final flush/close failure.
The first is reproduced below; the second is a code-inspection finding against
the writer's stated error contract. A regression test for the failed-final-draw
case is required with the first fix.

## Findings

### High

None.

### Medium

**M1 - A failed final draw can export the previous draw's image as the final
frame, while `image_exported=true` and `image_error` stays empty.**

`RunCapturedFrameSequence` only assigns `previous_pixels` after a successful
replay (`src/translate/frame_sequence.cpp:521-528`). The export block
(`:538-561`) then uses `previous_pixels` together with
`frame.draws.back()`'s extent. When the last draw returns `success=false` but
still has rendered pixels, the loop breaks before the assignment; if the
previous draw has the same dimensions, the export size check passes and the
previous draw's image is written under the last draw's path and extent. The
depth-background replay used by the fixture is exactly this shape: on a pixel
mismatch it sets `success=false` and returns `rendered_pixels`
(`src/translate/shader_probe.cpp:9429-9452`). An early break at a later draw for
an unsupported capture/setup failure has the same effect as long as
`previous_pixels` is nonempty and the extents agree.

Reproduced by copying the fixture to
`%TEMP%\vultra-20mtd-seq-mismatch`, flipping one byte in
`draw_2\rtv_after.bin`, and running:

```text
vultra_bench --translation-frame-sequence
  --draw-capture-dir %TEMP%\vultra-20mtd-seq-mismatch
  --frame-sequence-image %TEMP%\vultra-mismatch-final.bmp
  --json %TEMP%\vultra-mismatch-final.json
```

The run exited 3 and reported `success=false`, `outcome=replay-failed`,
`final_rendered_checksum=0xf2c6d30f04050f96`, but also
`image_exported=true`, `image_checksum=0xd3bee66eb0f86325` (draw 1's checksum),
empty `image_error`, and a 1920x1080 BMP with SHA-256
`CA34C8AFD83EE93AD3028E40F9F47F0D8D1BABD785F317F8B1D15DCAB51BF659` rather than
the final image's `B7AAD88A...`. The `success=false`/exit 3 correctly says the
replay failed, so this is not a false pass; it is a misleading artifact that
contradicts the README's "final replay image" claim and can send a reviewer to
the wrong frame. The code had the true final rendered pixels available
(`final_rendered_checksum` was computed), but discarded them.

Required fix: track the last expected draw's rendered pixels separately from
the feed pixels, and only export when the last expected draw actually produced
an image. Exporting the last draw's rendered pixels even when its comparison
failed is acceptable for debugging if documented; otherwise set `image_error`
and do not write a BMP. Never label an earlier draw's frame as final. Add a
regression test that passes an image path with the perturbed-feed or
altered-reference failure and asserts either no export or
`image_checksum == final_rendered_checksum`.

**M2 - `WriteBmp32` can return true without observing a final flush/close
failure.**

`WriteBmp32` writes the header and rows, checks `file.good()` at
`src/translate/image_export.cpp:91`, and returns true; the `ofstream` is then
destroyed and closes the file without checking whether the final buffered
flush succeeded. A close failure (disk full, quota, network-share drop) can
therefore leave a truncated BMP while `WriteBmp32` reports success,
`image_exported=true` and the CLI exits 0; the header still advertises the full
`8,294,454` bytes. This contradicts the header comment's "Returns false ...
on ... file failure" (`src/include/vultra/translate/image_export.hpp:10-12`).
The project's `platform::WriteTextFile` already does `file.flush(); return
file.good();` (`src/core/platform.cpp:455-462`), so the writer is inconsistent
with the surrounding convention.

Required fix: explicitly `flush` or `close` the stream and check the result
before returning true (and set `error` on failure). Removing the partial output
on failure is optional; an atomic temp-file-plus-rename would be stronger but
is not required for this experimental feature. A deterministic close-failure
test is difficult, but the existing invalid-extent/open-failure paths should be
covered by unit tests.

### Low

- **L1 - The opt-in test passes an active-code-page path into a UTF-8 API.**
  `tests/vultra_tests.cpp:7644` passes `image_path.string()` to
  `RunCapturedFrameSequence`, whose `image_path` string is interpreted as UTF-8
  and converted with `WideFromUtf8` (`src/translate/frame_sequence.cpp:553`).
  On Windows, `path::string()` uses the native narrow encoding (ACP, here
  1252), not UTF-8. The current temp directory is ASCII, so the test passes; a
  non-ASCII `%TEMP%` (for example a user name with non-Latin characters) would
  be mis-decoded. Use `platform::Utf8FromWide(image_path.wstring())`, or take a
  `std::filesystem::path` in the sequence API. The CLI path itself is correct;
  I verified `vultra-导出-é.bmp` end-to-end (see verified points).
- **L2 - The 2x2 header test checks only part of the header.**
  `tests/vultra_tests.cpp:7566-7613` checks the signature, file size, pixel
  offset, DIB size, width, height, bit count, bottom-up blue/white/red bytes and
  a size mismatch. It does not assert `biPlanes`, `biCompression`,
  `biSizeImage`, either PPM field, reserved fields, color-table fields, the
  top-right green pixel or the top row's alpha byte. The implementation is
  correct (I parsed all fields independently), but the test would not catch
  several header regressions. Add those assertions, plus zero-extent and
  >INT32 extent rejection.
- **L3 - The 1920x1080 test checks a pre-write checksum, not the written file.**
  `image_checksum` is computed from `previous_pixels` before `WriteBmp32`
  (`src/translate/frame_sequence.cpp:550-553`), and the opt-in test only
  compares it with `final_rendered_checksum` and the file size
  (`tests/vultra_tests.cpp:7644-7658`). A writer bug that preserved the size
  could pass the test. The 2x2 test covers basic layout and the committed
  evidence covers the actual artifact, but a small readback (parse the 54-byte
  header and spot-check a few pixels/rows) would make the opt-in test
  self-contained.
- **L4 - `cli-output.txt` is UTF-16 LE, so Git stores it as binary.**
  The file starts `FF FE` and has NUL bytes; Git reports it as `Bin` in both
  evidence commits. Its hash and content are valid, but it cannot be reviewed
  in a normal diff. Re-record it as UTF-8.
- **L5 - Several API/documentation details are implicit.**
  `image_export.hpp` does not say that the destination is truncated/overwritten,
  that parent directories are not created (unlike `platform::WriteTextFile`),
  or that 32-bit `BI_RGB` alpha is ignored by common decoders
  (`System.Drawing` loads the evidence as `Format32bppRgb`).
  `frame_sequence.hpp` does not say `image_path` is UTF-8 or that
  `image_checksum` is FNV-1a-64; the benchmark README (`:13`, `:47`),
  `BENCHMARKS.md:3484` and `KNOWN_ISSUES.md:1006` do document FNV. Add short
  comments to the public headers and a note that `image_checksum` is populated
  even when the BMP write fails, so callers must gate on `image_exported`.
- **L6 - Partial files are left on mid-write failure.**
  Because the target is opened with `trunc`, an existing file is destroyed
  before the new image is complete; if a row write fails, the function returns
  false but leaves a truncated BMP. The JSON correctly says
  `image_exported=false` and the CLI exits 2, so this is not a false success.
  Atomic write/cleanup is optional hardening.
- **L7 - The option is accepted outside the sequence mode and an empty path is
  silently a no-op.**
  `--frame-sequence-image` is parsed globally (`src/cli/main.cpp:1016-1022`)
  but only consumed in the `translation_frame_sequence` block (`:2055-2066`).
  Supplying it with another mode is silently ignored; supplying an empty path
  is accepted and exports nothing with no `image_error`. When the replay and the
  export both fail, the CLI returns 2 and prints only the image error, while the
  JSON carries both errors; that precedence is consistent with the stated
  "export failure exits 2" rule but should be documented. Add a guard/usage
  check. This matches the existing style for some options but is still a
  usability trap.
- **L8 - The dirty-build provenance wording is imprecise.**
  `run-summary.json:18` and `verification.txt:42` say "T-143 changes were
  uncommitted at link time". `effd553` and `f24dc44` were already committed;
  the uncommitted changes at link time were the `fa5bff2` path/evidence
  refresh. The `-dirty` label and source identity are honest, but the wording
  implies all T-143 source was uncommitted. Say "the path-API/evidence refresh
  was uncommitted at link time" if the evidence is revised.
- **L9 - Follow-ups already documented, not defects in this task.**
  BMP only (no PNG), synthetic fixture only (no live full-frame capture), one
  title/adapter, and no swapchain/overlay presentation are all explicitly
  marked experimental in `README.md`, `KNOWN_ISSUES.md` K-069,
  `PROJECT_STATE.md`, `COMPATIBILITY.md`, `BENCHMARKS.md` and `CHANGELOG.md`.
  They remain valid follow-ups.

Not a finding: the user-specified output path is not a path-traversal boundary.
The CLI writes exactly the path the local user supplies with normal filesystem
permissions; there is no untrusted caller or privilege transition here. It does
silently overwrite an existing file (L5/L6), which is a usability/data-loss
caveat rather than a traversal vulnerability.

## Verified-correct points

1. **BMP header and geometry are correct.** The 54-byte header parses as
   `BM`, `bfSize=8,294,454`, `bfReserved1/2=0`, `bfOffBits=54`, `biSize=40`,
   `biWidth=1,920`, `biHeight=1,080` (positive, so bottom-up), `biPlanes=1`,
   `biBitCount=32`, `biCompression=BI_RGB (0)`, `biSizeImage=8,294,400`,
   `biXPelsPerMeter=2,835`, `biYPelsPerMeter=2,835`, `biClrUsed=0`,
   `biClrImportant=0`. The regenerated header bytes are exactly the committed
   `bmp-header.txt` line.

2. **Bottom-up BGRA is correct.** I decoded the regenerated file, flipped the
   rows and swapped BGR back to RGB; the resulting 8,294,400 bytes are
   byte-identical to `draw_2/rtv_after.bin`. The FNV-1a-64 over that RGBA
   payload is `0xf2c6d30f04050f96`, matching `image_checksum`,
   `final_rendered_checksum` and the accepted T-137 composite. System.Drawing
   loads the file as 1920x1080 `Format32bppRgb`; pixel (0,0) is
   `ARGB(255,35,31,32)`, matching the top-left RGBA `(35,31,32,255)` of
   `rtv_after.bin`.

3. **The size/overflow guards are correct for the supported platform.**
   Zero extents are rejected; width/height above `INT32_MAX` are rejected;
   `width*height*4` is computed in 64 bits and capped at
   `UINT32_MAX - 54`, so `bfSize`, `biSizeImage` and the `uint32_t` casts cannot
   overflow. Row offsets and `width*4` fit in 64-bit `size_t` on the Windows
   x64 target, and 32-bpp rows need no padding. The one remaining robustness
   limit is that an enormous but size-consistent extent could throw
   `std::bad_alloc` while allocating `row`; it is not reachable from the CLI
   fixture.

4. **Export happens after the final comparison, and the successful-path
   semantics are coherent.** `final_match`, `final_max_delta`,
   `final_mismatched_pixels` and both final checksums are recorded before the
   export block (`src/translate/frame_sequence.cpp:530-537`). The export does
   not alter `result.success`; the CLI writes the JSON first, returns 2 on a
   nonempty `image_error`, prints the image path on success, and otherwise
   returns 3 for a replay mismatch or 2 for unsupported/setup failures
   (`src/cli/main.cpp:2084-2100`). I verified the normal success path (exit 0),
   an unopenable output path (exit 2, `image_exported=false`,
   `image_error="could not open the BMP output"`) and the failed-final-draw
   path (exit 3). The separation of replay `success` from `image_error` is
   reasonable for a library API, provided callers are told to check both.

5. **The CLI UTF-8 path conversion works, including non-ASCII paths.** I ran
   the command with an actual output path `...\vultra-导出-é.bmp`; the file was
   created as 8,294,454 bytes with SHA-256 `B7AAD88A...`, and the generated JSON
   report recorded the same Unicode code points. `wmain` builds
   `args` with `Utf8FromWide(argv[i])`, the sequence converts the string with
   `WideFromUtf8` and passes a temporary `std::filesystem::path` by const
   reference for the duration of the synchronous call; there is no lifetime
   bug. The only caveat is the test's use of `path::string()` (L1).

6. **The tests are correct in what they assert, and 165/0 reproduces.** The 2x2
   expectations are right: the first file row is the source bottom row
   (blue, white in BGRA), the last file row is the source top row (red at
   B=0/R=255), and the file-size field is 70. The opt-in sequence test prints
   `exported=1 width=1920 height=1080 checksum=f2c6d30f04050f96 error=`,
   asserts the 1920x1080 extent, the checksum match and the exact file size.
   A fresh run with `VULTRA_FRAME_SEQUENCE_TEST_DIR=%TEMP%\vultra-20mtd-seq`
   produced 165 passes, 0 failures, and its output was byte-for-byte identical
   to `tests-output.txt`. The BMP unit test and the opt-in test are both
   included in that run.

7. **The evidence is internally consistent and reproducible.** The recorded
   BMP SHA-256, size, header hex, `image_checksum`, decoder output, test output
   and binary hashes all match independent checks (details below). The
   `success=false`/exit-3 behavior on a failed replay is also honest; the
   evidence run itself is a successful two-draw replay.

8. **The documentation is appropriately scoped.** The README, `BENCHMARKS.md`,
   `CHANGELOG.md`, `PROJECT_STATE.md`, `COMPATIBILITY.md`, `KNOWN_ISSUES.md`
   K-069, `TASKS.md` and `docs/GOAL_STATUS.md` consistently describe this as an
   experimental synthetic-fixture BMP export, not live translation,
   presentation or a multi-adapter result. The "8.3 MB image is not committed"
   claim is true (`git ls-files '*.bmp'` is empty).

## Evidence assessment

The evidence is strong and, with the noted caveats, honest and reproducible:

| Artifact | Recorded | Independent check |
|---|---|---|
| BMP size | 8,294,454 bytes | 8,294,454 bytes; `54 + 1920*1080*4` |
| BMP SHA-256 | `B7AAD88AC4367EC104929563BDDC8F776081FEE52F8ADBEF810081D1BB9ECCAC` | Exact match on a freshly generated CLI BMP |
| Header hex | 54 bytes in `bmp-header.txt` | Exact byte-for-byte match |
| `image_checksum` | `0xf2c6d30f04050f96` | FNV-1a-64 over decoded RGBA and over `rtv_after.bin`; both match |
| Sequence report | `image_exported=true`, 1920x1080, empty `image_error`, `success=true` | Matches CLI output and the final draw's checksums |
| Decoder | `Format32bppRgb`, 1920x1080, pixel(0,0)=ARGB(255,35,31,32) | Reproduced with System.Drawing |
| Tests | 165 tests, 0 failures | Reproduced twice; output byte-identical to `tests-output.txt` |
| Test binary | `2B65446B8DD7FAFAF9DFE41F555E63A326A054B739DABED7C026B51588ACCE25` | Current `build\bin\vultra_tests.exe` matches |
| Bench binary | `52AEE8E2EE67905BEF5DA11F7CCBB2C0AB37CBF5BC4E62D3EFADC8BB6DB89A33` | Current `build\bin\vultra_bench.exe` matches |
| Evidence hashes | `tests-output=2CE4...`, `cli-output=67EE...`, `sequence-report=BF49...`, `bmp-header=5569...`, `decoder-check=9ACD...`, `README=9C62...`, `run-summary=7E94...` | All seven match the current files |
| 8.3 MB BMP committed? | No | `git ls-files '*.bmp'` empty; no untracked BMP in the repo |

`a8df25e` (landed during the review) adds only `decoder-check.txt` and refreshes
the README/run-summary/verification hashes; `git diff fa5bff2..a8df25e -- src
tests CMakeLists.txt` is empty. The evidence builds are labeled dirty because
the `fa5bff2` path/evidence changes were uncommitted at link time; the binary
hashes match the current binaries and the committed test output is
byte-identical, so the provenance is adequate. The only evidence-quality
issues are the UTF-16 `cli-output.txt` (L4) and the imprecise dirty-build
wording (L8).

## Required fixes

1. **M1:** Do not export a previous draw's pixels as the final image. Track the
   last expected draw's rendered pixels and either export those even on a
   comparison failure (documented as a diagnostic artifact) or skip the export
   with `image_error` when the final draw produced no image. Add the
   regression test described in M1.
2. **M2:** Flush/close the BMP stream and check the result before returning
   true; set `error` on a close/flush failure. Update the header contract if
   partial files may remain on mid-write failure.
3. **L2/L3 are recommended in the same change** because they are small and
   directly harden the new tests; L1, L4-L8 are optional follow-ups.

## Review limits

- I did not rebuild from HEAD. I used the pinned evidence binaries (both hashes
  match) and reviewed the committed source/test diff; a clean rebuild with
  warnings-as-errors was not independently performed.
- I did not run the live 20MTD capture or any multi-adapter configuration; the
  evidence fixture is the synthetic two-draw sequence described in the docs.
- I did not simulate a disk-full, quota or network-share close failure; M2 is a
  code-inspection finding against the stream contract. I did verify the open-
  failure path (exit 2, no `image_exported`).
- I did not run the tests with a non-ASCII `%TEMP%`; L1 is based on the Windows
  `path::string()` native-encoding behavior, while the CLI non-ASCII path was
  tested end-to-end.
- The test binary ran without a Smart App Control block in this review; the
  full suite was executed twice with the required environment variable.
- I did not audit the Vulkan replay internals beyond the existing accepted
  T-137/T-142 behavior and the `RunCapturedDrawReplay` success/rendered-pixels
  contract needed to evaluate the export point.

## Implementer response

The implementer accepts the verdict and applied the required fixes plus the test hardenings.

| Finding | Response |
|---|---|
| M1 failed final draw exports an earlier frame | **Fixed and executed.** The loop now tracks `final_pixels` from the last attempted draw separately from the chaining feed. A failed final draw exports its own rendered image; if it produced none, `image_error` is set and no earlier frame is written. The opt-in test corrupts draw 2's reference, then asserts the export checksum is draw 2's `0xf2c6d30f04050f96`, not draw 1's `0xd3bee66eb0f86325`. |
| M2 flush/close not checked | **Fixed.** `WriteBmp32` flushes, checks, closes, and checks `fail()` before reporting success; write/flush/close failures remove the partial file. |
| L2 2x2 test gaps | **Fixed.** The test now checks planes, compression, image size, both PPM fields, the zero color/important fields and the top-row alpha. |
| L3 written BMP content | **Fixed.** The 1920x1080 test decodes the written BGRA bottom-up payload back to RGBA and verifies its FNV-1a checksum equals `image_checksum`. |
| Evidence caveats | **Fixed.** `cli-output.txt` is now ASCII (no NULs); the evidence build is `2026-12-10T23:15:53Z a8df25eeb3c0-dirty` and the dirty-build wording names the review fixes. The 2x2 test uses `std::filesystem::path`, and a UTF-8 path was exercised manually. |

The suite remains 165/0; the BMP is byte-identical (`B7AAD88A...`).
