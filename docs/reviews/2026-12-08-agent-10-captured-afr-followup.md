# Agent 10 follow-up review — T-123 captured-frame AFR hardening

## Scope

Follow-up to `docs/reviews/2026-12-08-agent-10-captured-afr.md`, reviewing commit
`f5b4ccf` ("Harden captured-frame AFR validation (T-123 review fixes)"), parent
`e49755c`. The scope is the three prior Mediums (indices/continuity, manifest
checksums, one-frame handling) and the actionable Lows: per-frame GPU fallback,
GPU ordering, threshold-flag validation, report fields, capture-manifest
truncation, cleanup coverage and DXBC allowlisting. The raw 20MTD frames remain
external; the external capture directory was replayed. No source code was
modified; verification used the existing `d1995ee4151d` build.

## Evidence checked

### Manifest continuity and checksums

`LoadCapturedFrameSequence` now rejects any parsed entry whose sorted `frame`
does not equal its position: `entries[i].index != i` returns "frame capture
indices are not contiguous from zero" (`captured_afr.cpp:126-133`). The
archived `...-reject-noncontiguous.json` records that error and
`outcome=captured-afr-failed`; an independent `0,2` manifest exited 3 with the
same message. A checksum is computed over the stored native bytes before BGRA
conversion (`:179-185`) and compared with the manifest value; the archived
`...-reject-bad-checksum.json` records "captured frame checksum mismatch:
frame_0001.bin", and an independent `0xdeadbeef` manifest exited 3.

The comparison is conditional on a nonzero manifest checksum:
`entry.checksum != 0 && native_checksum != entry.checksum`
(`captured_afr.cpp:181`). A manifest with `checksum=0` is accepted; an
independent one-frame replay exited 0 and reported the computed
`0xeb26e318d8b4948a`. The unit test still writes `checksum=0x0`
(`tests/vultra_tests.cpp:2678-2679,2692`), so it exercises the skip rather than
verification.

The loader stores the native checksum in `sequence.checksums`
(`captured_afr.cpp:196-198`), but `RunCapturedAfr` still recomputes
`frame_checksums` from the converted RGBA `sequence.frames`
(`captured_afr.cpp:491-494`). For format 28 the values match; for BGRA the
report checksum is the converted value, not the manifest/native value.

### Capture truncation

At the first captured frame the proxy now deletes an existing `manifest.txt`
before appending (`swapchain_wrapper.hpp:385-390`). The delete is inside the
`if (written)` block, after the frame-0 file write, and the static sequence
counter is not reset when the capture directory changes (`:346-350`). A fresh
process with a successful frame 0 therefore starts a clean manifest; a failed
frame 0 write, a failed `DeleteFileW`, or a directory change within one process
can still leave old entries or start at a nonzero slot.

### One-frame handling and GPU fallback

`RunCapturedAfr` now treats `frames.size() < 2` as a primary-only sequence:
`single_gpu_fallback=true`, reason "fewer than two frames", `gpu_count=1`
(`captured_afr.cpp:448-463`). An independent one-frame 1920x1080 replay exited
0, presented/validated 1/1 with `outcome=captured-afr-single-gpu`,
`single_gpu_fallback=true`, reason "fewer than two frames" and effective GPU 0.

`--captured-afr-force-gpu-fallback` sets
`force_secondary_roundtrip_failure`; secondary slots fail before the round-trip
and retry on the primary (`captured_afr.cpp:468-478`). The archived
`...-gpu-fallback.json` records assigned `0,1,...`, effective all `0`,
fallback flags `0,1,...`, `fallback_frames=8`, 16/16 presented/validated,
0 readback mismatches and `outcome=captured-afr-gpu-fallback`. The independent
run reproduced 8 fallbacks, effective 0 and 16/16.

### Normal run, ordering and report fields

`SortGpusForBenchmark(selected)` is now called before context creation
(`captured_afr.cpp:427`), so the primary/alternation order follows the stable
PCI order. The normal independent 16-frame run on `--gpus 0,1` reported 16/16,
0 readback mismatches, assigned/effective `0,1,...`, `fallback_frames=0`,
`outcome=captured-afr-validated`, and captured directory, thresholds
(`25`/`192`) and force flags. The archived normal RTX 5060+3050 report is 16/16,
0 mismatches, p95 32.8373 ms; the docs cite 32.837 ms. The RTX 5060+AMD report
is 16/16 with 0,2 alternation.

The threshold and force options now require the mode:
`captured_afr_options_set`, `captured_afr_force_fallback` and
`captured_afr_force_gpu_fallback` are included in the requirement check
(`main.cpp:1772-1774`). Independent `--captured-afr-max-delta 100` and
`--captured-afr-force-gpu-fallback` invocations without `--present-captured-afr`
both exited 2.

Success reports include `capture_dir`, `max_changed_percent`,
`max_delta_threshold`, `force_temporal_fallback` and `force_gpu_fallback`
(`main.cpp:2009-2013`). The rejection reports include the thresholds/force
flags but have `capture_dir=""` because the loader returns an empty
`CapturedFrameSequence` on error and `CapturedAfrToJson` takes the directory
from that sequence (`captured_afr.cpp:501-529`; archived rejection JSONs).

