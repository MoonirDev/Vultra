# Agent 10 review: T-109 fourth increment (per-frame replacement matching)

Date: 2026-12-10
Reviewer: Agent 10 (independent Security/Compatibility/Review subagent)
Scope: `903a5b1` (implementation) and `ba113cd` (pinned evidence); HEAD is `ba113cd`.
`git diff 903a5b1..HEAD -- src tests shaders CMakeLists.txt` is empty, so the
pinned Release build `2026-12-10T05:50:04Z 903a5b1270dd` is the reviewed source.

Verdict: **accept experimental retention of the code path**, but **do not treat
the evidence/claims as validated** until H1 and M4 are corrected. No Critical or
High runtime defect was found. Findings: 0 Critical, 1 High (evidence/claim),
4 Medium, 5 Low.

No implementation files were modified by this review.

## Focus-area answers

1. **Frame ordinal vs global ordinal.** The separation is clean: all seven draw
   hooks advance the frame ordinal exactly once, and `DrawOrdinal()` is untouched
   for logging/full-draw capture (`src/translate/device_wrapper.hpp:2574-2592`,
   `:2786-2789`, `:2859`, `:2932`, `:2960`, `:2982`, `:3001`, `:3015`, `:3031`).
   The pinned log confirms this: global `index=` values run `0..36` monotonically
   across 11 reset markers. The reset is consumed lazily by the first draw after
   Present, not at Present itself; that is correct for the tested single-context
   draw sequence, but not a general frame-boundary guarantee (M1).
2. **Named-event sharing.** Both proxy DLLs call `CreateEventW` with the same
   `Local\VultraFrameReset-<pid>` name and auto-reset semantics
   (`src/translate/proxy_counters.hpp:15-41`). The second create opens the first
   object; both handles refer to the same kernel event. Double-signal from nested
   D3D11/DXGI wrappers is coalesced by the auto-reset event, and the direct
   `ResetFrameDrawOrdinal()` plus event reset is redundant but harmless when no
   hooked draw runs between the two operations. Event-creation failure, name
   squatting and multi-swapchain/multi-context use are not handled (M1, M2, L1).
3. **Evidence.** The pinned log contains **12 frame segments, 11 consumed resets,
   12 frame-ordinal-1 candidates and one prepared replacement**. The exact captured
   Unity argument tuple (`start=6/base=768`) occurs once, but the Unity shader pair
   recurs in every segment (segment 1 at ordinal 1; segments 2-12 at ordinal 0),
   12 occurrences in total. The later
   ordinal-1 candidates are the depth pair. "Cross-frame cache hits remain
   unexercised" is accurate; "the target draw is one-time" is only accurate for
   the exact argument tuple, and "the only repeated draw uses a different shader
   pair" is false (H1). No second game was run in this increment; the Aperture and
   Lethal Company references are prior blocked candidates and were not re-tested.
   The depth-background wrapper is still a reasonable next target because it is the
   only recurring draw with invariant arguments, but the stated rationale needs
   correction.
4. **Tests.** `live_frame_ordinal_resets_on_present_signal` proves the in-process
   signal/consume/auto-reset sequence (0,1 -> 0,1). It does not prove that the
   swapchain wrappers signal, that the D3D11 proxy passes the direct callback, or
   that the hook uses the frame ordinal. See "Test coverage" below.
5. **Findings/verdict.** Details below. The mechanism is opt-in, fails safe (the
   original draw runs when no match completes), and does not disturb the global
   ordinal. It is not yet demonstrated to replace a repeated draw or to produce a
   cross-frame cache hit.

## What the increment does

- `FrameDrawOrdinal()` is a separate process-static atomic
  (`device_wrapper.hpp:2574-2577`). `NextFrameDrawOrdinal()` consumes the named
  reset event, stores 0, optionally logs `postdraw-frame-reset`, then
  `fetch_add`s an ordinal (`:2579-2588`). `ResetFrameDrawOrdinal()` is the direct
  reset (`:2590-2592`).
