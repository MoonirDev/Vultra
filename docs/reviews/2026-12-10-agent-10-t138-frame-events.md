# Independent review - T-138/T-139 frame events and clear application

Reviewer: Agent 10 (independent review)
Date: 2026-12-10
Scope: commits `af49735` (`Record frame clear/copy/resolve events and stable
target IDs`), `480bef3` (`Apply between-draw clears in frame sequence replay`),
and `8f2dea6` (`Record frame event capture and stable target IDs`), plus the
current tree at `8f2dea6` and the status rows in `TASKS.md`,
`PROJECT_STATE.md`, `BENCHMARKS.md`, `COMPATIBILITY.md`, `KNOWN_ISSUES.md`
(K-065), `CHANGELOG.md`, and `docs/GOAL_STATUS.md`. The review covers the four
new device-context hooks, the stable RTV/resource ID maps, the new manifest
fields, `RunCapturedFrameSequence` clear application, the WARP event test, the
opt-in clear test, and the committed live artifacts. Previously accepted
T-136/T-137 work is not re-reviewed except where the new code depends on it.

Method: static review of `git show af49735`, `git show 480bef3`, `git show
8f2dea6`, and the current source; enumeration of `ID3D11DeviceContextVtbl` from
the installed Windows SDK 10.0.26100.0 `um\d3d11.h` (lines 8573-9644); direct
inspection of the surviving live capture in
`%TEMP%\vultra-20mtd-frame-events`; recomputation of the committed SHA-256
values; byte comparison of the committed live artifacts against the surviving
originals; an attempted run of `build\bin\vultra_bench.exe` and
`build\bin\vultra_tests.exe`; and a static trace of the opt-in clear test
against `%TEMP%\vultra-20mtd-seq\frame.txt`. No source, test, or tracked
documentation file was modified; this review file is the only new file.

## Verdict: accept with required fixes

T-138's capture plumbing is substantially correct, and the live evidence is
unusually strong: the vtable slots are right, the 3,216/33 event counts and the
162.9 MB capture size reproduce, the committed excerpt and manifests are
byte-identical to the surviving run artifacts, and the validator report
matches. The documentation is honest about the Smart App Control block, the
uncommitted binary capture, the process-wide log, and the unexecuted clear
test.

T-139 is **not accepted as validated**. Its only test is logically wrong for
the documented `range=1-2` capture: it writes a clear at `at_draw=1`, but the
implementation skips the first sequence entry (which is draw 1) and only
applies a clear that matches a later entry (draw 2). The test therefore cannot
produce the documented `applied_clears=1`; if it were executable it would fail
four assertions (H1). The clear application also ignores `rtv_id` and can apply
clears for unrelated process-wide targets (M1), assumes RGBA8 UNORM byte order
and encoding (M4), and the "stable" object IDs are address-keyed without
lifetime tracking (M2). These are fixable, but they must be fixed or explicitly
scoped before T-139 can be described as tested.

## Answers to the review questions

1. **Vtable slots:** correct. The installed SDK order is CopySubresourceRegion 46,
   CopyResource 47, ClearRenderTargetView 50, ResolveSubresource 57,
   ExecuteCommandList 58, FinishCommandList 114; IUnknown plus
   ID3D11DeviceChild occupy 0-6 and VSSetConstantBuffers is 7. Slot 55 is
   SetResourceMinLOD, so the initial ResolveSubresource choice would have
   patched the wrong method; the WARP test caught the missing event and the
   final code is right.
2. **ID maps:** the mutex, unique counters and separate RTV/resource domains
   are correct for concurrent use. The maps are raw-pointer keys with no
   removal or AddRef, so pointer reuse can make a new object inherit an old ID
   (M2). Numeric equality between an RTV ID and a resource ID is expected and
   harmless only if consumers respect the two namespaces.
