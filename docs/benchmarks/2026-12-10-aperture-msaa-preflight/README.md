# Aperture Desk Job 4x MSAA sRGB capture and preflight (T-135)

Status: experimental, one title, one adapter. This is the first live second-title
milestone since the 20MTD depth draw: Aperture's 4x MSAA sRGB swapchain can be
captured, and its live 4x sRGB RTV resolves into a shared texture. It does not
yet import that texture into Vulkan or replace a sprite draw.

Build: `2026-12-10T13:16:11Z d3e26cefb810` (clean tree).

## What changed

- The swapchain capture path now detects a multisampled backbuffer and calls
  `ResolveSubresource` into a single-sample default texture before copying to a
  staging texture. The old path tried to create a multisampled staging texture,
  which D3D11 rejects with `E_INVALIDARG` (0x80070057).
- Capture error lines now report `stage=`, format, extent, sample count and
  buffer index, so an MSAA/format problem is visible without guessing.
- The opt-in `VULTRA_LIVE_RENDER_APERTURE_PREFLIGHT=1` path runs the real draw,
  resolves the live 4x R8G8B8A8_SRGB RTV, tries an NT shared handle first, and
  falls back to a legacy KMT shared handle when the game's D3D11 device rejects
  NT sharing. The preflight is test-only and returns without replacing the draw.
- Because Source 2 presents after every draw, the frame ordinal never reaches
  the captured index; the Aperture preflight matches the stable **global** draw
  ordinal 10. Normal per-frame replacement behavior is unchanged.

## Results

Frame capture:

```text
outcome=game-capture-validated
frames=11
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

Live preflight:

```text
aperture-preflight=nt-unavailable hr=0x80070057
aperture-preflight=resolved-legacy width=1280 height=720 format=29 samples=4
postdraw-error=aperture preflight only
```

The `postdraw-error` line is the expected fail-closed result: the preflight
returns without preparing a replacement, so the real draw runs normally.

Synthetic regression: the non-MSAA `--translation-app-capture` still reports
`app-capture-validated`, 5 frames, 0 errors, `0x3e909f32e8ba2325`.

## Files

- `frame-capture.json` — real Aperture frame capture (`--translation-game-capture`).
- `full-capture-manifest.txt` — current draw-10 manifest with scissor/MSAA state.
- `rtv-probe.txt` — live RTV format/extent/sample probe.
- `preflight-draw.log` — proxy log containing the preflight lines.
- `preflight.json` — shader-capture run report.
- `app-capture.json` — non-MSAA synthetic regression.
- `verification.txt` — condensed command output.

## Limits

- The preflight proves D3D11 resolve plus a shared handle; it does not open the
  handle in Vulkan, import it, or render the Aperture sprite.
- NT shared handles are rejected by this game's D3D11 device on the tested RTX
  5060; only the legacy KMT handle path succeeded. Cross-adapter/Vulkan import
  and keyed-mutex synchronization are untested.
- One adapter, one draw, one title. No AMD/Intel/WARP coverage.
- No synthetic MSAA swapchain regression test; the real game is the evidence.
- The preflight is opt-in test code, not the production translator.