### Cleanup guard and evidence

`scripts/verify-cleanup.ps1:73-78` now allows exactly the two synthetic MRT
DXBC files, and `:94-104` scans `%TEMP%\vultra-frames-*` for `frame_*.bin`
files unless `-SkipTempFrames` is supplied. With the external capture present
the guard failed with "temporary raw frame captures remain" and exited 1; with
`-SkipTempFrames` it printed `cleanup-check=ok`, `temp-frames=skipped` and exited
0. The two tracked DXBC files are the 736-byte VS and 592-byte PS synthetic MRT
blobs; no unexpected tracked DXBC was found.

All new evidence reports use build `d1995ee4151d`; that source/test tree is
identical to `f5b4ccf` (the diff is docs/evidence only). The normal p95 is
32.8373 ms, the forced temporal control is 41.4813 ms, and the archived
rejection errors match the tested behavior.

## Findings by severity

### Critical

None.

### High

None.

### Medium 1 — checksum verification is bypassed by a zero manifest checksum

The prior checksum Medium is **only partially closed**. Nonzero mismatches are
rejected, including the archived `0xdeadbeef` case, but
`entry.checksum != 0` treats zero as "no checksum" (`captured_afr.cpp:181`).
A manifest with `checksum=0` was accepted, exited 0 and presented the frame;
the unit test still encodes this behavior by writing `checksum=0x0`
(`tests/vultra_tests.cpp:2678-2679,2692`). The capture emits the computed
FNV-1a hash and does not document zero as a sentinel, so a zero value is
malformed or deliberately edited rather than a valid native checksum. Require a
nonzero checksum (or an explicit test-only opt-out)
and update the tests to use actual hashes. Until then the claim that manifest
checksums are verified is conditional.

### Closed prior Mediums

The continuity Medium is **closed** for parsed manifests: a `0,2` manifest now
exits 3 with "frame capture indices are not contiguous from zero", and the
archived rejection report matches. The one-frame Medium is **closed**: a
one-frame sequence reports `single_gpu_fallback=true`,
`fallback_reason="fewer than two frames"` and
`outcome=captured-afr-single-gpu`, not `captured-afr-validated`.

### Low 1 — failure reports lose the capture directory and BGRA reports do not use the native checksum

The normal and GPU-fallback reports include `capture_dir`, thresholds and force
flags, but both rejection reports and independent rejection runs record
`capture_dir=""` because `LoadCapturedFrameSequence` returns
`CapturedFrameSequence{}` on error (`captured_afr.cpp:131,150,155,160,170,177,185`)
and `CapturedAfrToJson` reads the directory from that empty sequence
(`captured_afr.cpp:501-529`). The failure report also leaves
`temporal_compatible=true` by default. Set the capture directory and an
explicit unknown/false temporal state in the CLI failure path. Separately,
`sequence.checksums` is now native (`captured_afr.cpp:196-198`) but the report
recomputes from converted RGBA frames (`:491-494`), so a BGRA report's
`afr_frame_checksums` differ from the manifest even though the loader verified
the native bytes. Use `sequence.checksums` (or label the converted value)
consistently. Low.

### Low 2 — malformed manifest lines are still skipped and file names are not matched to indices

The parser still does `if (!ParseManifestLine(line, &entry)) continue;`
(`captured_afr.cpp:115`). A malformed trailing line therefore drops a frame
while leaving indices 0..N-1 contiguous, so the new check accepts a truncated
sequence. The loader also validates the index sequence but not that
`file=frame_0000.bin` corresponds to `frame=0`; a manifest can reorder files and
still pass if the checksums match the reordered contents. Reject malformed
non-comment lines and validate index/file correspondence. Low.

### Low 3 — manifest truncation is conditional and the sequence counter is process-global

The delete at `swapchain_wrapper.hpp:387-390` runs only after a successful
frame-0 file write; if that write fails, if `DeleteFileW` fails, or if the same
process switches to a new capture directory after frames have been captured,
the existing manifest can remain or the new sequence can start at a nonzero
slot. The normal new-process capture path is covered; the failure paths are not.
Truncate before writing frame 0 and reset/scope the sequence counter per capture
directory. Low.

### Low 4 — the forced GPU fallback can be a no-op and the internal round-trip failure path is not covered

`--captured-afr-force-gpu-fallback` only acts on `slot != 0`
(`captured_afr.cpp:468`). With one GPU, one frame or a temporal fallback the
sequence is already primary-only, so the flag reports
`force_gpu_fallback=true` with zero GPU fallbacks and a single-GPU/temporal
outcome. The archived two-GPU run is valid, but the control is not
self-verifying in those combinations. Also, the forced path sets `ok=false`
before `ExecuteRoundTrip`; the function's own false-on-`memcmp` path and its
empty/stale error string (`captured_afr.cpp:338`) remain untested. Warn/fail
when the forced control cannot run, and add a direct round-trip mismatch test.
Low.