3. **Event lines:** parseable and complete as documented. `at_draw` is the
   next *global* draw ordinal (DrawOrdinal is monotonic and never reset), not
   a per-frame ordinal; clear colors are six-decimal comma-separated floats;
   copy/resolve lines carry IDs and subresource indices; box coordinates are
   not recorded and the docs say so. `VULTRA_FRAME_EVENTS` wins over the
   `<VULTRA_DRAW_FULL_DIR>\frame_events.txt` fallback; the fallback is untested
   live (L3).
4. **Live evidence:** credible and independently reproducible from the
   surviving run directory. The 3,216 total / 33 in-range / one pre-draw clear
   counts, the 162.92 MB capture size, the excerpt, all three manifests
   (`rtv_id=1`, `rtv_resource_id=14`, format 28), the validator report and the
   committed hashes all check out; see the evidence assessment.
5. **Clear application:** the first-entry skip and the UNORM rounding are
   correct for the format-28 case, and the live pre-draw clear is already in
   `draw_0\rtv_before.bin` (all zero). The clear-application test is not correct
   for the documented `range=1-2` capture (H1), and the fill assumes RGBA8 UNORM
   rather than the supported sRGB/BGRA formats (M4).
6. **Documentation honesty:** the SAC block, the uncommitted 162.9 MB capture,
   the process-wide event log and the source-only clear test are all disclosed
   honestly. The exceptions are the stale generated `sequence_caveat` (L1), the
   `at_draw=1` expected-pass framing (H1), and the resource-ID-stability wording
   (L2).
7. **New High/Medium findings:** H1 (the clear test cannot pass against its
   documented capture), M1 (clear application ignores `rtv_id`), M2
   (pointer-reuse IDs), M3 (unconditional hot-path ID/env work and unbounded
   log), and M4 (RGBA8 UNORM-only clear fill). There is no new source-correctness
   High in the event capture itself.

## Findings

### H1 (new, High - T-139 test/evidence) the opt-in clear test cannot pass against its documented capture

`tests/vultra_tests.cpp:7480-7499` writes:

```text
at_draw=1 event=clear rtv_id=1 color=1.000000,0.000000,1.000000,1.000000
```

and asserts `applied_clears == 1`, `!cleared.success`, `!cleared.final_match`
and `cleared.final_mismatched_pixels > 0`. The documented opt-in capture is
`%TEMP%\vultra-20mtd-seq` (`docs/benchmarks/2026-12-10-frame-events-capture/
run-environment.txt:35-36`), whose committed counterpart
`docs/benchmarks/2026-12-10-frame-sequence-replay/frame.txt:1-3` is:

```text
range=1-2
draw=1 dir=draw_1
draw=2 dir=draw_2
```

The implementation at `src/translate/frame_sequence.cpp:221-236` applies clears
only inside `if (!previous_pixels.empty())`, and only when
`clear.at_draw == entry.first`:

- `i == 0`, entry ordinal 1: `previous_pixels` is empty, so the clear loop is
  never entered.
- `i == 1`, entry ordinal 2: `previous_pixels` is non-empty, but
  `clear.at_draw` is 1 and `entry.first` is 2, so the `continue` skips it.

The result is `applied_clears == 0`. The replay is then identical to the base
run that already passed (`success=true`, `final_match=true`,
`final_mismatched_pixels=0`), so all four new assertions fail. The test's
comment says "The captured draw-2 after image does not contain this clear",
which is exactly the case for a clear immediately before draw 2: the correct
ordinal for this capture is `at_draw=2`, not 1. A clear at `at_draw=1` is
before the first captured draw, and that state is already in the captured
`rtv_before.bin`, so the implementation's first-entry skip is the right
behavior; the test, not the clear loop, is wrong.

This went unnoticed because the test is opt-in (it returns immediately when
`VULTRA_FRAME_SEQUENCE_TEST_DIR` is unset), the executed 157-test binary
predates the clear block, and the binary containing the block is Smart App
Control-blocked. The absence of any `frame-sequence-clear` line in
`docs/benchmarks/2026-12-10-frame-events-capture/tests-output.txt` is consistent
with that history. The docs repeat the wrong expectation in
`docs/benchmarks/2026-12-10-frame-events-capture/README.md:67-71`,
`CHANGELOG.md:1789-1793`, `TASKS.md:154`, `PROJECT_STATE.md:96`, and
`docs/GOAL_STATUS.md:127-133`.

