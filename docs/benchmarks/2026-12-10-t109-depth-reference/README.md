# T-109 eighth increment: live depth reference gate

Status: experimental, fail-closed. The helper is now called **after** the real
draw with a shared copy of the real post-draw RTV as its reference. The GPU
compares the helper render with that reference and writes the flag. This is the
gate needed for a live-bundle replacement.

## What changed

- ABI 9 `VultraLiveRenderSharedFlaggedLiveDepthReference` plus
  `VULTRA_LIVE_RENDER_DEPTH_REFERENCE=1` (requires
  `VULTRA_LIVE_RENDER_LIVE_DEPTH_RESOURCES=1`).
- The proxy defers the depth helper until `ApplyPostDrawReplacement` runs after
  the real draw. It copies `post->target` into a shared reference texture
  (keyed mutex), then calls the helper with color/flag/before/depth/bundle and
  the reference.
- The helper imports the reference with `TRANSFER_SRC`, copies it into a
  device buffer, computes the same four 32-bit reduction sums as the helper
  color, and runs `image_flag_compare.comp` (binding 0 = helper sums, binding 1
  = reference sums, binding 2 = flag). No CPU readback is used.
- ABI 9 bumps the proxy cap/tests; the ABI 7 captured and ABI 8 strided exports
  remain. The default paths are unchanged and off unless the env flags are set.

## Evidence

Build: `2026-12-10T11:17:14Z 28b91f68db5d` (clean Release build).

Environment:

```text
VULTRA_LIVE_RENDER=1
VULTRA_LIVE_RENDER_POSTDRAW=1
VULTRA_LIVE_RENDER_LIVE_BEFORE=1
VULTRA_LIVE_RENDER_LIVE_RESOURCES=1
VULTRA_LIVE_RENDER_LIVE_DEPTH_RESOURCES=1
VULTRA_LIVE_RENDER_DEPTH_REFERENCE=1
VULTRA_LIVE_RENDER_LIVE_DEPTH_PREFLIGHT=1
VULTRA_LIVE_RENDER_VALIDATION=1
VULTRA_LIVE_RENDER_EXTERNAL=1
VULTRA_LIVE_RENDERER=<vultra_live_render.dll>
VULTRA_DRAW_REPLACE_DIR=<20MTD draw-2 depth capture>
VULTRA_DRAW_REPLACE_INDEX=1
```

Result: 12 frames captured; the gate ran on 9 depth draws:

```text
postdraw-live-depth-reference=deferred
postdraw-live-depth-reference=applied
postdraw-live-depth-reference=flag=0
```

Counts: 9 deferred, 9 applied, 9 `flag=0`, 0 `flag=1`, 0 copy/helper failures;
9 `live depth validation enabled=1 messenger=1` lines and 0 Vulkan validation
errors. The gate is working and fail-closed, but the live-bundle render is not
yet identical to the real post-draw RTV. `run.json` reports `exit_code=1` with
`capture_end_reason=frame-threshold`: that is the harness terminating the game,
not a helper failure.

The deferred post owns an AddRef'd depth texture (not just the borrowed KMT
handle), so cache invalidation between Prepare and Apply cannot leave a stale
handle. The depth-cache lock covers the copy/queue wait, not the helper's later
use; this gate is single immediate-context/swapchain, and a reference-helper
failure skips the overwrite for that frame rather than retrying ABI 7.

The four-sum equality is not a pixel proof; no positive control or `flag=1`
run is claimed. A zero/zero or colliding-sum result could in principle produce
`flag=1`, so a pixel diff/stronger check is required before any live
replacement claim. The negative result is the honest current state.

## Why this is still useful

- It replaces the stale captured-reference check with a same-frame GPU
  reference.
- It correctly rejects the current live-bundle render instead of overwriting
  with a non-matching frame.
- The default ABI 7 captured path and the ABI 8 strided bundle path remain
  available; the latter is still prepared/fail-closed.

## Remaining mismatch

`flag=0` means the helper color sums differ from the real target sums. The live
VB/IB/CB bundle is validated and packed; the next candidates are:

- the PS SRV/BC3 texture chain (still captured, not live);
- sampler/mip or texture-slot state;
- pipeline state not covered by the captured manifest (e.g. depth/stencil or
  blend details);
- the reference copy timing/format (currently R8G8B8A8_UNORM typed import).

The next step is to log the two four-word sums side by side and add a test-only
pixel diff to identify whether the difference is a texture or a state mismatch.
Only then should a positive `flag=1` live replacement be claimed.

## Tests

`vultra_tests.exe`: 144 tests, 0 failures. CTest: 3/3. ABI 9 version/export/null
checks and the stale/bad-ABI fixtures were updated. `verify-cleanup.ps1`: clean
(staged proxies/processes/temp outputs only; not a GPU handle-leak measurement).
