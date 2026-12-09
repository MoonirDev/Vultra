# External DXBC backend replay (T-131)

Date: 2026-12-09
Status: completed and independently reviewed for the stated scope. The real
captured 20MTD VS/PS pair was translated by the external backend and replayed
through Vultra's Vulkan pipeline; the 256x256 readback matches the D3D11
reference exactly (`max_delta=0`, 0 validation errors). `vkd3d-compiler` remains
unavailable. This is the existing game-shader harness scene, not a game frame
or in-game draw replacement.

## Result

| Field | Value |
|---|---|
| Outcome | `game-shader-translated` |
| `success` | true |
| Pipeline / render / comparison | true / true / true |
| Pixel comparison | exact, `max_delta=0`, `pixels_match=true` |
| D3D11 reference checksum | `0x7e74e026bf3a2325` |
| Vulkan rendered checksum | `0xca838611e1922325` |
| Validation | requested/enabled/clean, `validation_error_count=0` |
| Translator | `external-backend` (`dxbc_compiler.exe`) |
| Denorm fix-up | applied, `denorm_flush_fallback=true` |
| D3D11 adapter / feature level | NVIDIA GeForce RTX 5060 / `0xB100` |
| Vulkan GPU / format | NVIDIA GeForce RTX 5060 / `R8G8B8A8_UNORM` |
| Build | `2026-12-09T22:14:53Z c45538577c52-dirty` |

Inputs and pre-fix-up SPIR-V identity:

| Stage | DXBC bytes / FNV-1a | SPIR-V bytes / FNV-1a |
|---|---|---|
| VS | 636 / `0x9a2a922d7dd90590` | 4,388 / `0xa8cde844ddce139b` |
| PS | 244 / `0x391092b7a0b9817f` | 852 / `0xd6cb7af2f74b58e2` |

The backend is the same MIT `doitsujin/dxbc-spirv` build used by T-130:
commit `2ecf5bc90a18faf8ed54d2e54f5bb973fdfc445f`, binary SHA-256
`31656A62A86E2D6CC41D97500388E5062F4A7454FBFAF0606A26AB349B2B1FB2`.
It is not committed.

The reference checksum covers raw BGRA bytes; the Vulkan rendered checksum
covers RGBA readback. Equal pixels therefore produce different checksums;
`max_delta` and `pixels_match` are the actual comparison.

## Command

```powershell
$env:VULTRA_DXBC_SPIRV_BACKEND = "<temp>\dxbc-spirv-src\build\tools\dxbc_compiler.exe"
.\build\bin\vultra_bench.exe --translation-game-shader --game-shader-backend `
  --game-vs-dxbc "%TEMP%\vultra-20mtd-shaders\shader_2_vs.dxbc" `
  --game-ps-dxbc "%TEMP%\vultra-20mtd-shaders\shader_3_ps.dxbc" `
  --validation `
  --json docs\benchmarks\2026-12-09-t131-external-dxbc-replay\replay.json
```

`--game-shader-backend` selects the checked `vultra_dxbc_spirv` wrapper instead
of the embedded hand-written GLSL translations. The D3D11 reference still loads
the captured DXBC unchanged. The two code paths render the same 256x256
fullscreen triangle with identity CB0/CB1 and compare BGRA/RGBA pixels.

## Implementation changes

- **Vulkan 1.3 opt-in:** `dxbc-spirv` emits SPIR-V 1.6, so the probe requests a
  Vulkan 1.3 instance/device. Existing probes still default to 1.2.
- **Device features:** the opt-in path enables
  `VkPhysicalDeviceVulkan12Features::bufferDeviceAddress` and
  `vulkanMemoryModel`, and requires `shaderRoundingModeRTEFloat32`. Ordinary
  device creation is unchanged.
- **Two constant buffers:** `RenderSpirv` now accepts a second UBO and binds
  cb0 (64 bytes) at binding 0 and cb1 (336 bytes) at binding 1.
- **Denorm fallback:** NVIDIA reports neither `shaderDenormFlushToZeroFloat32`
  nor `shaderDenormPreserveFloat32`. `StripDenormFlushToZero32` removes only the
  32-bit `DenormFlushToZero` execution mode and, when no other flush width
  remains, its capability. The rewrite is unit-tested and reported in JSON.
  This is a semantic caveat: the harness scene has no denormal inputs, but it is
  not an exact float-control match for arbitrary shaders.
- **Diagnostics:** the report now contains `translator`, `backend_*`,
  `vs/ps_spirv_bytes`, `denorm_flush_fallback`, `validation_clean` and
  `validation_error_count`.

## Verification

```text
134 unit tests, 0 failures
CTest 3/3 passed
replay exit 0
validation_enabled = true
validation_clean = true
validation_error_count = 0
max_delta = 0
```

The run log records the Vulkan 1.3 instance (loader 1.4.309, instance 1.3.0),
the enabled memory-model/buffer-device-address features, the denorm fix-up, and
no validation errors: `run-log.txt`. The full report is `replay.json`.

## Limits

- This uses the secondary MIT backend, not ADR-059's primary
  `vkd3d-compiler`; the primary remains unexercised.
- The external path currently assumes dxbc-spirv's `main` entry points,
  descriptor-set 0 bindings 0/1 and 64/336-byte cb0/cb1 buffers. A different
  backend or shader interface needs reflection/mapping first.
- One real captured VS/PS pair, one synthetic fullscreen triangle with identity
  matrices. No real game draw, frame graph, resources or pipeline state.
- The denorm fix-up is a compatibility path, not exact DXBC float-control
  translation. General shaders that depend on denormal flushing need a backend
  or device that supports it.
- No shader optimizer, pipeline cache or persistent translator host.
- The backend binary is user-supplied/build-local and is not redistributed.
- Independent review and resolution:
  `docs/reviews/2026-12-09-agent-10-t131-external-replay.md`.