- `HookDrawIndexed` logs a candidate and matches on
  `frame_ordinal == ReplacementIndex()` (`:2862-2885`); a prepared post-draw
  replacement logs `postdraw-frame=<frame-ordinal>` (`:2913-2919`). All other
  draw hooks only advance the frame ordinal (`:2929-3031`).
- Test-only `VULTRA_LIVE_RENDER_FRAME_LOG=1` enables the `postdraw-frame-reset`
  and `postdraw-candidate` lines (`:2583-2585`, `:2862-2881`); the normal draw log
  is otherwise unchanged.
- `VultraSwapChain::Present` and `Present1` call the optional direct reset then
  `SignalFrameReset()` (`src/translate/swapchain_wrapper.hpp:112-115`,
  `:197-202`). `D3D11CreateDeviceAndSwapChain` passes
  `ResetFrameDrawOrdinal` (`src/translate/d3d11_proxy.cpp:160-162`); the DXGI
  proxy passes only counters (`src/translate/dxgi_proxy.cpp:172`, `:213`, `:232`,
  `:287`).
- The event is per-process, session-local, auto-reset, and created/opened lazily
  in each DLL (`proxy_counters.hpp:15-41`).
- Test: `tests/vultra_tests.cpp:6642-6651`.

## Review method

- Read the two commits and the current source at HEAD.
- Counted the pinned draw log directly:
  `docs/benchmarks/2026-12-10-t109-perframe/ingame-frame-log.txt` (88 lines).
- Ran `build\bin\vultra_tests.exe`: **143 tests, 0 failures**, including
  `live_frame_ordinal_resets_on_present_signal`.
- Did **not** rerun the in-game 20MTD capture or CTest, and did **not** run
  Vulkan validation, the D3D11 debug layer, or `scripts/verify-cleanup.ps1`. The
  target/reference SHA-256
  values in `verification.txt:9-10` were not independently re-hashed (the 8 MB
  files are not archived here); the two archived values do match each other.

## Evidence audit

| Artifact | Count | Notes |
|---|---:|---|
| Frame segments in the draw log | 12 | Segment 1 has 4 draws; segments 2-12 have 3 draws |
| `postdraw-frame-reset` | 11 | Consumed at the first draw after Present; no reset before segment 1 |
| `postdraw-candidate` (frame ordinal 1) | 12 | One per segment |
| `postdraw-prepared` | 1 | Segment 1 only |
| Unity pair `0x6ac4.../0x376d...` draws | 12 | Lines 5, 24, 30, 36, 42, 48, 54, 60, 66, 72, 78, 84 |
| Depth pair `0x9d5a.../0xd8e9...` ordinal-1 candidates | 11 | `start=0 base=0`; `replace-args-mismatch` in each later segment |
| Global `index=` lines | 37 | Monotonic `0..36`, unaffected by the 11 resets |

Segment 1 has an extra first draw (`0x9a2a.../0x3910...`, line 4), so the Unity
target is at **frame ordinal 1** there with the captured args (`start=6/base=768`,
line 5). In segments 2-12 the Unity pair is the **first** draw at frame ordinal 0
(`start=18/base=2304`, `30/3840`, ...; `90/0` at line 60 after a buffer wrap); the
frame-ordinal-1 draw is the depth pair. The one prepared replacement therefore
occurs in the only segment whose draw order differs from every later segment.

## Findings

### Critical

None. The path is opt-in, uses a separate atomic, does not alter the global
ordinal, and the injected post-draw draw uses `originals->draw`
(`device_wrapper.hpp:5494-5499`; the `context->Draw` fallback applies only when no
hook table exists), so it does not recurse through the hooks or advance either
ordinal. When matching does not complete, the original draw runs.

### High

