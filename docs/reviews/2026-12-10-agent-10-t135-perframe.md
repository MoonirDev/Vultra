# Independent review — T-135 Aperture per-frame sprite matching

Reviewer: Agent 10 (independent review)
Date: 2026-12-10
Scope: code commit `4ee082e` (`Add opt-in per-frame Aperture sprite
matching`; `src/translate/device_wrapper.hpp`, `tests/vultra_tests.cpp`),
evidence commit `c86615d` (`Record per-frame Aperture sprite replacement
evidence`) and `docs/benchmarks/2026-12-10-aperture-sprite-perframe/`.
Prior context reviewed where the new path depends on it:
`docs/benchmarks/2026-12-10-aperture-sprite-norebind/`,
`docs/reviews/2026-12-10-agent-10-t135-sprite-blit-r3.md`, the T-109
per-frame review/`K-052e`, and T-135 in `TASKS.md`. Accepted increments 1-3
and the helper-side KMT import/render code are not re-reviewed except where
the per-frame path reuses them.

Method: static review of the two commits and the current source/tests/docs;
direct inspection of the committed draw log, helper log, benchmark report and
environment; SHA-256 recomputation for the hashed evidence files; commit/build
timestamp checks; a CodeIntegrity event-log check for the claimed Smart App
Control block; targeted execution of the existing
`build\bin\vultra_tests.exe` (SHA-256
`CE24A208080431F5A303BFD6F54F78CDAEC3FA662DC1363F3EAD70E8852075D2`) with
result `152 test(s), 0 failure(s)`; and a check that the built
`vultra_d3d11_proxy.dll` contains the new environment-variable string. I did
not rebuild, rerun the game, or independently execute the live GPU path. No
source, test or tracked documentation file was modified; this review file is
the only new file.

## Verdict: accept

No new High or Medium finding. The `per_frame_match` expression implements the
intended flag matrix and preserves the old global-ordinal behavior for the
Aperture sprite path and the preflight when the new flag is absent. The
committed live log supports four repeated replacement executions at four
distinct global ordinals, not one replacement plus retries, and the two
discarded draws are fail-closed. The remaining findings are Low: one evidence
metadata error, several precision/interpretation issues in the new docs,
a stale test count in `PROJECT_STATE.md`, and a narrow unit-test/evidence
traceability gap. None of these changes the runtime contract or invalidates
the live result.

## Findings

### High

None.

### Medium

None.

The process-global frame ordinal and reset event remain a structural residual
for multi-context, multi-device, multi-swapchain, deferred-context and
`IDXGISwapChain2::Present2` use. That residual was already found and accepted
for the general per-frame matcher in the T-109 review
(`docs/reviews/2026-12-10-agent-10-t109-perframe.md:165-182`, re-review at
`:408-410`, `KNOWN_ISSUES.md:657-663`, `COMPATIBILITY.md:52`). It is not newly
introduced here, and the new path is scoped to one immediate context/swapchain
by the evidence. It should be referenced from the Aperture evidence README
(see L3).

### Low

#### L1 (new, Low) — `run-summary.json` labels a local timestamp as UTC

`docs/benchmarks/2026-12-10-aperture-sprite-perframe/run-summary.json:35`
records `"helper_start_utc": "2026-12-10T13:09:44Z"`. The helper log starts at
local `13:09:44` (`vulkan-log.txt:1`), the host time zone is UTC-06:00, and the
benchmark/build timestamps are UTC (`bench-output.txt:1`,
`shader-report.json:2`: build `2026-12-10T19:08:57Z`). The actual helper start
was therefore `2026-12-10T19:09:44Z`, about 47 seconds after the recorded
build, not six hours before it. This is a provenance metadata error, not a
result error. Correct the field (or label it local) before treating the
summary as a time-ordered run record.

#### L2 (new, Low) — the README uses "replacement" for prepares and infers a sprite-content change that the full-target checksum does not isolate

