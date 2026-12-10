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

## Harness ABI compatibility

The standalone live-shared harness originally capped the helper at ABI 9 even
after the proxy accepted ABI 10. `LiveSharedHelperAbiSupported(3-10)` now covers
the shipped helper. A 20MTD synthetic capture run reports:

```text
outcome=validated  helper_abi=10  success=true
validation_requested=true  validation_enabled=true  validation_errors=0
checksum_match=true  reference_match=true
```

## Tests and environment

- 146/146 unit tests pass.
- CTest is 2/3: `vultra_tests` and `vultra_launcher_smoke` pass;
  `vultra_addon_host_smoke` fails because Smart App Control blocks the unsigned
  bad-ABI addon test DLL (`badabi.addon_loaded`), not because of this change.
- Smart App Control also blocks loading the new unsigned helper from the
  repository path into `deskjob.exe`. Staging it next to the game executable, as
  the D3D11/DXGI proxies already are, works; the staged copy was removed after
  the run.

The shader report's `exit_code=1` is the harness terminating the game after its
capture threshold; `success=true` refers to shader inventory.

## Files

- `preflight-draw.txt` — raw proxy log with the import match.
- `vulkan-log.txt` — helper Vulkan instance/device log.
- `shader-report.json` — shader-capture report for the run.
- `run-environment.txt` — command, staging and environment.
- `run-summary.json` — build, adapter, checksums and test status.
- `live-shared-abi10.json` — 20MTD standalone harness run with helper ABI 10.

## Limits

- The import/readback is verified; the Aperture sprite is **not yet rendered**
  into the imported image.
- No writeback to the real RTV, no post-draw comparison and no final presented
  frame.
- One adapter, one draw, one title; NT-handle + keyed-mutex creation is rejected
  by this game device, so only the legacy KMT path is used.
- No AMD/Intel/WARP coverage and no synthetic MSAA regression test.