#### H1 - The "one-time target draw" rationale is contradicted by the pinned log; the only successful replacement occurs in the anomalous first segment

The two claims in the evidence are not equivalent:

- The exact captured argument tuple (`count=6 start=6 base=768 viewport=1920x1080`,
  Unity pair) occurs once. That part is true.
- The draw/shader pair is **not** one-time. The same Unity pair is drawn in every
  segment after the first at frame ordinal 0 with advancing `start`/`base` (lines
  24, 30, 36, ..., 84). The depth pair also repeats, and the `0xcb29...` pair
  repeats. Only the extra `0x9a2a...` draw in segment 1 is one-time.
- Consequently "the only repeated draw uses a different shader pair"
  (`docs/benchmarks/2026-12-10-t109-perframe/README.md:60-64`,
  `BENCHMARKS.md:1526-1528`) is false. The Unity pair is repeated; it is simply at
  a different frame ordinal and has different streaming arguments.
- The successful match at frame ordinal 1 depends on the one-time extra draw in
  segment 1. In steady state the Unity target is at frame ordinal 0, so the
  configured index 1 selects the depth draw, not the Unity draw. The run proves
  the reset and the candidate gate are reached in later frames (the
  `replace-args-mismatch` lines), but it does not demonstrate a repeated
  replacement of the intended target, and it does not explain the target's
  ordinal shift.

This is a High **evidence/claim** defect, not a runtime defect. The explicit
"one-time" wording appears in `README.md:60-64`, `BENCHMARKS.md:1526-1528` and
`docs/T107_ZERO_READBACK.md:76-79` (and the `903a5b1` commit message); the 11-frame
count and the "later candidates are the depth pair / cross-frame unexercised"
framing are repeated in `TASKS.md:183`, `PROJECT_STATE.md:176`,
`KNOWN_ISSUES.md:642-653`, `COMPATIBILITY.md:50` and `CHANGELOG.md:1411-1417`.

Required correction: state 12 frame segments / 11 consumed resets / 12 candidates;
call the captured draw "the exact captured argument tuple is one-time" rather than
"the draw is one-time"; list the recurring Unity draws at frame ordinal 0 in
steady state; explain that the first segment's extra draw moves the target from
ordinal 0 to 1; and say that the successful prepare is a first-segment-only event.
The depth-background
wrapper remains a plausible next target because it is the only recurring draw with
invariant arguments, but that should be the stated reason, not "the only repeated
draw".

### Medium

#### M1 - The frame boundary is process-global and is consumed by the first hooked draw on any context

`NextFrameDrawOrdinal(ID3D11DeviceContext* context)` ignores `context`
(`device_wrapper.hpp:2579-2587`); `FrameDrawOrdinal()` is one process-static atomic
for all devices and contexts. Every wrapped Present/Present1 on every swapchain
signals the same process-wide event (`swapchain_wrapper.hpp:112-115`,
`:197-202`; `proxy_counters.hpp:15-41`). A deferred-context recording on a worker
thread, a second device, or a secondary swapchain can therefore consume the reset
or advance the ordinal mid-frame. That can move the target ordinal or produce a
duplicate ordinal 0 in one frame. The argument/viewport/topology/shader-hash gates
reduce, but do not eliminate, the chance of applying the replacement to the wrong
draw. The pinned log shows a single draw sequence with one candidate per frame; it
does not exercise any of this.

Suggested hardening: document this as a residual limitation; associate the
ordinal with the immediate context/device (or count only the immediate context);
add a multi-context or multi-swapchain test before general compatibility is
claimed.

#### M2 - Event creation/open failure is silent and permanent; DXGI-created swapchains have no fallback