`docs/benchmarks/2026-12-10-aperture-sprite-perframe/README.md:87-88` says
"six replacements took several seconds", but the run has six prepares/helper
replays and four replacements (`README.md:71-72`,
`verification.txt:15-23`). The helper was invoked for the two discarded frames
as well. The cost statement is directionally correct but should say "six
prepares/helper replays" and note that each replay creates two Vulkan
instance/device sequences (the log has twelve `created logical device` lines
for six replay lines), not one.

`README.md:89-90` says "The two mismatched frames show the sprite content
changes". The gate compares the full resolved 1280x720 target checksum before
the blit (`src/translate/device_wrapper.hpp:7379-7453`); a background or other
target-content change would produce the same `match=0`. The evidence proves
the live reference differed (`522d282b,eab9d591,8d65f21c,b15a7d11` versus the
captured `56bf7d97,36a2a9e2,166ed019,983f19f9`), not specifically that the
sprite changed. Say "the live full-target reference differed" instead.

#### L3 (new, Low) — the Aperture evidence README does not restate the known process-global frame-boundary limit

The new path uses the same process-global `FrameDrawOrdinal()` and named
event as the general per-frame matcher (`src/translate/proxy_counters.hpp:18-46`,
`src/translate/device_wrapper.hpp:2576-2605`). Any wrapped swapchain's
Present/Present1 signals the same process-wide event
(`src/translate/swapchain_wrapper.hpp:112-114`, `:197-201`), and every hooked
draw on any context consumes it and advances the ordinal, including deferred
contexts (`device_wrapper.hpp:3068-3069`, `3096-3097`, `3118-3119`,
`3137-3138`, `3151-3152`, `3167-3168`). A second device/swapchain or a
deferred recording can therefore reset or advance the ordinal mid-frame.
`IDXGISwapChain2::Present2` is forwarded to the real object and does not
signal (`swapchain_wrapper.hpp:59-77`). These are documented residuals in
`KNOWN_ISSUES.md:657-663` and `COMPATIBILITY.md:52`, but the Aperture evidence
README's Limits section (`README.md:83-93`) does not point at them. Add one
sentence, e.g. "The tested path is one immediate context and the wrapped
Present/Present1 path; K-052e's process-global/deferred/multi-swapchain and
Present2 residuals apply." This is a documentation-scope issue; the live run
does not exercise those cases.

#### L4 (new, Low) — `PROJECT_STATE.md` still reports 146/146 unit tests

`PROJECT_STATE.md:72` still says `Unit tests | 146/146 pass`, while the same
file's T-135 row (`:92`), `TASKS.md:150`, `BENCHMARKS.md:3326`,
`COMPATIBILITY.md:45`, `KNOWN_ISSUES.md:796`, `CHANGELOG.md:1716-1718` and
`docs/GOAL_STATUS.md:98` report 152 registered tests. The current binary runs
152 tests. This is a pre-existing stale row, but the increment updated the
file and should have reconciled it. Update the row to the current 152-test
status and the Smart App Control caveat.

#### L5 (new, Low) — the unit test covers only flag parsing, not the gating matrix

`tests/vultra_tests.cpp:6279-6302` verifies that
`LiveRenderApertureSpritePerFrameEnabled()` accepts exactly `1` and rejects
`0`/`true`. It does not test the `per_frame_match` decision itself
(`src/translate/device_wrapper.hpp:3013-3018`) for the combinations in
question: default, live-only, postdraw-only, sprite-without-per-frame,
sprite+per-frame, preflight, postdraw off, and live render off. The expression
is simple and I verified it statically, but a regression here would silently
change the replacement ordinal. Extracting a small pure predicate
(e.g. `ShouldUseFrameOrdinal(live, postdraw, preflight, sprite, per_frame)`)
and testing the truth table would close this gap without touching the live
path.

#### L6 (new, Low) — the per-frame test result and investigation counts lack raw artifacts

