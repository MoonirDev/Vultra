# Live in-process external-shader draw replacement (T-133)

Date: 2026-12-09
Status: completed for one captured 20 Minutes Till Dawn draw through the staged
D3D11 proxy and `vultra_live_render.dll`. The live DLL translated the captured
VS/PS with the secondary MIT `dxbc-spirv` backend, replaced the draw in the game
process, and matched the captured RTV with zero validation errors. `vkd3d` is
still unavailable. This is one draw/snapshot, not live D3D11 state translation
or a complete frame.

## Results

### In-game proxy

The staged proxy log for draw index 1 contains the required live markers:

```text
index=1 type=DrawIndexed count=6 start=6 base=768 ... vs=0x6ac4a20eccdabf3f ps=0x376df559ebf1cde2 ...
live-render-abi=3
live-render-shared-mode=gpu-checksum
live-render-shared-gpu-checksum=253801eb904e01153e44ac6396e10102
live-render-shared-validation=enabled
live-render-shared-validation-errors=0
live-render-shared-translator=external-backend
live-render-shared-backend=<temp>\dxbc-spirv-src\build\tools\dxbc_compiler.exe
live-render-shared-denorm-fallback=1
live-render-shared-status=ok luid=00000000000104dd keyed_mutex=used
replace-shared-upload
replace-skip
```

The GPU checksum is the expected reduction of `rtv_after.bin`; `status=ok` means
the proxy gated the replacement on that checksum. The game ran unmodified and
the real draw was skipped after the shared upload. The live Vulkan log records
the 1.3 instance, memory-model/device-address enablement and denorm strip, with
no validation errors.

### Full-pixel ABI harness

The out-of-game ABI-3 harness loads the same `vultra_live_render.dll`, calls
`VultraLiveRenderSharedGpu`, reads the entire 1920x1080 shared texture back, and
compares it byte-for-byte with `rtv_after.bin`:

| Field | Value |
|---|---|
| Outcome | `validated` |
| Checksum match | true |
| Full reference match | true |
| Mismatched bytes | 0 |
| `max_delta` | 0 |
| Helper / CPU checksum | `253801eb904e01153e44ac6396e10102` |
| Validation | requested/enabled/clean, `validation_error_count=0` |
| Translator | `external-backend` |
| Denorm fix-up | true |
| Helper duration | 211.34 ms |

The harness also passed its fault-injection cases (null capture/handle, missing
capture, bad format, wrong LUID, keyed-mutex timeout, unsupported vertex format
and cross-adapter LUID). Build: `2026-12-09T23:06:33Z f9be74f60a60`.
`verification.txt` summarizes the key result fields.

## Inputs

| Stage | Captured DXBC | Backend SPIR-V |
|---|---|---|
| VS | 784 B / `0x6ac4a20eccdabf3f` | 5,184 B / `0xeec32ca0b3d9fbba` |
| PS | 396 B / `0x376df559ebf1cde2` | 1,672 B / `0x0d00356f4fea7583` |

Backend: `doitsujin/dxbc-spirv` commit
`2ecf5bc90a18faf8ed54d2e54f5bb973fdfc445f`, MIT, binary SHA-256
`31656A62A86E2D6CC41D97500388E5062F4A7454FBFAF0606A26AB349B2B1FB2`.
The binary is not committed.

## Commands

ABI harness:

```powershell
$env:VULTRA_LIVE_RENDERER = (Resolve-Path .\build\bin\vultra_live_render.dll).Path
$env:VULTRA_DXBC_SPIRV_BACKEND = "<temp>\dxbc-spirv-src\build\tools\dxbc_compiler.exe"
.\build\bin\vultra_bench.exe --translation-live-shared `
  --draw-capture-dir "%TEMP%\vultra-20mtd-draw1-final" --gpus 0 --validation `
  --draw-replay-external-backend `
  --draw-replay-shader-dir "%TEMP%\vultra-20mtd-draw1-final-shaders" `
  --json docs\benchmarks\2026-12-09-t133-live-external-draw\live-shared-harness.json
```

In-game proxy:

```powershell
$env:VULTRA_LIVE_RENDER = "1"
$env:VULTRA_LIVE_RENDER_SHARED = "1"
$env:VULTRA_LIVE_RENDER_VALIDATION = "1"
$env:VULTRA_LIVE_RENDERER = (Resolve-Path .\build\bin\vultra_live_render.dll).Path
$env:VULTRA_LIVE_RENDER_EXTERNAL = "1"
$env:VULTRA_LIVE_RENDER_SHADER_DIR = "$env:TEMP\vultra-20mtd-draw1-final-shaders"
$env:VULTRA_DXBC_SPIRV_BACKEND = "<temp>\dxbc-spirv-src\build\tools\dxbc_compiler.exe"
$env:VULTRA_DRAW_REPLACE_DIR = "$env:TEMP\vultra-20mtd-draw1-final"
$env:VULTRA_DRAW_REPLACE_INDEX = "1"
$env:VULTRA_DRAW_CAPTURE = "$env:TEMP\t133-ingame-draw.txt"
.\build\bin\vultra_bench.exe --translation-game-shaders `
  --game-exe "G:\SteamLibrary\steamapps\common\20MinuteTillDawn\MinutesTillDawn.exe" `
  --game-args "-screen-fullscreen 0 -screen-width 1920 -screen-height 1080" `
  --json docs\benchmarks\2026-12-09-t133-live-external-draw\game-capture.json
```

## Implementation

- `VULTRA_LIVE_RENDER_EXTERNAL=1` and
  `VULTRA_LIVE_RENDER_SHADER_DIR=<dir>` make the live DLL load the captured
  draw's VS/PS from the shader inventory by hash, translate both through the
  checked external wrapper, and use their SPIR-V.
- The DLL uses the existing external draw path: PS sampler/image descriptors
  move to set 1, cb0/cb1/cb2 stay at set 0, and the 32-bit denorm fix-up is
  applied.
- The opt-in device path now enables
  `VkPhysicalDeviceVulkan12Features::vulkanMemoryModelDeviceScope` so the
  GPU-checksum compute shader's device-scope atomics validate cleanly.
- New DLL exports expose the last validation count, translator, backend path and
  denorm fallback. The proxy logs them for in-game evidence.
- The ABI harness accepts the external flags and records the full-pixel and
  zero-validation fields.

## Verification

```text
136 unit tests, 0 failures
CTest 3/3 passed
cleanup-check=ok
staged-proxies=0, game-processes=0, tracked-dxbc=0
```

## Limits

- One captured draw/snapshot from one game. The live DLL does not read current
  game state; it renders the captured VB/IB/CB/texture snapshot.
- Shared-texture path only; the GPU checksum still reads back 16 bytes, and the
  ABI harness reads the full frame. T-107 zero-readback remains unresolved.
- Secondary `dxbc-spirv` backend only; `vkd3d-compiler` remains unexercised.
- The denorm fix-up is a compatibility path, not exact float-control semantics.
- The external path assumes dxbc-spirv entry points, bindings and the captured
  cb0/cb1/cb2 layout.
- One draw, one frame, one 1920x1080 RGBA8 target; no depth/MSAA/BC/MRT/
  instancing/indirect draws or general compatibility.