`FrameResetEvent()` caches the `CreateEventW` result in a static HANDLE
(`proxy_counters.hpp:26-30`). On failure it returns `nullptr` forever;
`SignalFrameReset` and `ConsumeFrameReset` silently no-op (`:32-41`). No
`GetLastError` is logged and there is no retry. `D3D11CreateDeviceAndSwapChain`
passes the direct reset (`d3d11_proxy.cpp:160-162`), so that creation path still
resets if the event fails. A game that creates its swapchain through the wrapped
DXGI factory has no direct callback (`dxgi_proxy.cpp:172`, `:213`, `:232`,
`:287`); if the event cannot be created or opened (name squatting by an
incompatible object, security software, resource exhaustion), the frame ordinal
never resets and matching silently stops after frame 1. There is no diagnostic
other than the absence of `postdraw-frame-reset` lines in an opt-in frame log.

Suggested fix: log a one-time `postdraw-frame-event-unavailable` line with the
error code, document the fallback asymmetry, and consider a shared present-counter
fallback for the DXGI-only path.

#### M3 - Present2 and other present paths bypass the frame signal

`VultraSwapChain::QueryInterface` returns the wrapper only for `IDXGISwapChain1`
and the base interfaces; `IDXGISwapChain2/3/4` are forwarded to the real object
(`swapchain_wrapper.hpp:59-77`). Only `Present` and `Present1` signal
(`:112-115`, `:197-202`). A game using `IDXGISwapChain2::Present2` (or another
unwrapped present path) never resets the frame ordinal, so matching again degrades
to frame 1. The compatibility row should state that only the wrapped
Present/Present1 path is covered. Optional hardening: implement
`IDXGISwapChain2::Present2` or detect present-count changes as a fallback.

#### M4 - The pinned counts and environment do not support "11 frames"; the run is not reproducible from the documented environment

The log has 12 draw segments and 12 candidates, not 11 frames. `README.md:43`,
`verification.txt:2` (`frames_captured=11`), and the derived summary rows say 11
frames, but `frames_captured` is a different quantity: it is incremented only in
`VultraSwapChain::CaptureBackBuffer` (`swapchain_wrapper.hpp:445`) when
`VULTRA_PROXY_CAPTURE` is set (`:256-260`). That variable is not in the documented
environment (`README.md:32-41`); even if it were, the counter counts backbuffer
captures, not drawn frames. The documented environment also omits
`VULTRA_DRAW_CAPTURE` (required for the draw log, `device_wrapper.hpp:2547`) and
`VULTRA_DRAW_REPLACE_DIR` (required by `ReplacementConfigured()`,
`:3246-3256`), so the draw log and replacement could not have occurred with only
the listed variables. Finally, `postdraw-frame-reset` is logged on
consume (`:2581-2585`), not on Present, so 11 resets is not a Present count; no
Present counter is archived.

Suggested correction: state "12 frame segments; 11 consumed resets (frames 2-12);
12 candidates; 1 prepared"; list the complete environment; archive the
Present/reset counters or a run script; distinguish "consumed reset" from "frame
boundary" and "captured frame". Provenance note: the `903a5b1` commit message
describes an earlier 16-frame/16-reset/17-candidate run; `ba113cd` pins the clean
11/11/12 run, so the earlier run should be marked superseded.

### Low

#### L1 - Predictable session-local event name is writable by other same-session processes

`Local\VultraFrameReset-<pid>` (`proxy_counters.hpp:18-24`) is discoverable by any
process in the same session that knows the PID. Such a process can open the event
and call `SetEvent`, causing spurious resets (missed or shifted matches), or squat
the name with an incompatible object and cause `CreateEventW` to fail. The default
security descriptor is used; there is no private namespace or random suffix. The
impact is limited to the opt-in experimental matcher and the argument/state gates,
so this is Low, but it should be documented if the feature leaves experimental
status. Using a private namespace would address both squatting and spoofing.

#### L2 - Direct reset plus event reset is redundant; nested wrappers double-signal

