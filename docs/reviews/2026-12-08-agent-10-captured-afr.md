# Agent 10 review — T-123 captured-frame AFR with temporal guard

## Scope

Independent review of commit `e49755c` ("Add captured-frame AFR with temporal
guard (T-123)"), parent `39f4caf`. Reviewed the bounded Present capture in
`src/translate/swapchain_wrapper.hpp`, the loader/temporal/GPU-round-trip code in
`src/benchmark/captured_afr.cpp` and
`src/include/vultra/benchmark/captured_afr.hpp`, the `--present-captured-afr`
CLI branch, the two new tests, the cleanup-guard change and the T-123
docs/evidence. The raw 16-frame 20MTD capture remains outside the repository;
the archived manifest and reports were inspected, and the external capture was
replayed.

The feature is an offline captured-frame probe: real Present backbuffers are
loaded, checked with a pixel-change temporal heuristic, copied through each
assigned GPU, then presented through the primary swapchain with pacing and
readback validation. It is **not** live in-game AFR, a shader re-render,
TAA/motion-vector analysis, concurrent submission or zero-copy interop. No
source code was modified; verification used the existing `1444b226f7cb` build
and temporary reports.

## Evidence checked

### Proxy capture and manifest

`VULTRA_PROXY_CAPTURE_DIR`/`VULTRA_PROXY_CAPTURE_FRAMES` are read in
`CaptureBackBuffer` (`swapchain_wrapper.hpp:331-345`). The frame limit defaults
to 8 and is accepted only in the range 1..256 (`:334-342`); only
`B8G8R8A8_UNORM`/`R8G8B8A8_UNORM` surfaces are captured (`:343-345`). A
process-local `std::atomic` sequence index and `std::mutex` serialize numbering
and file writes (`:346-350`); only slots below the limit allocate and copy a
full packed frame (`:350-388`). The file is `frame_%04u.bin` (`:361`), the
manifest line records frame/width/height/format/checksum/file (`:371-387`), and
the manifest is appended with `OPEN_ALWAYS`
(`AppendCaptureLine`, `:21-28`). The existing per-Present checksum log is
preserved (`:391-403`).

The external capture directory `$env:TEMP\vultra-frames-20mtd` contains 16 files
of 8,294,400 bytes each (1920x1080x4) and a manifest identical to
`docs/benchmarks/2026-12-08-captured-afr-real-frames-manifest.txt`: indices
0..15, format 28 (`DXGI_FORMAT_R8G8B8A8_UNORM`), 1920x1080, with checksums. No
frame `.bin` files are tracked (`git ls-files`); the archived manifest contains
metadata only. The report's `afr_frame_checksums` exactly match the 16 manifest
checksums, and the manifest matches the external capture.

### Loader and temporal guard

The loader parses `key=value` manifest tokens (`captured_afr.cpp:28-59`), sorts
entries by frame index (`:110-120`), truncates to `max_frames` if requested
(`:125-127`), validates consistent width/height/format (`:128-142`), rejects
parent-path names (`:143-147`), requires the exact `width*height*4` file size
(`:153-162`), reads the bytes, swaps BGRA to RGBA (`:170-174`), packs to
`uint32_t` and records a checksum (`:175-180`). The two tests cover a basic
RGBA sequence, one BGRA pixel, and a size mismatch
(`tests/vultra_tests.cpp:2657-2707`).

`AnalyzeCapturedFrames` computes, for each adjacent pair, changed pixels (any
channel differs), maximum changed-pixel fraction, maximum per-channel delta and
mean channel delta (`captured_afr.cpp:185-233`). Compatibility requires both
`max_changed_fraction <= max_changed_percent/100` and
`max_delta <= max_delta_threshold` (`:234-242`). The archived 16-frame sequence
reports 14,194 changed pixels, fraction 0.0068451 (0.6845%), max delta 178 and
mean delta 0.05642, matching the docs' 0.68%/178/0.056.

### GPU round-trip and fallback

Each selected usable GPU gets a `vk::Device`, an R8G8B8A8 image, host-visible
upload/readback buffers, a command buffer and a fence
(`captured_afr.cpp:341-371`). A round-trip copies the host frame into the upload
buffer, barriers the image from UNDEFINED to TRANSFER_DST, copies buffer→image,
barriers TRANSFER_DST→TRANSFER_SRC, copies image→buffer, submits, waits on the
fence and compares the readback bytes (`:259-321`). Images are discarded and
re-uploaded each frame; the first barrier uses UNDEFINED deliberately. All
contexts are waited and their image/buffers/fence/command buffer destroyed on
success and on the per-frame failure path (`:323-339`, `:451-464`); partial
setup is also destroyed (`:363-369`). Device and resource destruction nulls the
handles, so repeated cleanup is safe.

Frames are assigned `frame % gpu_count` (`:436-439`). A secondary round-trip
failure retries on `contexts[0]` and records a per-frame fallback
(`:441-458`); a primary failure is fatal. Temporal incompatibility or fewer than
two contexts sets `single_gpu_fallback` and forces `gpu_count=1`
(`:429-437`). The archived normal runs alternate 0,1 (RTX 5060+3050) and 0,2
(RTX 5060+AMD) with zero fallbacks; forced/threshold/single-GPU runs use all
primary effective GPUs. A one-frame `--validation` run exited 0 with no Vulkan
validation errors.

### CLI, outcomes and reports

`--present-captured-afr` requires `--frame-capture-dir`, is exclusive with the
other presentation modes, and is not subject to the multi-GPU-only check
(`main.cpp:1751-1767`). `--frames` defaults to the captured frame count when
not supplied (`:1975-1978`). The normal report records captured size/format/
count, temporal metrics, `single_gpu_fallback`, `fallback_reason`,
`fallback_frames`, `afr_gpus`, assigned/effective GPU per frame, fallback flags
and checksums (`:1995-2058`). The outcome is
`captured-afr-validated`, `captured-afr-single-gpu`,
`captured-afr-temporal-fallback` or `captured-afr-failed` (`:2052-2058`). An
early failure writes a `CapturedAfrToJson` report and returns 3
(`:1937-1956`); the normal report is written before exit 0/3 (`:2068-2082`).

### Controls and evidence

The archived normal RTX 5060+3050 report
(`docs/benchmarks/2026-12-08-captured-afr-rtx5060-rtx3050.json`) records 16/16
presented/validated, 0 readback mismatches, assigned/effective
`0,1,0,1,...,0,1`, temporal-compatible, 30.00027 fps and p95 paced 38.4028 ms.
The RTX 5060+AMD report is 16/16 with 0,2 alternation. The forced report is
16/16, effective GPU 0 only, `single_gpu_fallback=true`, reason
`forced temporal fallback`, outcome `captured-afr-temporal-fallback`, 0
mismatches. The max-delta-100 report is the same with reason
`inter-frame change exceeds the temporal threshold`. The single-GPU report is
16/16 with reason `fewer than two usable GPUs` and outcome
`captured-afr-single-gpu`. All archived reports use build
`1444b226f7cb`; that source/test tree is identical to `e49755c` (the diff is
docs/evidence only).

### Documentation and cleanup

`BENCHMARKS.md:2190-2247`, `DECISIONS.md:317-336`, `KNOWN_ISSUES.md:540-546`,
`TASKS.md:124`, `PROJECT_STATE.md:144`, `docs/GOAL_STATUS.md:19` and
`CHANGELOG.md:813-830` consistently describe offline captured-frame AFR,
host-staged uploads, a copy round-trip rather than a shader re-render, a
pixel-change heuristic rather than TAA/motion-vector detection, primary-only
fallback and no live in-game/concurrent/zero-copy mode. The numbers match the
archived reports. The commit message says p95 32.935 ms, while the archived
report and docs say 38.403 ms; the archived report is authoritative, and an
independent run measured 32.784 ms, so this is ordinary pacing variance rather
than a docs error.

`scripts/verify-cleanup.ps1:70-74` now allows tracked DXBC matching
`docs/benchmarks/2026-12-08-mrt-synthetic-*.dxbc`. The two current files are the
736-byte VS and 592-byte PS synthetic MRT probe, with in-repo
`shaders/mrt_probe.vert/frag`; no game data was found. The guard currently has
zero unexpected tracked DXBC. However, the allowlist is a wildcard rather than
the two exact files, and the archived synthetic-DXBC manifest names
`shader_0_vs.dxbc`/`shader_1_ps.dxbc` rather than the tracked filenames, so the
guard does not tie the exception to the recorded hashes.

## Findings by severity

### Critical

None.

### High

None.

### Medium 1 — captured-frame continuity and uniqueness are not validated

`LoadCapturedFrameSequence` sorts entries by `frame` and truncates to
`max_frames` (`captured_afr.cpp:117-127`), but never checks that indices are
unique, start at zero, or form a contiguous sequence. It also does not require
the `file` name to correspond to the index. A manifest containing frames 0 and
2 was accepted as a two-frame sequence; the run exited 0, reported 2/2
validated, `captured-afr-validated` and a temporal max delta of 182. A consumer
cannot tell from the report that frame 1 was missing.

The capture side can create exactly this condition: `sequence_slot` is consumed
before the file write (`swapchain_wrapper.hpp:346-350`), but the manifest line
is appended only when the write succeeds (`:364-387`), so a failed frame leaves
a gap. `AppendCaptureLine` opens with `OPEN_ALWAYS` (`:21-28`) and the capture
does not truncate an existing manifest, so rerunning into the same directory
appends duplicate indices and mixes old/new runs. The static sequence counter is
process-local and shared by all swapchains (`:346`), so multiple same-size
swapchains can interleave frames. The archived 16-frame manifest is clean
(0..15), but the loader does not enforce the "consecutive" property the feature
depends on.

Require unique, contiguous indices (and matching file names), reject malformed
lines instead of skipping them, and start each capture with a fresh manifest or
a run identifier. Report the indices so a gap is visible.

### Medium 2 — manifest checksums are parsed but never verified

`ParseManifestLine` parses `checksum` into `FrameEntry::checksum`
(`captured_afr.cpp:24,41-53`), but no code reads that field again. The loader
computes its own `sequence.checksums` from the file bytes
(`captured_afr.cpp:179-180`) but never compares them with the manifest. The
loader test writes `checksum=0x0` and still expects the frames to load
(`tests/vultra_tests.cpp:2678-2679,2692`). I changed a manifest checksum to
`0xdeadbeef`; the one-frame sequence still loaded, exit 0, and the report showed
the computed checksum `0xeb26e318d8b4948a` rather than the manifest value.

The archived evidence is internally consistent: all 16 report checksums equal
the manifest checksums, so the real capture is trustworthy. The loader,
however, would silently accept a same-sized corrupted or substituted frame.
Verify the manifest checksum against the raw file bytes before the BGRA swap
(the loader currently hashes after conversion, so BGRA would need a pre-swap
hash). Fail closed on mismatch.

### Medium 3 — a one-frame sequence is treated as temporally compatible and "validated"

`AnalyzeCapturedFrames` returns `compatible=true` by default when
`frames.size() < 2`, setting only the reason to "single frame or empty
sequence" (`captured_afr.cpp:189-192`). `RunCapturedAfr` rejects only an empty
sequence (`:381-385`), so a one-frame capture proceeds. With a single real
1920x1080 frame and two GPUs, the run exited 0, presented/validated 1/1 with
`outcome=captured-afr-validated`, `temporal_compatible=true`,
`single_gpu_fallback=false` and assigned/effective GPU `0`. No AFR alternation
or temporal comparison occurred.

Reject sequences with fewer than two frames, or mark them incompatible and
report an explicit single-frame outcome. The temporal reason is honest, but the
top-level outcome currently overstates the validation.

### Low 1 — report completeness and schema differ between success and failure

The normal report records the temporal metrics but not the configured
`max_changed_percent`/`max_delta_threshold` or the capture directory
(`main.cpp:1995-2058`; the thresholds are set at `:1931-1932`). The
max-delta-100 archived report therefore shows `temporal_max_delta=178` and
`temporal_compatible=false`, but not that the threshold was 100; only the docs
and command identify the control. The normal report also lacks
`capture_dir`/manifest identity. The early-failure report uses
`CapturedAfrToJson` (`captured_afr.cpp:469-498`) with `gpus`,
`assigned_gpu`, `effective_gpu`, `frame_fallback` and `frame_checksums`, while
the normal report uses `afr_gpus`, `afr_frame_assigned_gpu`,
`afr_frame_effective_gpu`, `afr_frame_fallback` and `afr_frame_checksums`
(`main.cpp:2012-2051`). The early-failure path prints the report path even when
`WriteTextFile` fails (`main.cpp:1948-1956`). Record the thresholds and capture
identity, check the early-failure write result, and use one field schema for
both paths. Low.

### Low 2 — the per-frame secondary fallback is unexercised and its outcome is not reflected

The code retries a failed secondary round-trip on `contexts[0]`, increments
`fallback_frames` and records assigned/effective GPUs
(`captured_afr.cpp:441-458`). Every archived report has `fallback_frames=0` and
identical assigned/effective vectors. The forced and max-delta-100 controls set
`force_temporal_fallback`/`temporal_compatible=false`, which forces
`gpu_count=1` before any secondary round-trip; they are mode-level temporal
fallbacks, not the per-frame secondary-failure path. The CLI outcome ignores
`captured.fallback_frames` (`main.cpp:2052-2058`), so a future run with a
secondary failure would still report `captured-afr-validated`. In addition,
`ExecuteRoundTrip` returns false on a readback `memcmp` mismatch without setting
`error` (`captured_afr.cpp:320`), so a primary round-trip mismatch can produce a
blank or stale error suffix at `:449-450`. Add a forced round-trip-failure
control, an outcome such as `captured-afr-validated-with-fallback`, and a
specific mismatch error. Low.

### Low 3 — GPU ordering is not stabilized before assigning the primary

`RunCapturedAfr` selects GPUs in the order supplied by `gpu_list`
(`captured_afr.cpp:395-404`) and never calls `SortGpusForBenchmark`, unlike
T-122 and the other benchmarks. The first selected GPU is the primary used for
presentation, so without an explicit `--gpus 0,1` the primary and alternation
order can follow unstable enumeration order. The archived explicit-index runs
are correct, but the default multi-GPU path is not deterministic. Sort by the
stable PCI order before selecting the primary. Low.

### Low 4 — the temporal threshold flags are accepted without `--present-captured-afr`

The mode requirement at `main.cpp:1764-1766` covers `--frame-capture-dir` and
`--captured-afr-force-fallback` only; `--captured-afr-max-changed` and
`--captured-afr-max-delta` are parsed at `:546-560` but omitted from that check.
Running `vultra_bench --captured-afr-max-delta 100` alone fell through to the
default benchmark, created a benchmark report and exited 0. Include both
threshold flags in the requirement check. Low.

### Low 5 — the cleanup guard is broader than the two allowed DXBC files and does not see `.bin` capture frames

The tracked-DXBC check now allows any path matching
`docs/benchmarks/2026-12-08-mrt-synthetic-*.dxbc`
(`scripts/verify-cleanup.ps1:70-74`), not just the two known synthetic files.
The current exception is legitimate (736/592-byte VS/PS blobs from the in-repo
`mrt_probe` shaders), but a future game-derived DXBC renamed into that prefix
would pass; the archived synthetic-DXBC manifest's names/hashes are not checked.
More importantly, the temp scan at `:79-86` only looks for `*.bgra`, while T-123
writes `frame_*.bin` (`swapchain_wrapper.hpp:361`). The external capture
directory still contains 16 raw 8.3 MB game frames; the cleanup check would not
report them. The raw frames are intentionally external in this design, but if
temporary raw outputs are expected to be removed, extend the guard/scan (or
require the capture directory in `ExpectedRawPaths`) and document retention.
Low.

### Low 6 — test coverage is limited to the happy-path helpers

The two new tests cover the temporal arithmetic and a basic RGBA/BGRA/size
loader path (`tests/vultra_tests.cpp:2630-2707`). They do not cover missing or
malformed manifests, unsupported formats, path traversal, checksum mismatch,
non-contiguous/duplicate indices, a single-frame sequence, or the CLI/GPU
fallback. The checksum test writes `0x0`, which codifies Medium 2. The loader
also has no cap on `width*height` before computing
`width*height*4` (`captured_afr.cpp:136`), so a malformed manifest can drive an
oversized allocation. Add negative tests and a size cap. Low.

## Verification performed

1. Inspected `git show e49755c` and the complete source, test, docs and evidence
   diff; checked the capture limit/sequence, loader, temporal, round-trip,
   fallback, CLI and cleanup-guard code.
2. Ran `build\bin\vultra_tests.exe`: **89 tests, 0 failures**.
3. Ran the normal 16-frame captured-AFR probe on GPUs 0,1:
   `--present-captured-afr --frame-capture-dir $env:TEMP\vultra-frames-20mtd
   --gpus 0,1 --frames 16 --fps 30`: exit 0, 16/16 presented/validated, 0
   readback mismatches, assigned/effective `0,1,...,0,1`, temporal metrics
   14,194/0.0068451/178/0.05642, outcome `captured-afr-validated`. The
   independent p95 was 32.784 ms; the archived report is 38.4028 ms.
4. Ran the forced control (`--captured-afr-force-fallback`): exit 0, 16/16,
   0 mismatches, effective GPU 0 only, `single_gpu_fallback=true`, reason
   `forced temporal fallback`, outcome `captured-afr-temporal-fallback`.
5. Ran the max-delta-100 control (`--captured-afr-max-delta 100`): exit 0,
   16/16, 0 mismatches, effective GPU 0 only, reason
   `inter-frame change exceeds the temporal threshold`, outcome
   `captured-afr-temporal-fallback`.
6. Inspected all five archived JSONs: build `1444b226f7cb`, 16/16 counts,
   0 mismatches, assigned/effective sequences, temporal metrics and fallback
   outcomes match the docs. The 5060+3050 report is p95 38.4028 ms; the
   5060+AMD report is 16/16 with 0,2 alternation.
7. Read the external capture manifest and checked 16 files of 8,294,400 bytes;
   the manifest matches the archived manifest and every report checksum matches
   the manifest. No raw `.bin` frames are tracked by Git.
8. Reproduced a one-frame 1920x1080 capture: exit 0, 1/1 validated,
   `temporal_compatible=true`, `single_gpu_fallback=false`, outcome
   `captured-afr-validated` (Medium 3). Changing its manifest checksum to
   `0xdeadbeef` still loaded and exited 0 (Medium 2). A manifest with indices 0
   and 2 was accepted, validated 2/2 and reported `captured-afr-validated`
   (Medium 1).
9. Ran a one-frame `--validation` captured-AFR run: exit 0, no Vulkan validation
   errors in the output.
10. Confirmed `--captured-afr-max-delta 100` without a presentation mode runs
    the default benchmark and exits 0 (Low 4); `--frame-capture-dir` alone exits
    2 with the mode-requirement error.
11. Confirmed the cleanup guard currently sees two tracked DXBC files and zero
    unexpected ones; the 16 raw `.bin` frames remain in the external temp
    capture, and the guard only scans `*.bgra` (Low 5).
12. Confirmed `1444b226f7cb` has the same source/tests as `e49755c` (the diff is
    docs/evidence only).

## Decision

**Accept as experimental for the archived 16-frame sequence and its controls.**
The real 20MTD sequence is consecutive (0..15) and internally consistent, the
temporal metrics and max-delta-100/forced controls behave as documented, the
normal and AMD pair present/validate 16/16 with zero readback mismatches, the
single-GPU outcome is explicit, and the docs are honest about the offline,
host-staged, copy-round-trip, pixel-heuristic scope. No Critical or High
defects were found.

The three Mediums are loader/capture integrity issues that do not invalidate the
archived evidence but prevent treating an arbitrary capture directory as a
trustworthy consecutive sequence: continuity/unique indices (M1), manifest
checksum verification (M2) and rejection/handling of one-frame sequences (M3).
Fix those before general capture use. The Lows are report schema/threshold
visibility, the unexercised per-frame secondary fallback, stable GPU ordering,
threshold-flag validation, cleanup-guard coverage of the new `.bin` frames and
negative-path tests. The raw frames remain external as documented; only the
manifest and reports are archived.
