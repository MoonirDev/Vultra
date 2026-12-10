# T-109 / T-107b fourth increment: per-frame replacement matching

Status: experimental; re-review accepted experimental retention. The replacement
matcher now
uses a per-frame draw ordinal that is reset at Present instead of the
process-global draw ordinal.

## Implementation

- `FrameDrawOrdinal()` is a separate atomic from the global `DrawOrdinal()`.
  The global ordinal still drives draw logging and full-draw capture numbering;
  the frame ordinal drives replacement matching only.
- `NextFrameDrawOrdinal()` is called in every draw hook. Before incrementing it
  consumes a named auto-reset event (`Local\VultraFrameReset-<pid>`); when the
  event is set it resets the frame ordinal to 0.
- The D3D11 and DXGI swapchain wrappers both call `SignalFrameReset()` in
  Present/Present1. This works when either proxy owns the swapchain; the D3D11
  wrapper also calls `ResetFrameDrawOrdinal()` directly.
- `HookDrawIndexed` matches `frame_ordinal == ReplacementIndex()` and logs
  `postdraw-frame=<frame> global=<global>` when a replacement is prepared.
- The per-draw frame-reset wait is gated on replacement/frame-log tracking. If
  the named event cannot be created, the frame log gets a one-time
  `postdraw-frame-event-unavailable error=<code>` line.
- Per-frame matching applies only to the opt-in live post-draw path. The older
  pre-draw `ReplaceCurrentRenderTarget` fallback still uses the global ordinal
  and remains once-per-process, avoiding repeated host staging/readback.
- Test-only `VULTRA_LIVE_RENDER_FRAME_LOG=1` logs
  `postdraw-frame-reset` and
  `postdraw-candidate frame/global/count/start/base/vs/ps`.
- A unit test, `live_frame_ordinal_resets_on_present_signal`, verifies the
  signal/consume reset.

## 20MTD run

Build: `2026-12-10T06:17:40Z d9f9b5747814` (clean Release build).

Proxy environment (the bench additionally sets `VULTRA_PROXY_CAPTURE` for its
swapchain-frame capture):

```text
VULTRA_LIVE_RENDER=1
VULTRA_LIVE_RENDER_SHARED=0
VULTRA_LIVE_RENDER_POSTDRAW=1
VULTRA_LIVE_RENDER_LIVE_BEFORE=1
VULTRA_LIVE_RENDER_LIVE_RESOURCES=1
VULTRA_LIVE_RENDER_VALIDATION=1
VULTRA_LIVE_RENDER_FRAME_LOG=1
VULTRA_LIVE_RENDER_POSTDRAW_CAPTURE=<target path>
VULTRA_LIVE_RENDER_EXTERNAL=1
VULTRA_LIVE_RENDER_SHADER_DIR=<translated shader dir>
VULTRA_DXBC_SPIRV_BACKEND=<dxbc_compiler.exe>
VULTRA_LIVE_RENDERER=<vultra_live_render.dll>
VULTRA_DRAW_REPLACE_DIR=<20MTD draw-1 capture>
VULTRA_DRAW_REPLACE_INDEX=1
VULTRA_DRAW_CAPTURE=<proxy draw log>
VULTRA_LIVE_RENDER_LOG=<helper log>
```

The draw log has **12 frame segments** (12 `postdraw-candidate` lines), **11
consumed resets** (the first draw of segments 2-12; there is no reset before
segment 1), and **1 prepared replacement**. The bench's `frames_captured=11` is
a swapchain backbuffer capture count, not the number of draw segments or
Present calls.

```text
first candidate:  frame=1 global=1 count=6 start=6  base=768  vs=0x6ac4… ps=0x376d…
later candidates: frame=1 global=5,8,11,… count=6 start=0 base=0 vs=0x9d5a… ps=0xd8e9…
one prepared:     postdraw-frame=1 global=1, flag=1
```

The exact captured Unity argument tuple (`start=6/base=768`) occurs once, in
segment 1. The Unity shader pair is **not** one-time: it recurs in later
segments at frame ordinal 0 with advancing `start`/`base` (for example
`18/2304`, `30/3840`, and later `90/0` after a buffer wrap). Segment 1 has an
extra `0x9a2a…/0x3910…` draw, which is why the captured tuple sits at frame
ordinal 1 only there. The later frame-ordinal-1 candidates are the repeated
depth-background draw (`start=0/base=0`), not the captured Unity tuple.

The successful prepare is therefore **first-segment-only**: it proves the
per-frame reset, candidate gate and one exact replacement, but it does not
demonstrate steady-state repeated replacement, cross-frame cache hits or
repeated helper handle imports. The depth-background pair is the only recurring
draw with invariant arguments, which makes a specialized live depth-background
wrapper the next plausible target. It is not "the only repeated draw"; the Unity
pair also recurs with streaming arguments.

## Review corrections

- The evidence now distinguishes frame segments, consumed resets and the bench's
  swapchain capture count.
- "The target draw is one-time" was corrected to "the exact captured argument
  tuple is one-time"; the Unity pair repeats at frame ordinal 0.
- The successful prepare is explicitly marked first-segment-only.
- The next-step rationale is "the depth-background draw is the only recurring
  draw with invariant arguments", not "the only repeated draw".
- The earlier 16-frame/16-reset/17-candidate run mentioned in commit `903a5b1`
  is superseded by this pinned run.

## Completely untested

- Multi-device, deferred/multi-threaded draw paths, multiple swapchains and
  concurrent producers/consumers.
- `IDXGISwapChain2::Present2` (the wrapper forwards `IDXGISwapChain2/3/4` to the
  real object and only signals Present/Present1).
- Event-creation failure, name squatting, cross-DLL handle sharing under a real
  two-DLL load, nested D3D11/DXGI wrappers and double-signal concurrency. The
  event name is predictable (`Local\VultraFrameReset-<pid>`), so another
  same-session process could signal or squat it. The direct reset plus event
  reset is redundant; nested wrappers can double-signal, which the auto-reset
  event coalesces in the single-threaded case.
- The swapchain wrappers' signal wiring and the D3D11 callback are code-inspected;
  the unit test only exercises the in-process event signal/consume/auto-reset.
- Steady-state repeated replacement, cross-frame cache hits, repeated Vulkan
  handle imports and layout/device eviction.

## Tests

`vultra_tests.exe`: 143 tests, 0 failures. CTest: 3/3. `verify-cleanup.ps1`:
clean (staged proxies/processes/temp outputs only; not a GPU handle-leak
measurement).