`Present`/`Present1` call the optional `frame_reset_()` and then
`SignalFrameReset()` (`swapchain_wrapper.hpp:112-115`, `:197-202`). When the
callback is present, the event reset repeats the direct reset at the next draw.
When both wrappers are nested (the D3D11 wrapper around a DXGI wrapper), each
Present signals the same event, so one Present can produce two
`SetEvent` calls. With auto-reset semantics this is harmless when no hooked draw
runs between the signals (the normal single-threaded case; the second signal is
coalesced or remains pending). Under concurrency a draw can consume the first
signal between `frame_reset_()` and `SetEvent()`, after which the second signal
causes an extra reset. The redundancy is not a correctness failure on the tested
path, but it adds a second reset source and should be simplified or documented.

#### L3 - Repeated matching also changes the pre-draw fallback, and the per-draw wait is unconditional

The frame ordinal gates both the live post-draw path and the older
`ReplaceCurrentRenderTarget` path (`device_wrapper.hpp:2882-2899`). The latter has
no once-per-process guard and performs the captured-frame host staging upload /
`CopyResource` (when the live path is off) or a live helper render on every match
(`:5629-5683`). A static-args draw that used to match once per process can now
match every frame, paying that cost repeatedly; the pinned run uses the live
post-draw path and does not measure this. Separately,
`NextFrameDrawOrdinal` calls `WaitForSingleObject(event, 0)` on every hooked draw
and `SignalFrameReset` calls `SetEvent` on every Present, even when replacement
and the frame log are not configured (`:2579-2587`,
`swapchain_wrapper.hpp:112-115`).
This is non-blocking but is a kernel transition per draw and has no timing data.
Gate it on a cached "replacement/frame-log enabled" flag, and either require the
live path for repeated matches or make the pre-draw fallback explicitly one-shot.

#### L4 - Unit test coverage is narrow

`live_frame_ordinal_resets_on_present_signal` (`tests/vultra_tests.cpp:6642-6651`)
proves:

- the named event can be created/opened and waited in-process;
- `SignalFrameReset` followed by `NextFrameDrawOrdinal` returns 0, then 1;
- a second signal resets again;
- because the second call after a signal returns 1 rather than 0, the event is
  auto-reset (a manual-reset event would fail that assertion);
- `ResetFrameDrawOrdinal` zeroes the ordinal.

It does not prove:

- `VultraSwapChain::Present`/`Present1` actually call the callback/signal (no fake
  or real swapchain test);
- that the two proxy DLLs' separate static handles resolve to the same named event
  (the test has only one module; cross-DLL sharing is established by code review,
  not by this test);
- `D3D11CreateDeviceAndSwapChain` wires the callback (`d3d11_proxy.cpp:160-162`);
- nested D3D11/DXGI wrappers or double-signal behaviour;
- event-creation failure or name collision (the static handle has no test seam);
- multiple signals between draws, multi-device, deferred, or multi-swapchain
  behaviour;
- that `HookDrawIndexed` uses the frame ordinal for candidate logging/matching;
- that the global logging/capture ordinal is unaffected (that is established by
  code review and the pinned log, not the test).

The pinned in-game log covers the reset/candidate wiring for one game with one
observed frame cadence. The test leaves `FrameDrawOrdinal` at 2 and the event
unsignaled; no other test currently depends on either.

#### L5 - Candidate logging is not gated on replacement configuration and runs before the deferred check

The candidate block is entered whenever `VULTRA_LIVE_RENDER_FRAME_LOG=1` and
`frame_ordinal == ReplacementIndex()` (`device_wrapper.hpp:2862-2863`), without
`ReplacementConfigured()` and before `deferred` is computed. If the frame log is
enabled without `VULTRA_DRAW_REPLACE_DIR/INDEX`, `ReplacementIndex()` returns 0
(`:3258-3262`) and every frame's first draw is logged as a candidate. Deferred
contexts can also consume the reset and log candidates. The line contains only the
frame ordinal (`postdraw-frame=<n>`), not the global ordinal, so correlating it
with the `index=` lines is manual. `postdraw-frame=1` is the frame ordinal (the
second draw of the segment), not a frame number or the global draw index; in
segment 1 it coincides with both. Gate on `ReplacementConfigured() && !deferred`
and include both ordinals in the diagnostic.