### Low 5 — tests still use the checksum bypass and lack negative-path coverage

The suite remains 89 tests; the loader test writes `checksum=0x0`
(`tests/vultra_tests.cpp:2678-2679,2692`) and there are no unit tests for
non-contiguous indices, checksum rejection, one-frame behavior or the forced
GPU fallback. The archived evidence covers the CLI paths, but the zero-checksum
bypass is codified by the test rather than caught. Update the test manifests to
use real FNV values and add the negative cases. Low.

### Low 6 — cleanup guard scope and DXBC content are only partially enforced

The guard now scans only direct `%TEMP%\vultra-frames-*` directories for
`frame_*.bin` (`scripts/verify-cleanup.ps1:94-104`). A capture directory with a
different name, or frames outside that prefix, is not detected; the exact two
DXBC paths are allowlisted by name, not content hash, so the archived synthetic
manifest hashes are not enforced. The two current files are synthetic and the
guard passes with `-SkipTempFrames`, but the guard is not a general raw-frame or
DXBC-content check. Low.

## Verification performed

1. Inspected `git show f5b4ccf` and the complete source, test, docs, cleanup-guard
   and evidence diff; checked the index, checksum, truncation, single-frame,
   GPU-fallback, sort, CLI and cleanup paths.
2. Ran `build\bin\vultra_tests.exe`: **89 tests, 0 failures**.
3. Ran a `0,2` manifest (`review-captured-gap`): exit 3, error
   "frame capture indices are not contiguous from zero", outcome
   `captured-afr-failed`.
4. Ran a one-frame 1920x1080 manifest with `checksum=0xdeadbeef`: exit 3,
   error "captured frame checksum mismatch: frame_0000.bin" (the archived
   rejection uses `frame_0001.bin` and the same error).
5. Ran the same one-frame manifest with the correct native checksum: exit 0,
   1/1 presented/validated, 0 mismatches, `single_gpu_fallback=true`, reason
   "fewer than two frames", outcome `captured-afr-single-gpu`.
6. Ran the same one-frame manifest with `checksum=0`: exit 0, 1/1 validated,
   computed checksum `0xeb26e318d8b4948a`, outcome `captured-afr-single-gpu`
   (Medium 1 zero-checksum bypass).
7. Ran the forced GPU fallback:
   `--present-captured-afr --frame-capture-dir %TEMP%\vultra-frames-20mtd
   --gpus 0,1 --frames 16 --fps 30 --captured-afr-force-gpu-fallback`: exit 0,
   16/16, 0 mismatches, `fallback_frames=8`, assigned `0,1,...`, effective all
   `0`, fallback flags `0,1,...`, outcome `captured-afr-gpu-fallback`,
   `force_gpu_fallback=true`.
8. Ran the normal 16-frame probe: exit 0, 16/16, 0 mismatches,
   assigned/effective `0,1,...`, `fallback_frames=0`, outcome
   `captured-afr-validated`, `capture_dir`/thresholds/force fields present,
   p95 32.8147 ms (archived 32.8373 ms).
9. Confirmed `--captured-afr-max-delta 100` and
   `--captured-afr-force-gpu-fallback` without `--present-captured-afr` both
   exit 2 with the mode-requirement error.
10. Ran `scripts/verify-cleanup.ps1` with the external `vultra-frames-20mtd`
    capture present: exit 1, "temporary raw frame captures remain". With
    `-SkipTempFrames`: exit 0, `cleanup-check=ok`, `temp-frames=skipped`. The
    raw frames remain external.
11. Inspected all archived reports: build `d1995ee4151d`, normal 16/16 and
    32.8373 ms p95, forced temporal 41.4813 ms, GPU fallback 8/16 effective 0,
    single-GPU outcome, rejection errors. `d1995ee4151d` has the same
    source/tests as `f5b4ccf`.
12. Inspected the failure JSONs: thresholds/force fields are present but
    `capture_dir` is empty; checked the BGRA report-checksum path and the
    capture truncation guard by code inspection.

## Decision

**Accept as experimental for the archived 16-frame sequence and the new
controls; two of the three prior Mediums are closed.** The continuity check,
one-frame primary-only outcome, forced GPU fallback, stable GPU ordering,
threshold-flag validation, success-report fields, capture-manifest truncation
and cleanup scan work as described, and the archived evidence is internally
consistent.

**The checksum Medium remains open** because `checksum=0` bypasses the new
verification, and the unit test still uses zero. Fix that (require a nonzero
manifest checksum or add an explicit test-only opt-out, and update the test
values) before claiming manifest checksums are fully verified. The remaining
Lows are failure-report capture-directory/BGRA-checksum visibility, malformed
line/file-name validation, conditional manifest truncation, forced-control
no-op combinations, negative-path test coverage and cleanup/DXBC scope. None
invalidates the archived 16-frame evidence; the raw frames remain external.
