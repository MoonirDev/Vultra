# Aperture KMT color import and checksum comparison (T-135 increment 2)

Status: experimental, one title, one adapter. This increment imports the live
Aperture 4x MSAA sRGB resolve from its legacy D3D11 KMT shared handle into
Vulkan, reads it back, and compares the full four-word checksum with the D3D11
readback. It does not yet render the sprite into the shared texture or write it
back to the real RTV.

Runtime source: commit `acc0523`. Evidence build:
`2026-12-10T14:11:09Z ef35075aac0a-dirty` (the source was uncommitted during the
run; the committed source is `acc0523`).

## What changed

- `vultra_live_render.dll` ABI 10 adds `VultraLiveRenderProbeColorKmt`.
- The helper imports the legacy D3D11 KMT color texture as
  `VK_FORMAT_R8G8B8A8_SRGB` (or UNORM/BGRA variants), copies it to a
  host-visible Vulkan buffer, and computes the same four-word `GpuChecksum` used
  by the proxy.
- The Aperture preflight reads the resolved D3D11 texture back, calls the
  helper, and logs expected/actual sums and `match=1/0`.
- Validation is requested for this run; the helper reports zero Vulkan
  validation errors.

## Verified result

Raw preflight log:

```text
aperture-preflight=start width=1280 height=720 format=29 samples=4 replace_index=10
aperture-preflight=adapter luid=00000000:000104dd vendor=0x10de device=0x2d05
aperture-preflight=nt-unavailable stage=create-texture hr=0x80070057
aperture-preflight=resolved-legacy width=1280 height=720 format=29 samples=4
aperture-preflight=vulkan-import match=1 expected=522d282b,eab9d591,8d65f21c,b15a7d11 actual=522d282b,eab9d591,8d65f21c,b15a7d11
```

Vulkan log: RTX 5060, external-memory device extensions enabled, 0
`ERROR`/VUID lines.

Unit tests: 145/145 passed on the incremental build of the committed source.

## Environment note

A fresh clean build succeeded, but Windows Smart App Control (CodeIntegrity
event 3077) blocked the new unsigned `vultra_tests.exe` and
`vultra_live_render.dll` hashes. The clean-build rerun therefore could not load
the helper into `deskjob.exe`. The archived import run is from the dirty build of
the same committed source. This is an OS policy block, not a code failure.

## Files

- `preflight-draw.txt` — raw proxy log with the import match.
- `vulkan-log.txt` — helper Vulkan instance/device log.
- `shader-report.json` — shader-capture report for the run.
- `run-summary.json` — build, adapter, checksums and test status.

## Limits

- The import/readback is verified; the Aperture sprite is **not yet rendered**
  into the imported image.
- No writeback to the real RTV, no post-draw comparison and no final presented
  frame.
- One adapter, one draw, one title; NT-handle + keyed-mutex creation is rejected
  by this game device, so only the legacy KMT path is used.
- No AMD/Intel/WARP coverage and no synthetic MSAA regression test.