Required fix: use `at_draw=2` for the documented 1-2 capture (or point the test
at an explicit 0-2/0-1 capture and document it), then execute the test on a
non-blocked harness. If execution remains impossible, keep T-139 marked
source-only and remove the implied "this test would show applied_clears=1"
claim; do not promote T-139 to validated on the present evidence.

### M1 (new, Medium - clear application target) clears are applied without checking `rtv_id`

`ClearEvent` stores only `at_draw` and `color`
(`src/translate/frame_sequence.cpp:96-99`, parser at 101-137). The apply loop
matches only the ordinal (`:221-236`); it never parses the `rtv_id` that the
hook writes at `src/translate/device_wrapper.hpp:2971-2988`. The frame
validator groups targets only by format/extent/samples
(`frame-report.json:50`), so a "one target group" sequence can still contain
different resources of the same shape with different RTV IDs. The new manifest
fields `rtv_id`/`rtv_resource_id` (`src/translate/device_wrapper.hpp:725-731`,
`1751`, `1791-1792`) are available but unused by the sequence.

This is not hypothetical. The surviving full event log has clears for
`rtv_id=1`, `rtv_id=2` and `rtv_id=3`; at `at_draw=810` there are two clears
with different target IDs:

```text
at_draw=810 event=clear rtv_id=3 color=0.000000,0.000000,0.000000,0.000000
at_draw=810 event=clear rtv_id=2 color=0.152941,0.125490,0.188235,1.000000
```

A capture of a draw at ordinal 810 on either target would apply both clears to
the single color feed, with the last one winning, even though only one belongs
to the replayed draw. The live 0-2 range avoids this because its only clear is
at ordinal 0 and is skipped, but the code is presented as a general
`RunCapturedFrameSequence` feature.

Required fix: parse `rtv_id` into `ClearEvent` and apply a clear only when it
matches the rendered draw's primary RTV ID from `manifest.txt`; if the manifest
has no ID or the target is ambiguous, fail closed or skip with a reported
reason. Add a unit/WARP test with two clear lines at the same `at_draw` and
different `rtv_id` values, expecting only the matching one to be applied.

### M2 (new, Medium - stable ID validity) IDs are pointer-keyed and never retired

`FrameRenderTargetIds`/`FrameResourceIds` are raw-pointer maps
(`src/translate/device_wrapper.hpp:231-270`). They never remove entries and do
not AddRef, so they do not extend object lifetime, but a released RTV or
resource whose address is reused by a new object inherits the old numeric ID.
The comment at `:246-247` says "stable within one capture process"; that is
true for address identity, not for object identity. The documentation says
"stable IDs are assigned on first sight ... and reused for the process
lifetime" (`README.md:17-19`) without the aliasing caveat, and calls the
three manifests' `rtv_id=1` evidence of a shared target identity
(`README.md:55-57`). The 0-2 capture is only three draws, so it cannot
distinguish a persistent RTV from a per-draw view recreated at the same
address. The separate before/after checksums still support the chain; the ID
alone does not prove lifetime stability.

Thread safety itself is correct: both maps and both counters are protected by
the same mutex, and the live values are unique under concurrency. The RTV and
resource domains use separate maps and counters, so numeric equality across
domains (for example `rtv_id=1` and `src_id=1`) is expected and the field names
disambiguate it; consumers must not compare an RTV ID to a resource ID. That
namespace rule is not documented.

Recommended fix: store the assigned ID on the object itself with
`ID3D11DeviceChild::SetPrivateData`/`GetPrivateData` (object lifetime, no map
growth, no pointer reuse), with the map as a fallback if private data is
unavailable. At minimum, document that IDs are address-identity, not
lifetime-identity, and add a release/recreate test that records the intended
semantics.