The evidence directory contains no per-frame `tests-output.txt` comparable to
`docs/benchmarks/2026-12-10-aperture-sprite-norebind/tests-output-postreview.txt`.
The 151/152 claim is corroborated by the CodeIntegrity event log (event 3077
at local 13:09:29, `vultra_tests.exe` attempting to load
`vultra_dxbc_spirv.exe`), and I reproduced a later 152/152 run, but the raw
per-frame test output and test-binary hash are not committed. The 12-second
investigation's 80 resets / 8,775 draws / 48 sprite hits are also only stated
in `README.md:12-18`, `run-environment.txt:36-41` and
`run-summary.json:23-31`; the investigation log itself is not committed, and
`run-environment.txt:36` explicitly says the investigation is "not part of the
replacement evidence". The
live draw log is sufficient for the core repeated-match claim, so this is
traceability, not a correctness defect. Commit the per-frame test output and,
if the 80/48 counts are retained as supporting evidence, the investigation
log or a reproducible extraction script.

#### L7 (new, Low) — the in-source comment says the sprite is "replaced on every frame", but the content gate can discard frames

`src/translate/device_wrapper.hpp:3010-3012` says the flag switches to the
within-frame ordinal "so the sprite is replaced on every frame (the
shader/argument gate still applies to each match)." The live run discarded 2
of 6 prepared frames on a live-reference mismatch (`README.md:71-79`), and the
source has no per-frame poison/wrong control. The parenthetical acknowledges
the shader/arg gate but not the content/checksum gate. Reword to "so the
sprite can be matched once per frame; every match must still pass the
shader/arg and live-reference checks." This is comment accuracy, not behavior.

#### L8 (new, Low) — "48 hits, one per frame" is not reconciled with 80 resets

The investigation counts are 80 `postdraw-frame-reset` lines and 48 sprite
shader-pair hits (`README.md:12-18`, `run-summary.json:23-31`). The derived
status text says "48 hits ... one per frame at within-frame ordinal 0"
(`BENCHMARKS.md:3362-3364`, `CHANGELOG.md:1706-1707`, `TASKS.md:150`,
`PROJECT_STATE.md:92`). Forty-eight hits in 80 reset intervals cannot mean
every frame had a hit. State "48 of 80 reset intervals had one hit at
ordinal 0" if that is what the uncommitted log shows, or explain the other 32
intervals (sprite absent, different draw type, or capture start/stop). The
live run's six sprite draws all show `postdraw-frame=0`, so the tested path is
clear; this is a precision issue in the investigation summary, not a defect in
the live result.

## Verified correct — explicit answers to the review questions

### 1. The `per_frame_match` boolean is correct for the flag combinations

`src/translate/device_wrapper.hpp:3013-3018` computes:

```text
per_frame_match = live && postdraw && !preflight &&
                  (!sprite || per_frame)
```

The resulting ordinal is `frame_ordinal` when true and the global `ordinal`
otherwise. The truth table is:

| Live | Postdraw | Preflight | Sprite | Per-frame | Match ordinal | Behavior |
|---|---|---|---|---|---|---|
| 0 | any | any | any | any | global | pre-draw/default path, unchanged |
| 1 | 0 | any | any | any | global | pre-draw fallback, unchanged |
| 1 | 1 | 0 | 0 | any | within-frame | pre-existing normal post-draw per-frame path |
| 1 | 1 | 0 | 1 | 0 | global | old Aperture sprite single-draw match |
| 1 | 1 | 0 | 1 | 1 | within-frame | new Aperture per-frame match |
| 1 | 1 | 1 | any | any | global | test-only preflight keeps global ordinal |
| 1 | 1 | 0 | 0 | 1 | within-frame | per-frame flag is a no-op; normal path already per-frame |

The `!sprite` row is important: the old normal post-draw path was already
per-frame, so the new flag does not change it. The old single-draw behavior
the change is meant to preserve is the Aperture sprite path (and the pre-draw
path), both of which keep the global ordinal when `PERFRAME` is absent. I
found no combination in which the new flag changes the default or preflight
behavior.

