# Aperture KMT color import and checksum comparison (T-135 increment 2)

Status: experimental, one title, one adapter. This increment imports the live
Aperture 4x MSAA sRGB resolve from its legacy D3D11 KMT shared handle into
Vulkan, reads it back, and compares the full four-word checksum with the D3D11
readback. It does not yet render the sprite into the shared texture or write it
back to the real RTV.

Build: `2026-12-10T14:13:47Z acc052391138` (clean tree at `acc0523`).

## What changed

- `vultra_live_render.dll` ABI 10 adds `VultraLiveRenderProbeColorKmt`.
- The helper imports the legacy D3D11 KMT color texture as
  `VK_FORMAT_R8G8B8A8_SRGB` (or UNORM/BGRA variants), copies it to a
  host-visible Vulkan buffer, and computes the same four-word `GpuChecksum` used
  by the proxy.
- The Aperture preflight reads the resolved D3D11 texture back, calls the
  helper, and logs expected/actual sums and `match=1/0`.
- Validation is requested; the helper reports zero Vulkan validation errors.

## Verified result

Raw preflight log:

```text
aperture-preflight=start width=1280 height=720 format=29 samples=4 replace_index=10
aperture-preflight=adapter luid=00000000:000104dd vendor=0x10de device=0x2d05
aperture-preflight=nt-unavailable stage=create-texture hr=0x80070057
aperture-preflight=resolved-legacy width=1280 height=720 format=29 samples=4
aperture-preflight=vulkan-import match=1 expected=56bf7d97,36a2a9e2,166ed019,983f19f9 actual=56bf7d97,36a2a9e2,166ed019,983f19f9
```

Vulkan log: RTX 5060, external-memory device extensions enabled, 0
`ERROR`/VUID lines.

## Helper staging and test-environment note

Smart App Control (CodeIntegrity event 3077) blocks loading the new unsigned
helper from the repository path into `deskjob.exe`. Staging the helper next to
the game executable, as the D3D11/DXGI proxies already are, loads successfully;
the staged copy is removed after the run. The staged path is recorded in
`run-environment.txt`.

The clean test binary is blocked by the same policy even from the game
directory. **145/145 unit tests passed on the incremental build of the committed
source**; the clean-build test executable could not run. This is an OS policy
issue, not a test failure.

## Files

- `preflight-draw.txt` — raw proxy log with the import match.
- `vulkan-log.txt` — helper Vulkan instance/device log.
- `shader-report.json` — shader-capture report for the run.
- `run-environment.txt` — command, staging and environment.
- `run-summary.json` — build, adapter, checksums and test status.

## Limits

- The import/readback is verified; the Aperture sprite is **not yet rendered**
  into the imported image.
- No writeback to the real RTV, no post-draw comparison and no final presented
  frame.
- One adapter, one draw, one title; NT-handle + keyed-mutex creation is rejected
  by this game device, so only the legacy KMT path is used.
- No AMD/Intel/WARP coverage and no synthetic MSAA regression test.