## Test coverage summary

| Item | Status |
|---|---|
| `vultra_tests.exe` at review time | 143 tests, 0 failures; new test passes |
| CTest | Not rerun (claimed 3/3 in evidence) |
| In-game 20MTD capture | Not rerun; pinned log only |
| Vulkan validation | Not rerun (claimed 0 errors) |
| D3D11 debug layer | Not run |
| GPU handle-leak / cleanup | Not rerun (claimed clean by script) |
| Target/reference SHA-256 | Archived values match each other; files not re-hashed |

## Verified by this review

- The frame ordinal is a separate atomic; `DrawOrdinal()` still increments exactly
  once per draw and remains monotonic in the pinned log (`0..36` across 11 resets).
- All seven draw hooks advance the frame ordinal once. The post-draw injected draw
  bypasses the hooks (`originals->draw`), so it does not perturb either ordinal.
- The reset is consumed between frame draw groups in the pinned log, and the
  ordinal-1 candidate recurs in every later segment; the in-game reset path works
  for the tested draw sequence.
- The auto-reset event path and the 0,1 -> 0,1 reset sequence pass the unit test.
- The direct `D3D11CreateDeviceAndSwapChain` path has a callback fallback if the
  event is unavailable; the DXGI-only path does not.
- No Critical runtime defect, memory-lifetime issue, or global-ordinal regression
  was found in this increment.

## Residual limitations

- One game, one DrawIndexed target, one observed draw cadence, immediate-context
  DXGI Present/Present1 path; no second game, no multi-device, no
  deferred/multi-threaded draw path, no Present2, no UWP/composition path. The
  per-frame README does not restate the adapter; prior T-109 runs used the RTX
  5060.
- The successful replacement is first-segment-only. Cross-frame cache hits,
  repeated helper handle imports, and a steady-state repeated replacement are not
  exercised. The post-draw helper still creates a Vulkan instance/device/pipeline
  per prepare (prior increment limitation), so repeated matching would pay that
  cost even with a D3D pack cache hit; no timing measurement exists.
- The direct reset plus event reset, nested wrapper double-signal, and the
  process-wide event are not stress-tested under concurrency.
- Event failure/name collision, the pre-draw fallback under repeated matching, and
  the per-draw wait overhead are untested.
- The pinned run's environment is incomplete (M4), and the target/reference files
  are external to the repository.
- `KNOWN_ISSUES.md:653` still says "no review yet" for K-052e; the coordinator
  should link this note after the evidence corrections.

## Verdict and recommended follow-ups

**Accept experimental retention of the code path.** The mechanism is opt-in, the
global ordinal is unaffected, the original draw runs when no replacement completes,
and the unit test plus the pinned log support the reset wiring for the tested path.

Before the increment is described as validated:

1. Correct the evidence and the derived claim rows (H1/M4): 12 segments, 11
   consumed resets, 12 candidates, one first-segment prepare; "exact captured
   argument tuple is one-time" rather than "the draw is one-time"; the Unity pair
   repeats at frame ordinal 0 in steady state; explain the first-segment ordinal
   shift.
2. Add the one-time event-failure diagnostic and document the DXGI-only fallback
   gap (M2).
3. Document the process-global/multi-context/multi-swapchain limitation and the
   Present2 bypass (M1/M3) in `COMPATIBILITY.md` and `KNOWN_ISSUES.md`.
4. Gate the per-draw wait on the feature being enabled and decide whether the
   pre-draw fallback should remain one-shot (L3).
5. Add the missing tests or explicitly mark them untested (L4), and fix the
   candidate-log gating/fields (L5).