### 2. The Present/Present1 reset works for the tested path, with known residuals

`src/translate/swapchain_wrapper.hpp:112-114` and `:197-201` call the optional
direct reset and `SignalFrameReset()` before forwarding Present/Present1.
`src/translate/d3d11_proxy.cpp:160-162` passes `ResetFrameDrawOrdinal` for the
`D3D11CreateDeviceAndSwapChain` path; the DXGI factory path
(`src/translate/dxgi_proxy.cpp:168-172`, `204-213`, `228-232`, `283-287`)
signals through the named event. `src/translate/proxy_counters.hpp:18-46`
creates a process-local, auto-reset event; `NextFrameDrawOrdinal`
(`device_wrapper.hpp:2587-2605`) consumes it before the first hooked draw of
the next frame, stores 0, and then increments.

The live draw log is direct evidence that reset happened between the sprite
draws: six sprite draws at global ordinals 2-7 all report
`postdraw-frame=0` (`draw-perframe.txt:9,16,21,27,33,39`). Because
`FrameDrawOrdinal` is a process-global monotonic counter unless reset, those
zeros cannot occur without five resets in that eight-draw window. The injected
blit uses `originals->draw` (`device_wrapper.hpp:5950-5955`), so it does not
advance either ordinal; the log's global indices stay consecutive
(0-7).

The 80 resets / 48 hits investigation is consistent with this but is not
committed as raw evidence (L6), and the "one per frame" summary is
unreconciled with 48 hits over 80 resets (L8). The reset is not proven under
multiple immediate contexts, deferred contexts, multiple swapchains,
`Present2`, or event-creation failure. Those are the accepted K-052e residuals,
not new failures. Within the tested single-context/wrapped-Present path, I
found no race or stale-event defect: an unconsumed auto-reset event simply
resets the next draw, and multiple Presents between draws coalesce to one
reset, which is benign for an ordinal-0 match.

### 3. The evidence supports repeated replacements, not one replacement plus retries

The draw log has four distinct global ordinals with a full replacement
sequence:

- global 4: prepared, `postdraw-frame=0`, `match=1`,
  `post-blit-match=1`, `replaced` (`draw-perframe.txt:19-24`);
- global 5: same sequence (`:25-30`);
- global 6: same sequence (`:31-36`);
- global 7: same sequence (`:37-42`).

Globals 2 and 3 are the two discards: `match=0` with the live reference
`522d282b,eab9d591,8d65f21c,b15a7d11`, then `discarded-mismatch`, with no
`post-blit-match` and no `replaced` line (`draw-perframe.txt:12-13`,
`:17-18`). The code path confirms fail-closed behavior: the blit is inside
`if (match)` and the mismatch branch only writes
`aperture-sprite=discarded-mismatch`
(`src/translate/device_wrapper.hpp:7453-7457`, `7576-7578`). The helper log
has six replay lines, one per prepare, all with
`validation_enabled=1 ... validation_errors=0`
(`vulkan-log.txt:8,24,40,56,72,88`). The benchmark report has 11 captured
frames, 0 capture errors and the expected first/last checksums
(`shader-report.json:4,16-19,33`).

Caveat: the per-frame run has no poison/wrong-sprite control, and the four
`post-blit-match=1` lines are consistency checks because the target already
contained the captured sprite before the blit; a no-op blit would also pass
that check (the prior r3 review made the same point for the normal run). The
`replaced` lines do prove that `BlitColorTextureToRtv` was called and returned
success, and the prior single-draw poison evidence proves that function writes
when called. The per-frame evidence therefore supports four repeated
replacement executions at four distinct draw calls; it does not independently
prove four distinct visual changes. The docs' static-snapshot limit and "no
per-frame poison/wrong control" statement are accurate.

### 4. The documentation is mostly honest, with the Low precision issues above

The new docs correctly disclose:

- the dirty build id `ef111cb27d01-dirty` and the timing-based source identity
  (`README.md:33-36`, `run-summary.json:17-22`, `BENCHMARKS.md:3366-3368`);
- one title, one loading-sequence draw pattern, one adapter
  (`README.md:85-86`, `run-summary.json:7-15`);
- the static captured sprite and that only identical live references are
  replaced (`README.md:89-90`, `run-summary.json:64`);
- that the helper still creates Vulkan objects per prepare/replay and that no
  frame-rate claim is made (`README.md:87-88`, `BENCHMARKS.md:3369-3370`;
  see L2 for the actual two-device-sequences-per-replay detail);
- that no per-frame poison/wrong-sprite control was run
  (`README.md:92-93`, `run-summary.json:66`);
- 4 replaced of 6 prepared, 2 discarded on a different live reference, and 0
  helper validation errors (`README.md:69-81`, `TASKS.md:150`,
  `PROJECT_STATE.md:92`, `COMPATIBILITY.md:45`, `KNOWN_ISSUES.md:816-820`,
  `CHANGELOG.md:1698-1721`, `docs/GOAL_STATUS.md:109-114`).

No document claims general game compatibility, cross-vendor coverage, or a
per-frame visual overwrite proof. The precision/consistency issues are the ones
in L1-L4, L7 and L8: the UTC label, "six replacements", "sprite content
changes", the missing K-052e cross-reference, the stale 146/146 row,
"replaced on every frame", and the unreconciled 48/80 count. The
`TASKS.md`/`BENCHMARKS.md` phrase "four successful replacements in one
run" is defensible as four successful `replaced` code paths, provided it is
read with the static-snapshot and no-poison caveats.

### 5. The test-suite status is recorded accurately for the run; the current binary now passes 152/152

The recorded per-frame result is 152 tests with one failure,
`dxbc_spirv_cli_translates_with_mock_backend` at
`tests/vultra_tests.cpp:1962` (`CHECK(process.launched)`), attributed to Smart
App Control blocking the freshly linked `vultra_dxbc_spirv.exe`. That is
corroborated by the CodeIntegrity event 3077 at local 13:09:29, which names
`vultra_tests.exe` loading `vultra_dxbc_spirv.exe`; the test binary was built
at 13:09:18. All Aperture tests passed in that run, including
`aperture_sprite_opt_in_flags_require_exact_one`.

I ran the existing binary now: `152 test(s), 0 failure(s)`, including every
Aperture test. The same binary therefore passes after the initial Smart App
Control block; the block is a first-load/reputation/environment effect, not a
persistent test defect. The docs correctly call it an environment block, but
they should add the later 152/152 rerun (or at least not imply the suite is
permanently 151/152), and they should commit the raw per-frame test output
(L6). `PROJECT_STATE.md:72` is the only status row that contradicts the
152-test count (L4).

### 6. No new High/Medium finding in the matching gate

The per-frame path does not weaken `ReplacementMatchesDraw`
(`src/translate/device_wrapper.hpp:3620-3690`): it still checks the captured
index count/start/base, the single viewport's exact `TopLeftX/Y/Width/Height`,
topology, scissor enable/rect and non-zero VS/PS hashes. It adds no new bypass.
`PreparePostDrawReplacement` still requires a single non-null RTV, the captured
format/extent, and the Aperture-specific 4x `R8G8B8A8_UNORM_SRGB` target
(`device_wrapper.hpp:6039-6168`). The live reference checksum is compared
before any blit (`device_wrapper.hpp:7379-7457`).

The first live draw at global 0 was a non-sprite shader pair
(`vs=0xc20a... ps=0x6da0...`) and was rejected with
`replace-hash-mismatch` (`draw-perframe.txt:3-4`), so ordinal 0 is not a
blind replacement. A non-sprite draw with the same args, viewport, topology,
scissor and shader pair would still have to produce the captured 1280x720
full-target checksum; otherwise it is discarded, as the two mismatches show.
Replacing a draw whose content already equals the captured sprite is
visually harmless. The residual risk is the process-global frame boundary
(multi-context/swapchain), which is a known documented residual, not a new
Medium. Per-draw environment reads are pre-existing, non-blocking PEB reads
and the new flag is only read when the sprite path is enabled; the opt-in
helper cost is documented. No new High/Medium item was found.