### M3 (new, Medium - normal-mode hot path and unbounded state) IDs and the event path are evaluated with no capture enabled

The hooks are installed unconditionally: `WrapDevice`/`GetImmediateContext`
call `InstallDrawHooks` (`src/translate/device_wrapper.hpp:8512-8515`,
`8447-8452`; `src/translate/d3d11_proxy.cpp:106-120`, `186`, `222`). Every
`ClearRenderTargetView`, `CopyResource`, `CopySubresourceRegion` and
`ResolveSubresource` then calls `RenderTargetId`/`ResourceId`
(`device_wrapper.hpp:248-270`, called at `2975`, `2997`, `3015`, `3034`) and
`FrameEventPath` (`2710-2733`), even when neither `VULTRA_FRAME_EVENTS` nor
`VULTRA_DRAW_FULL_DIR` is set. That takes a process-global mutex, may allocate
a map entry, and performs two `GetEnvironmentVariableW` calls per command in
the ordinary rendering path. The ID maps are never cleared. This conflicts
with the repository rule to keep the rendering hot path free of blocking
operations and per-frame allocations, and it applies to normal runs, not only
to opt-in capture runs.

The event log is also unbounded. The live 15-second run produced 3,216 lines /
245,569 bytes and the log continued at later global ordinals; there is no event
counterpart to `VULTRA_DRAW_CAPTURE_LIMIT`. `LoadClearEvents`
(`frame_sequence.cpp:101-137`) reads the entire file through `ReadText` with no
size cap. The documentation discloses that the log is process-wide
(`README.md:64-66`, K-065), but not that it is unbounded or that the reader has
no cap.

Recommended fix: cache a `FrameEventCaptureEnabled()` flag and return before
ID assignment/formatting when capture is off, or gate the hooks at install
time; add a log cap or stop logging at the end of the captured range; bound
`LoadClearEvents` like the other capture readers. If this is deferred, record
it as a known limitation with the measured growth rate.

### M4 (new, Medium - clear color format) the fill assumes R8G8B8A8_UNORM

`frame_sequence.cpp:224-233` converts each float with `clamp(v, 0, 1) * 255 +
0.5` and writes the four bytes in R,G,B,A order, with no format check. The
per-draw replay supports DXGI formats 28 (R8G8B8A8_UNORM), 29
(R8G8B8A8_UNORM_SRGB), 87 (B8G8R8A8_UNORM) and 91 (B8G8R8A8_UNORM_SRGB)
(`src/translate/shader_probe.cpp:1108-1125`), and the Aperture sRGB path is a
supported replay path. For sRGB targets, D3D11 clears take a linear float and
store the sRGB-encoded value; writing `v * 255` stores linear bytes. For BGRA
targets, the memory order is B,G,R,A, so the current fill swaps red and blue.
The live 20MTD capture is format 28, so the evidence is unaffected, but the
clear path would silently produce a wrong intermediate image for a supported
sRGB or BGRA sequence.

Required fix: read the per-draw `rtv_format` and only apply the clear to
format 28, or implement the sRGB encoding and BGRA byte order for 29/87/91.
Fail closed or skip with a reported reason for unsupported formats, and
document the restriction.

### L1 (new, Low - stale generated caveat and old status text)

`FrameSequenceToJson` still emits
`"clears/copies/resolves and a stable target identity are not captured"`
(`src/translate/frame_sequence.cpp:329-333`). Clears are now applied, copies
and resolves are recorded (though not replayed), and stable IDs are recorded,
so this user-facing caveat is wrong for the current code. The T-137 sections
that repeat the old claim (`BENCHMARKS.md:3400-3403`,
`COMPATIBILITY.md:47`) are not marked as superseded by the new rows. Update
the caveat to say what is actually true: clears are applied when an ordinal
matches; copies/resolves are recorded but not replayed; IDs are address-stable
within the process.

### L2 (new, Low - WARP test coverage wording)

