# T-109 / T-107b fourth increment: per-frame replacement matching

Status: experimental. The replacement matcher now uses a per-frame draw ordinal
that is reset at Present instead of the process-global draw ordinal.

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
  `postdraw-frame=<n>` when a replacement is prepared.
- Test-only `VULTRA_LIVE_RENDER_FRAME_LOG=1` logs
  `postdraw-frame-reset` and `postdraw-candidate count/start/base/vs/ps`, so the
  reset and the candidate draw can be inspected without changing production
  logging.
- A unit test, `live_frame_ordinal_resets_on_present_signal`, verifies the
  signal/consume reset.

## 20MTD run

Build: `2026-12-10T05:50:04Z 903a5b1270dd` (clean Release build).

Environment:

```text
VULTRA_LIVE_RENDER=1
VULTRA_LIVE_RENDER_SHARED=0
VULTRA_LIVE_RENDER_POSTDRAW=1
VULTRA_LIVE_RENDER_LIVE_BEFORE=1
VULTRA_LIVE_RENDER_LIVE_RESOURCES=1
VULTRA_LIVE_RENDER_VALIDATION=1
VULTRA_LIVE_RENDER_FRAME_LOG=1
VULTRA_DRAW_REPLACE_INDEX=1
```

The game captured 11 frames. The proxy log contains:

```text
11 postdraw-frame-reset
12 postdraw-candidate count=6 start=6 base=768 vs=0x6ac4a20eccdabf3f ps=0x376df559ebf1cde2  (first frame only)
11 postdraw-candidate count=6 start=0 base=0 vs=0x9d5a11256c26965a ps=0xd8e97a3256713781 (later frames)
1 postdraw-prepared
postdraw-frame=1
postdraw-flag=1
```

The first candidate matches the captured Unity pair and prepares/applies the
replacement; the target matches `rtv_after.bin` exactly with zero validation
errors. The later frame-1 candidates are a repeated fullscreen draw using the
20MTD depth-background pair (`0x9d5a.../0xd8e9...`), not the captured Unity
pair, so they fail the shader/args match and the real draw runs.

This verifies per-frame ordinal reset and candidate selection, but **does not**
exercise cross-frame cache hits or repeated helper handle imports: the captured
draw is one-time, and the only repeated draw uses a different shader pair that
the ABI 6 wrapper does not support. The `replace-args-mismatch` lines in the log
show the skipped candidates.

## Next blocker

The repeated later-frame draw is the 20MTD depth-background shader pair. A
specialized live wrapper for that pair (or the Aperture/MSAA path) is needed
before cross-frame cache hits and repeated Vulkan handle imports can be
measured. The pack cache itself is already implemented and reviewed; this run
does not claim cross-frame reuse.

## Tests

`vultra_tests.exe`: 143 tests, 0 failures. CTest: 3/3. `verify-cleanup.ps1`:
clean (staged proxies/processes/temp outputs only; not a GPU handle-leak
measurement).