## Evidence assessment

- **Provenance.** The build string is
  `Vultra 0.1.0 (Release, build 2026-12-10T19:08:57Z ef111cb27d01-dirty)`
  (`bench-output.txt:1`, `shader-report.json:2`, `README.md:33`). HEAD at link
  was `ef111cb` (committed 19:05:17Z); the code commit `4ee082e` is at
  19:10:46Z and the evidence commit `c86615d` at 19:13:05Z, so the
  build-before-commit ordering is consistent with the stated timing-based
  identity. The built `vultra_d3d11_proxy.dll` contains the UTF-16 string
  `VULTRA_LIVE_RENDER_APERTURE_SPRITE_PERFRAME`, which corroborates but does
  not cryptographically prove that the binary includes the reviewed logic.
  The `helper_start_utc` field is wrong by six hours (L1).
- **File integrity.** I recomputed the four SHA-256 values listed in
  `verification.txt:40-43`: `bench-output.txt`
  `95C0DE77...`, `draw-perframe.txt` `91F621B4...`, `shader-report.json`
  `B1CC59A7...` and `vulkan-log.txt` `180A552F...`; all match the committed
  files.
- **Draw log.** The file has 42 lines and 8 `index=` draws as claimed
  (`verification.txt:15-23`). The six sprite draws are global 2-7, all at
  `postdraw-frame=0`; four have the full match/blit/replaced sequence and two
  have a fail-closed discard. The global indices are consecutive, confirming
  the injected blit does not advance the ordinal.
- **Helper log.** Six `aperture sprite replay` lines, all
  `control=0 validation_enabled=1 messenger=1 validation_errors=0`
  (`vulkan-log.txt:8,24,40,56,72,88`). The log also contains twelve device
  creation sequences for those six replays; the README's cost wording should
  reflect that (L2).
- **Benchmark report.** 11 captured frames, 0 capture errors, format 29,
  1280x720, first/last checksums `0xd395e456e4e72325` /
  `0x3f6f41105ca8d063`, `success=true`, `terminated=true`
  (`shader-report.json:4,16-19,30,33,52-53,58`;
  `bench-output.txt:19-23,37-40,56-57`).
  `frames_captured` is a swapchain backbuffer count, not a draw count; the
  README correctly reports 8 draws in the draw log separately.
- **Validation.** All six helper replays report zero validation errors with
  the validation layer and messenger enabled. No VUID/ERROR line was found in
  the reviewed helper log.
- **Limits.** The run is a captured-state replay on one title/draw/adapter,
  with a static sprite. It does not prove four distinct visual overwrites,
  cross-frame resource caching, general live translation, multi-context
  behavior or a frame-rate result. The docs state these limits, except for the
  K-052e cross-reference (L3) and the "six replacements"/"sprite content"
  wording (L2).

## Required fixes / recommended Low corrections

No blocking fix. The following Low corrections are recommended before the
evidence record is considered clean:

1. **L1:** Change `run-summary.json:35` to
   `"helper_start_utc": "2026-12-10T19:09:44Z"` (or relabel the field as
   local time).
2. **L2:** Reword `README.md:87-88` to "six prepares/helper replays; each
   replay creates two Vulkan device sequences", and `README.md:89-90` to say
   the live full-target reference differed, not that the sprite content
   specifically changed.
3. **L3:** Add the K-052e process-global/deferred/multi-swapchain/Present2
   residual to the Aperture README Limits section.
4. **L4:** Update `PROJECT_STATE.md:72` from 146/146 to the current 152-test
   status.