`README.md:20-23` says the WARP test "checks the event lines and ID stability".
`tests/vultra_tests.cpp:6434-6440` checks three clear lines, that the repeated
RTV keeps its ID, that the second RTV differs, and that copy/copy-subresource/
resolve events exist. It does **not** assert resource ID stability: the
`dst_id=2 src_id=1` and resolve `3/4` values are printed but never compared
across the two copy calls. It also never leaves `at_draw=0` (no draw occurs), so
the ordinal field is not exercised. Add explicit resource-ID and nonzero
ordinal assertions, or narrow the documentation claim.

### L3 (new, Low - commit message and fallback coverage)

The `af49735` commit message says the live `frame_events.txt` "has
clears/copies/resolves". The full surviving log has 3,170 clears, 33
copy_resource and 13 copy_subresource events, but **zero** resolve events; the
WARP test is the only resolve evidence. The committed docs correctly describe
the live in-range events as a clear plus copies, so only the commit message
overstates it. Also, the `VULTRA_FRAME_EVENTS`-absent fallback to
`<VULTRA_DRAW_FULL_DIR>\frame_events.txt` is not exercised by the live run
(both variables are set) or by the WARP test (only the event variable is set);
mark the fallback untested or add a small unit test.

### L4 (Low - live sequence unchanged is inferred, not executed)

The increment contains no `--translation-frame-sequence` run for the new 0-2
capture; the claim that its sequence is unchanged is inferred from the single
pre-draw clear. The inference is sound: the clear is at `at_draw=0`, the replay
skips the first entry's clears, and the captured `draw_0\rtv_before.bin` is all
zero (verified below). But it is not an executed T-139 run, and the docs should
not let that inference stand in for the missing clear test.

## Verified-correct points

1. **Vtable slots are correct.** From `d3d11.h` (SDK 10.0.26100.0), the
   interface order is IUnknown 0-2, ID3D11DeviceChild 3-6, VSSetConstantBuffers
   at 7, CopySubresourceRegion at 46, CopyResource at 47, ClearRenderTargetView
   at 50, ResolveSubresource at 57, ExecuteCommandList at 58, and
   FinishCommandList at 114. The implementation checks and patches exactly
   those slots (`device_wrapper.hpp:3521-3524`, `3548-3555`). The initial choice
   of 55 would have patched `SetResourceMinLOD` (a float getter) and left
   ResolveSubresource unhooked; the WARP test caught the missing event and the
   final slot 57 is right. This is a positive example of the WARP test earning
   its place.

2. **ID map concurrency is sound.** Both maps and the two `next` counters are
   under one mutex; IDs are unique under concurrent calls; the maps hold raw
   pointers without AddRef, so they do not extend COM object lifetime. The
   resource ID read from `GetResource` in the manifest path is the same
   underlying object address used by the copy hooks, which is why the live
   manifest's `rtv_resource_id=14` matches the log's copy source `14`.

3. **Event lines are parseable and the ordinal semantics are coherent.**
   `at_draw` is the *next global draw ordinal*, not a per-frame ordinal:
   `DrawOrdinal` is a single atomic incremented by `NextDrawOrdinal`
   (`device_wrapper.hpp:3056-3058`) and is never reset; the per-frame
   `FrameDrawOrdinal` (which is reset at Present) is a separate counter
   (`2741-2775`). The live log confirms the global sequence 0,1,2,3,... and the
   clear at `at_draw=0` precedes draw 0. The surviving `draw_0\rtv_before.bin`
   is 8,294,400 zero bytes and `rtv_before == rtv_after`, consistent with the
   transparent-black clear before a zero-height viewport draw. The clear/copy/
   resolve field formats are whitespace/key-value parseable; the color is six
   decimal comma-separated floats; `box=1` records presence only, as documented.

4. **Event path precedence is as documented.** `VULTRA_FRAME_EVENTS` wins;
   otherwise the full-draw directory plus `\frame_events.txt`
   (`device_wrapper.hpp:2710-2720`). The live run sets both variables to the
   same path, so it does not exercise the fallback (L3).

