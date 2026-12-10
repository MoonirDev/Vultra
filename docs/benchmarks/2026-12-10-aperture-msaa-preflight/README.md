# Aperture Desk Job 4x MSAA sRGB capture and preflight (T-135)

Status: experimental, one title, one adapter. This is the first live second-title
milestone since the 20MTD depth draw: Aperture's 4x MSAA sRGB swapchain can be
captured, and the live 4x sRGB RTV preparation calls `ResolveSubresource` and
obtains a shared handle. It does not read back or validate the resolved pixels,
import the handle into Vulkan, or replace a sprite draw.

Build: `2026-12-10T13:42:04Z 26a05ec9144c` (clean tree).

## What changed

- The swapchain capture path detects a multisampled backbuffer and resolves it
  into a single-sample default texture before copying to a staging texture. The
  old path tried to create a multisampled staging texture, which D3D11 rejects
  with `E_INVALIDARG` (0x80070057).
- Capture error lines report `stage=`, format, extent, sample count and buffer
  index, so an MSAA/format problem is visible without guessing.
- The opt-in `VULTRA_LIVE_RENDER_APERTURE_PREFLIGHT=1` path runs during
  post-draw preparation, before the original draw executes. It calls
  `ResolveSubresource` on the live 4x R8G8B8A8_SRGB RTV and obtains a shared
  handle; resolved contents are not read back or validated. It tries an
  NT-handle + keyed-mutex texture first, then falls back to a legacy KMT shared
  handle when creation is rejected. The preflight is test-only and returns
  without replacing the draw.
- The preflight logs its start parameters, adapter LUID/vendor/device, and the
  failing stage/handle HRESULT. It matches global draw ordinal 10 rather than
  the per-frame ordinal. Normal per-frame replacement behavior is unchanged
  when the preflight flag is absent; this run does not establish why frame
  matching would fail for Aperture.

## Results

Frame capture:

```text
outcome=game-capture-validated
frames=12
capture_errors=0
format=29 (R8G8B8A8_UNORM_SRGB)
size=1280x720
end=frame-threshold
first checksum=0xd395e456e4e72325
last checksum=0x3f6f41105ca8d063
```

The checksums match the previously archived Aperture color/sprite references
(`0xd395e456e4e72325` and `0x3f6f41105ca8d063`).

Full draw-10 capture (current manifest):

```text
rtv_format=29 rtv_width=1280 rtv_height=720 rtv_samples=4 rtv_ok=1
scissor=1 scissor_rect=0,0,1280,720
texture_format=72 texture_width=2048 texture_height=1024 texture_mips=9
vs=0x6fcd67ae46a8a71f ps=0x919ce09b6e36b718
```

Live preflight (NVIDIA RTX 5060, LUID `00000000:000104dd`, vendor `0x10de`,
device `0x2d05`):

```text
aperture-preflight=start width=1280 height=720 format=29 samples=4 replace_index=10
aperture-preflight=adapter luid=00000000:000104dd vendor=0x10de device=0x2d05
aperture-preflight=nt-unavailable stage=create-texture hr=0x80070057
aperture-preflight=resolved-legacy width=1280 height=720 format=29 samples=4
postdraw-error=aperture preflight only
```

The `postdraw-error` line is the expected fail-closed result: the preflight
returns without preparing a replacement, so the real draw runs normally.

Synthetic regression: the non-MSAA `--translation-app-capture` still reports
`app-capture-validated`, 5 frames, 0 capture errors, `0x3e909f32e8ba2325`.

## Files

- `frame-capture.json` — real Aperture frame capture (`--translation-game-capture`).
- `full-capture-manifest.txt` — current draw-10 manifest with scissor/MSAA state.
- `rtv-probe.txt` — live RTV format/extent/sample probe.
- `preflight-draw.txt` — raw proxy log containing the preflight lines.
- `run-environment.txt` — exact commands and environment.
- `run-summary.json` — summary of the runs in this evidence set (frame capture
  13:43:10Z, full capture 13:43:23Z, preflight 13:43:38Z, app capture
  13:43:47Z).
- `preflight.json` — shader-capture run report (not the preflight log).
- `app-capture.json` — non-MSAA synthetic regression.
- `verification.txt` — condensed command output.

## Limits

- The preflight calls `ResolveSubresource` and obtains a shared handle; it does
  not read back, import or otherwise validate the resolved pixel contents.
- NT-handle + keyed-mutex texture creation is rejected at
  `stage=create-texture` on the tested RTX 5060; NT sharing alone was not
  isolated. The legacy KMT handle path succeeded. Vulkan import/open and
  keyed-mutex synchronization are untested.
- One adapter, one draw, one title. No AMD/Intel/WARP coverage.
- No synthetic MSAA swapchain regression test; the real game is the evidence.
- The preflight is opt-in test code, not the production translator.
- Independent review round 1 accepted the source and required evidence/claim
  fixes; round 2 accepted the source and required final evidence/wording
  corrections; round 3 accepted the final evidence.
