# Frame-sequence image export (T-143)

Status: experimental, synthetic two-draw 20MTD fixture. This exports the final
replayed image; it is not general translation or presentation.

## Change

- Added `WriteBmp32`: a dependency-free 32-bit bottom-up BMP writer (BGRA rows,
  `BITMAPINFOHEADER`, `BI_RGB`). It rejects zero extents, extent/header
  overflow and pixel-size mismatches.
- `RunCapturedFrameSequence` accepts an optional image path. After the last
  draw it exports the final RGBA image, records `image_exported`, `image_path`,
  `image_width`, `image_height`, `image_checksum` (FNV-1a of the RGBA pixels)
  and `image_error`.
- `vultra_bench --translation-frame-sequence --frame-sequence-image <bmp>`
  writes the image and reports it in the JSON. An export failure exits 2.
- `WriteBmp32` flushes and closes the file before reporting success; write,
  flush or close failures remove the partial file.
- A failed final draw exports that draw's attempted image, never the previous
  draw's image; if the draw produced no image, `image_error` is set.

## Executed coverage

- Full suite: 165 tests, 0 failures. New `bmp32_export_header_and_pixels`
  checks the 2x2 BMP header, file size, BGRA order, bottom-up rows and an
  invalid-size rejection.
- The opt-in two-draw sequence exports a 1920x1080 BMP and asserts
  `image_checksum == final_rendered_checksum`; it also decodes the written BMP
  back to RGBA and checks the FNV checksum.
- A failed-final-draw control corrupts draw 2's reference image and verifies
  the export carries draw 2's rendered image (`0xf2c6d30f04050f96`), not draw
  1's (`0xd3bee66eb0f86325`).
- An early-failure control locks draw 2's `texture_chain.bin`; the sequence
  fails at the copy step with no image exported and a nonempty `image_error`.
- CLI run on the synthetic fixture:

```text
exit=0
image_exported=true image_width=1920 image_height=1080
image_checksum=0xf2c6d30f04050f96
final_rendered_checksum=0xf2c6d30f04050f96
BMP size=8294454 bytes (54 + 1920*1080*4)
BMP SHA-256=B7AAD88AC4367EC104929563BDDC8F776081FEE52F8ADBEF810081D1BB9ECCAC
```

The checksum matches the accepted T-137 two-draw composite
(`0xf2c6d30f04050f96`), so the exported image is the same final image the
sequence validated. A standard decoder (`System.Drawing.Bitmap`) loads the BMP
as 1920x1080 `Format32bppRgb`; `decoder-check.txt` records that.

## Limits

- Synthetic two-draw fixture only; one title/adapter; not a live full-frame
  replay.
- BMP only (no PNG); the 8.3 MB image and the fixture's binary captures are not
  committed. The header hex, size, SHA-256 and checksum are the evidence.
- `image_checksum` is FNV-1a over RGBA, not a cryptographic hash; the BMP file
  SHA-256 is recorded separately.
- The export is a file artifact, not swapchain presentation or overlay.
- Copies/resolves that write the replayed resource still fail closed.

## Files

- `tests-output.txt` - 165-test run with the BMP and image-export lines.
- `cli-output.txt` - CLI run with `--frame-sequence-image`.
- `sequence-report.json` - report with the image fields.
- `bmp-header.txt` - first 54 BMP bytes, size and SHA-256.
- `decoder-check.txt` - System.Drawing decoder dimensions/pixel format.
- `run-summary.json`, `verification.txt` - provenance and hashes.