5. **Clear application skips the first entry deliberately.** The first draw
   uses its captured `rtv_before.bin` as the upload image
   (`src/translate/shader_probe.cpp:3542`, and equivalent paths), so applying a
   between-draw clear before it would double-apply captured state. The skip is
   correct; the test's ordinal is what is wrong. The UNORM rounding
   `value * 255 + 0.5` with clamping is the correct byte conversion for
   format 28 clear values, and the fill happens before the temp
   `rtv_before.bin` is written (`frame_sequence.cpp:221-252`).

6. **The live evidence is credible and reproducible from the surviving run.**
   See the evidence assessment below.

7. **Documentation is honest about the main limitations.** The Smart App
   Control block (README:68-70, K-065, TASKS:154, PROJECT_STATE:96,
   GOAL_STATUS:130), the uncommitted 162.9 MB capture (README:59-60,
   verification.txt:47-50, K-065), the process-wide log (README:64-66), and the
   source-only clear test are all stated. The only honesty gap is that the
   documented expected result of the clear test is not achievable against the
   documented capture (H1), plus the stale generated caveat (L1).

## Evidence assessment

I found the original `%TEMP%\vultra-20mtd-frame-events` directory still
present and used it to check the committed claims independently:

- **Counts:** `frame_events.txt` has exactly 3,216 lines, exactly 33 with
  `at_draw` in 0-2, 3,170 clear lines, 33 copy_resource, 13 copy_subresource,
  and 0 resolve lines. The in-range split is 8 events at ordinal 0 (7
  copy_subresource + 1 clear), 8 copy_resource at ordinal 1, and 17 events at
  ordinal 2 (11 copy_resource + 6 copy_subresource). One in-range clear:
  `at_draw=0 event=clear rtv_id=1 color=0.000000,0.000000,0.000000,0.000000`.
- **Excerpt:** the committed `frame_events-excerpt.txt` is byte-for-byte equal
  to the 33 in-range lines extracted from the full log.
- **Committed manifests and run output:** the live `frame.txt`,
  `frame-report.json`, `validate-output.txt`, and all three
  `draw_*/manifest.txt` files hash identically to the committed copies
  (`frame.txt` A6C49B4D..., frame-report 9EB6A578..., validate-output
  64484477..., draw_0 61889516..., draw_1 A5DD8962..., draw_2 F736D9B5...).
  Each manifest has `rtv_id=1 rtv_resource_id=14 rtv_format=28`, 1920x1080,
  one sample; the validator reports `valid=true`, 3 draws, one group, 2 chained
  pairs, 0 mismatches.
- **Capture size:** 170,837,485 bytes = 162.92 MB, matching the claimed
  162.9 MB. The event log itself is 245,569 bytes.
- **Clear consistency:** the recorded pre-draw clear is transparent black and
  the captured draw-0 before image is all zeroes; the three draws share the
  same `rtv_id`/resource ID and the validator's before/after checksums chain
  (0x97d30483e5dd6325 -> 0xd3bee66eb0f86325 -> 0x21b354e55478f604).
- **Test output:** `tests-output.txt` has 157 tests, 0 failures, includes the
  event lines and `[ PASS ] frame_events_record_clear_copy_resolve_ids`, and
  its SHA-256 matches verification.txt. It has no `frame-sequence-clear` line,
  so the clear block did not execute.
- **Build provenance:** the build string
  `2026-12-10T21:10:23Z 959cc98ebab7-dirty` predates the `af49735` commit by
  about a minute and is consistent with the stated "source committed after the
  build" explanation. It is not a clean-tree build, which the docs disclose.

The one evidence caveat is that the full 3,216-line event log is not committed;
only its excerpt and hash are. I could verify the surviving log, but a future
reviewer cannot re-derive the total from the repository alone. The docs say
this explicitly, so it is a review limitation rather than a finding.

## Review limits

- I could not execute the changed binaries. Both `build\bin\vultra_bench.exe`
  and `build\bin\vultra_tests.exe` are blocked by Application Control
  ("An Application Control policy has blocked this file"), consistent with the
  reported Smart App Control block. The current `vultra_tests.exe` contains the
  `frame-sequence-clear` string, so the T-139 test was compiled into a linked
  binary, but it was not run. H1 is a static proof, not a dynamic one; no
  attempt was made to bypass the policy.