5. **L5 (recommended):** Add a pure-predicate truth-table test for
   `per_frame_match`, covering default, sprite without per-frame,
   sprite+per-frame, preflight, postdraw off and live render off.
6. **L6 (recommended):** Commit the raw 151/152 per-frame test output and
   test-binary hash, and either the investigation log or a reproducible
   extraction script for the 80/48 counts. Record the later 152/152 rerun.
7. **L7:** Correct the source comment at
   `src/translate/device_wrapper.hpp:3010-3012` to say the sprite is matched
   once per frame subject to the shader/argument and live-reference gates, not
   unconditionally "replaced on every frame".
8. **L8:** Reconcile the "48 hits, one per frame" text with the 80 reset
   intervals, or explain the 32 intervals without a sprite hit. If the
   uncommitted investigation log is retained, archive it with the corrected
   extraction (L6).

## Review limits

This was a static review plus a targeted run of the existing test binary. I
did not rebuild the project, rerun the live game, or independently execute the
D3D11/Vulkan replacement; the live conclusions rely on the committed logs,
checksums, hashes and the CodeIntegrity event. I did not exercise multiple
immediate contexts, deferred contexts, multiple swapchains, `Present2`, event
creation failure, or a per-frame poison/wrong-sprite control. The source-to-
binary identity is timing-based and corroborated only by the embedded
environment-variable string and file timestamps, not by a reproducible build
hash. `TASKS.md`, `PROJECT_STATE.md` and the other status documents still need
the coordinator to link this review; this review file is new and untracked.

## Implementer response

The implementer accepts the verdict. All Low corrections were applied; none
changes the runtime contract.

| Finding | Response |
|---|---|
| L1 | **Fixed.** `run-summary.json` now records `helper_start_utc` as `2026-12-10T19:09:44Z` (the local 13:09:44 log line at UTC-06:00). |
| L2 | **Fixed.** The README now says six prepares/helper replays (each creating two Vulkan device sequences) and four replacements. The mismatch wording now says the full live target reference differed; it does not claim the sprite specifically changed. |
| L3 | **Fixed.** The Limits section now points at K-052e for the process-global ordinal, deferred contexts, multiple swapchains and Present2 residuals. |
| L4 | **Fixed.** `PROJECT_STATE.md` now reports the current test status (153 tests; 149/153 on the truth-table build due to four Smart App Control blocks; 152/152 on the pre-truth-table binary) with the Smart App Control caveat. |
| L5 | **Fixed.** The gating expression is extracted into the pure `UsePerFrameMatch(live, postdraw, preflight, sprite, sprite_perframe)` predicate and covered by `aperture_per_frame_match_truth_table` (default, sprite without per-frame, sprite+per-frame, preflight, postdraw off, live off, non-sprite flag no-op). |
| L6 | **Fixed.** `tests-output.txt` (pre-truth-table 152/0 rerun) and `tests-output-153.txt` (153-test truth-table build, 149 pass with four SAC-blocked binaries) plus `investigation-draw-framelog.txt` (the 8,859-line investigation log) are committed with SHA-256 entries in `verification.txt`. |
| L7 | **Fixed.** The source comment now says the replacement is attempted on every frame and that the shader/argument and live-checksum gates still apply, so a changed sprite is discarded. |
| L8 | **Fixed.** The investigation had 80 reset intervals and 48 sprite-pair hits; the other 32 intervals had no draw with that shader pair. The docs now say 48 hits, one in each of the 48 frames where the pair appeared, with 80 resets total. |

Final test status: 153 tests registered; the new truth-table test passes. The
truth-table build runs 149/153 because Smart App Control blocks four freshly
linked binaries (`vultra_dxbc_spirv.exe` for two CLI tests,
`vultra_d3d11_proxy.dll`/staged copy for two proxy tests); the pre-truth-table
binary passed 152/0 on a rerun. The live evidence remains the `c86615d` run;
the comment, test and documentation corrections after this review do not alter
the built replacement behavior, so no new live run is claimed for them.
