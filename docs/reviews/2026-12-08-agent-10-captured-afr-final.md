# Agent 10 final review — T-123 captured-frame AFR

## Scope

Final verification of T-123 after commits `eb39897` ("Close captured-frame AFR
loader and control gaps"), `9f95625` ("Test malformed captured-frame
manifests") and `0f2bfef` ("Regenerate captured-frame AFR evidence"), building on
`f5b4ccf`/`e49755c`. The reviewed state is `0f2bfef`; the working tree was clean
before this review, and the final evidence build is `9f9562582fd9`. Reviewed the
loader/checksum/name/malformed-line handling, partial-load clearing, capture
reset/truncation, forced-GPU-fallback guard, failure-report fields, native
checksums, cleanup guard, tests and documentation. The raw 20MTD frames remain
external; no source code was modified.

## Evidence checked

### Loader and manifest validation

`LoadCapturedFrameSequence` now uses a `fail` lambda that clears
`sequence.frames` and `sequence.checksums` before returning, while preserving
`capture_dir` (`captured_afr.cpp:105-114`). Empty lines and CRLF are handled
(`:120-124`); any non-empty malformed line is fatal (`:125`); sorted indices must
equal their positions (`:131-136`); the file name must equal
`frame_%04u.bin` for the entry index (`:150-164`); the exact size is required
(`:165-172`); and the native checksum must be nonzero and match the bytes
(`:179-186`). The native checksum is stored in `sequence.checksums` (`:198`) and
is now used for the report's `frame_checksums`
(`captured_afr.cpp:505`), so BGRA reports use the manifest/native value rather
than the converted RGBA value.

The expanded `captured_frame_sequence_load` test covers correct RGBA/BGRA loads,
a wrong size, non-contiguous indices, a bad checksum, a wrong file name, a zero
checksum, a two-frame partial load whose second checksum fails, and a malformed
line (`tests/vultra_tests.cpp:2657-2790`). The 9f95625 commit added the
malformed-line case.

Independent rejection fixtures all exited 3 with `frame_count=0`,
`outcome=captured-afr-failed` and a populated `capture_dir`:

- two-frame badsum fixture (frame 0 loads, frame 1 checksum fails):
  `captured frame checksum mismatch: frame_0001.bin`;
- zero checksum: `captured frame manifest is missing a checksum`;
- wrong file name: `captured frame file name does not match its index`;
- malformed line: `malformed frame capture manifest line`.

An absent `checksum` key is rejected earlier as a malformed line rather than
with the zero-checksum message; it is still fail-closed.

### Capture reset and truncation

The proxy now stores a static `sequence_dir` beside the sequence index
(`swapchain_wrapper.hpp:347-352`); when the capture directory changes, the
counter resets to zero. `manifest.txt` is deleted **before** the frame-0 file
write attempt (`:366-372`), so a failed frame-0 write cannot leave the previous
manifest appended to a new sequence; a failed delete or a read-only manifest is
still fail-closed by the loader's contiguity/name checks. These proxy changes
were code-inspected; no new live game capture was run in this round.

### Forced GPU fallback guard

`RunCapturedAfr` now rejects the forced GPU fallback control when the sequence is
temporally incompatible, has fewer than two frames, or has fewer than two GPU
contexts (`captured_afr.cpp:462-470`), destroys the contexts and returns
`captured-afr-failed` with the specific error. A single-GPU run on the full
capture exited 3, reported:
`forced GPU fallback requires a compatible sequence, at least two frames and two
GPUs`, with `capture_dir`, `force_gpu_fallback=true`,
`single_gpu_fallback=true`, `frame_count=16` and no presentation. A valid
two-GPU run with `--captured-afr-force-gpu-fallback` reported 8/16 fallbacks,
assigned `0,1,...`, effective all `0`, fallback flags `0,1,...`, 16/16
validated, 0 readback mismatches and `outcome=captured-afr-gpu-fallback`.

### Reports, ordering and evidence

The normal and failure paths now record `capture_dir`, thresholds and force
flags (`main.cpp:1948-1956`, `:2009-2013`). The normal report records native
frame checksums, temporal metrics, assigned/effective GPUs and fallback flags.
GPUs are sorted deterministically before context creation
(`captured_afr.cpp:427`). An independent normal 16-frame run reported 16/16,
0 readback mismatches, assigned/effective `0,1,...`, `fallback_frames=0`, p95
32.8085 ms (archived 32.7926 ms), and the expected capture-directory/threshold
fields.

All regenerated evidence reports use build `9f9562582fd9`; the archived normal
RTX 5060+3050 report is 16/16 with p95 32.7926 ms, the RTX 5060+AMD report is
16/16 with 0,2 alternation, and the forced GPU-fallback report is 8/16 with
effective GPU 0. The loader rejection reports carry the external capture paths
and zero frame counts; the forced single-GPU rejection carries its path and
`frame_count=16` with outcome failed. `9f9562582fd9` has the same source/tests as `0f2bfef` (the
diff is docs/evidence only).

### Cleanup guard and docs

`scripts/verify-cleanup.ps1` now SHA-256 pins the two allowed synthetic MRT DXBC
files (`:73-92`) and scans direct `%TEMP%\vultra-frames-*` directories for
`frame_*.bin` unless `-SkipTempFrames` is supplied (`:94-104`). With the
external `vultra-frames-20mtd` capture present the guard failed with
"temporary raw frame captures remain" and exited 1; with `-SkipTempFrames` it
reported `cleanup-check=ok`, `temp-frames=skipped` and exited 0. The raw frames
remain external and will be deleted after this review; the guard failure while
they are retained is expected.

The T-123 documentation now states nonzero checksums, contiguity, exact file
names, malformed/partial rejection, single-frame primary-only behavior, the
forced GPU-fallback guard and the cleanup scan. One docs typo remains at
`BENCHMARKS.md:2237-2238`: "varied from 32.8 to 32.8 to 38.8 ms".

## Findings by severity

### Critical

None.

### High

None.

### Medium

None. The three original Mediums are closed:

- continuity/uniqueness and file naming: `0,2`, wrong names and malformed lines
  all fail closed;
- checksum verification: zero/absent/mismatched checksums are rejected, partial
  loads are cleared, and BGRA verification uses native bytes;
- one-frame handling: a one-frame sequence reports
  `single_gpu_fallback=true`, reason "fewer than two frames" and outcome
  `captured-afr-single-gpu`.

The follow-up checksum residual (zero sentinel) is also closed: explicit
`checksum=0` now exits 3 with "captured frame manifest is missing a checksum",
and the unit test uses computed FNV values rather than zero.

### Low 1 — documentation typo in the p95 control range

`BENCHMARKS.md:2237-2238` says the archived controls varied "from 32.8 to 32.8
to 38.8 ms"; the intended range is 32.8 to 38.8 ms. The regenerated evidence
supports 32.7926/32.8801/38.8146 ms. Fix the duplicated "32.8 to". Low.

### Low 2 — the internal round-trip mismatch path remains untested

`--captured-afr-force-gpu-fallback` sets `ok=false` before calling
`ExecuteRoundTrip` (`captured_afr.cpp:468-478`), so it exercises the fallback
branch and reporting, but not the function's own false-on-`memcmp` path. That
path still returns false without setting a specific error (`captured_afr.cpp:338`),
so an actual primary readback mismatch can produce a blank or stale error suffix
at `:481-483`. The forced control and the archived 8/16 run are valid; this
remains a Low test/error-message gap. Accepted for the experimental scope.

### Low 3 — proxy reset/truncation changes are code-inspected only

The sequence-directory reset and pre-write manifest truncation are correct by
inspection, but this round replayed the existing external capture rather than
re-capturing a live game after the proxy change. No automated proxy test covers
the directory-change/failed-frame-0 cases. The loader's contiguity/name checks
fail closed on a mixed manifest. Accepted as a Low verification gap.

### Low 4 — cleanup scan scope and absent-checksum message nuance

The cleanup guard scans only direct `%TEMP%\vultra-frames-*` directories
(`scripts/verify-cleanup.ps1:94-104`); a differently named or nested capture
directory is not caught, and the raw frames are intentionally external. An
absent `checksum` key is rejected as a malformed line rather than "missing a
checksum" (zero gets the specific message), which is fail-closed but less
specific. Both are accepted operational/message nuances, not blockers.

## Verification performed

1. Confirmed `git status --short` was clean at `0f2bfef` and inspected
   `git show eb39897`, `9f95625` and `0f2bfef`; the source/test tree of build
   `9f9562582fd9` matches `0f2bfef` (docs/evidence-only diff).
2. Ran `build\bin\vultra_tests.exe`: **89 tests, 0 failures**.
3. Badsum fixture (two-frame manifest with a wrong second checksum): exit 3,
   `captured frame checksum mismatch: frame_0001.bin`, `frame_count=0`,
   `outcome=captured-afr-failed`.
4. Zero-checksum manifest: exit 3,
   `captured frame manifest is missing a checksum`, `frame_count=0`.
5. Wrong-file-name manifest: exit 3,
   `captured frame file name does not match its index`, `frame_count=0`.
6. Malformed-line manifest: exit 3, `malformed frame capture manifest line`,
   `frame_count=0`.
7. Single-GPU forced GPU fallback: exit 3, error
   `forced GPU fallback requires a compatible sequence, at least two frames and
   two GPUs`, `outcome=captured-afr-failed`.
8. Normal 16-frame run: exit 0, 16/16 presented/validated, 0 readback
   mismatches, assigned/effective `0,1,...`, `capture_dir`/thresholds present,
   p95 32.8085 ms (archived 32.7926 ms).
9. Forced GPU-fallback run: exit 0, 8/16 fallbacks, assigned `0,1,...`,
   effective all `0`, fallback flags `0,1,...`, 16/16 validated, 0 mismatches,
   outcome `captured-afr-gpu-fallback`.
10. Cleanup guard with the external frames present: exit 1, "temporary raw frame
    captures remain"; with `-SkipTempFrames`: exit 0, `cleanup-check=ok`,
    `temp-frames=skipped`. The raw frames remain external.
11. Inspected the regenerated reports: build `9f9562582fd9`, normal p95
    32.7926 ms, forced GPU fallback 8/16 effective 0, bad-checksum/non-contiguous
    rejection JSONs with capture paths and frame_count 0, and the forced
    single-GPU rejection with frame_count=16 and outcome `captured-afr-failed`.
12. Verified the final docs against the evidence and found only the duplicated
    p95 range typo at `BENCHMARKS.md:2237-2238`.

## Decision

**Accept as experimental.** The original three Mediums and the follow-up
checksum Medium are closed. The loader rejects zero/absent/mismatched checksums,
wrong names, malformed lines, non-contiguous indices and partial loads; the
capture reset/truncation and deterministic ordering are in place; the forced
GPU-fallback control works on two GPUs and refuses single-GPU/one-frame/
incompatible runs; failure reports carry the capture directory; native checksums
are reported; the cleanup guard scans captured frames and hash-pins the two
synthetic DXBC files. The final 89-test suite and the regenerated
`9f9562582fd9` evidence support the documented 16/16, 0-mismatch, p95 ~32.8 ms
result.

The remaining Lows are accepted for the experimental scope: the duplicated p95
range typo, the untested internal `ExecuteRoundTrip` mismatch path, the
code-inspected-only proxy reset/truncation, and the cleanup-scope/absent-message
nuances. The raw frames are external and will be removed after this review.