- I did not rerun 20 Minutes Till Dawn, create a game capture, or exercise
  Vulkan/GPU replay. The live evidence comes from the surviving original run
  directory, not a fresh run; cross-adapter and long-run behavior are untested.
- I did not rebuild from a clean tree; the blocked binaries are evidence that
  the source compiled, not that the test suite passed on this machine.
- The exact Device Guard exit code 4551 was not reproduced; I observed the
  policy block at process launch. The documentation's description is
  consistent with that behavior.
- The full event log is uncommitted; its surviving copy could in principle
  differ from the original run. The committed excerpt, manifest and validator
  hashes, and their byte-identity with the surviving outputs, reduce that risk
  but do not eliminate it.

## Required fixes

Before T-138/T-139 are treated as reviewed and validated:

1. **H1:** Fix the opt-in clear test to use `at_draw=2` for the 1-2 capture
   (or an explicitly constructed 0-2/0-1 capture), execute it on a non-blocked
   harness, and update README/TASKS/PROJECT_STATE/CHANGELOG/GOAL_STATUS. If it
   still cannot execute, keep T-139 explicitly unvalidated and remove the
   expected-pass framing.
2. **M1:** Filter clear events by `rtv_id` against the draw manifest's primary
   RTV, or fail closed when the target is ambiguous; add a two-target test.
3. **L1:** Update the `sequence_caveat` and the old T-137 status text so they
   do not say clears/stable IDs are uncaptured.
4. **Before using clear application beyond the tested 20MTD 0-2 format-28
   capture:** implement or explicitly scope the M2 pointer-identity caveat, the
   M3 capture-enabled gating/log cap, and the M4 format/sRGB/BGRA handling.
   These can be documented as limitations for the current one-capture claim,
   but they must not be presented as general behavior.
5. **L2/L3:** Either strengthen the WARP assertions (resource ID stability,
   nonzero ordinal) and test the fallback path, or narrow the documentation
   claims accordingly.

## Implementer response

The implementer accepts the verdict and applied the required fixes.

| Finding | Response |
|---|---|
| H1 | **Fixed and executed.** The clear test now writes `at_draw=2` (the second entry in the `range=1-2` fixture), patches the two fixture manifests with `rtv_id=1`, and asserts `applied_clears=1` plus a final mismatch. The test executed on the allowed build: `frame-sequence-clear outcome=replay-failed ... applied=1 final_match=0 mism=2073600`, `[ PASS ] frame_sequence_replays_opt_in_chain`, 157 tests / 0 failures. |
| M1 | **Fixed.** `ValidateCapturedFrame` parses `rtv_id`; the sequence fails closed if a clear event is present and any draw manifest lacks `rtv_id`, and applies a clear only when `clear.rtv_id` equals that draw's `rtv_id`. The test uses the same `rtv_id=1` on both draws and the event. |
| L1 | **Fixed.** The sequence JSON `sequence_caveat` and the T-137 status rows now say T-138 captures clears/copies/resolves and stable IDs; the sequence applies clears only and does not replay copies/resolves. |
| M2/M3/M4 | **Documented as scoped limitations.** K-065 records pointer-keyed ID aliasing after release, unconditional ID/event work and the unbounded process-wide log, and the clear fill's RGBA8 UNORM assumption (sRGB/BGRA not handled). The current claim is one 20MTD range-28 capture, not general behavior. |
| L2/L3 | **Partially addressed.** The WARP test checks RTV ID stability across repeated clears and exercises clear/copy/copy-subresource/resolve; resource-ID stability and the fallback path are not separately asserted. The docs are narrowed to the tested one-target range. |

The clear test executed after the fix; the earlier SAC block lifted for this
build. The 162.9 MB capture and full event log remain uncommitted. 157 tests,
0 failures on the executed build.
