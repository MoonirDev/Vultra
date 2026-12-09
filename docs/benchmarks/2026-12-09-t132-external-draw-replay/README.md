# External-backend full-draw replay (T-132)

Date: 2026-12-09
Status: completed for one captured 20 Minutes Till Dawn full draw through the
secondary MIT `dxbc-spirv` backend. The 1920x1080 Vulkan replay matches the
captured D3D11 RTV exactly: `max_delta=0`, zero mismatched pixels, zero
validation errors, and `rtv_changed=true`. `vkd3d-compiler` remains
unavailable. This is one real game draw, not a complete game frame or general
compatibility claim.

## Result

| Field | Value |
|---|---|
| Outcome | `game-draw-replayed` |
| `success` | true |
| Pipeline / render / comparison | true / true / true |
| Pixel comparison | exact, `max_delta=0`, `mismatched_pixels=0` |
| Captured RTV changed by the draw | true |
| D3D11 reference checksum | `0xd3bee66eb0f86325` |
| Vulkan rendered checksum | `0xd3bee66eb0f86325` |
| Validation | requested/enabled/clean, `validation_error_count=0` |
| Translator | `external-backend` (`dxbc_compiler.exe`) |
| Denorm fix-up | `denorm_flush_fallback=true` |
| Draw | `DrawIndexed`, 6 indices, 1920x1080 `R8G8B8A8_UNORM` |
| Vulkan GPU | NVIDIA GeForce RTX 5060 |
| Build | `2026-12-09T22:53:06Z 59ea78fcc2e9` |

Shader identity:

| Stage | Captured DXBC | Translated SPIR-V |
|---|---|---|
| VS | 784 B / `0x6ac4a20eccdabf3f` | 5,184 B / `0xeec32ca0b3d9fbba` |
| PS | 396 B / `0x376df559ebf1cde2` | 1,672 B / `0x0d00356f4fea7583` |

The backend is the same MIT `doitsujin/dxbc-spirv` build used by T-130/T-131:
commit `2ecf5bc90a18faf8ed54d2e54f5bb973fdfc445f`, binary SHA-256
`31656A62A86E2D6CC41D97500388E5062F4A7454FBFAF0606A26AB349B2B1FB2`.
It is not committed.

The committed `shader_4_vs.spv`/`shader_5_ps.spv` files are the backend outputs
before the runtime PS set-0→set-1 remap and the 32-bit denorm strip. The hashes
in `replay.json` identify those pre-runtime modules; the remap and strip are
deterministic replay steps.

## Command

```powershell
$env:VULTRA_DXBC_SPIRV_BACKEND = "<temp>\dxbc-spirv-src\build\tools\dxbc_compiler.exe"
.\build\bin\vultra_bench.exe --translation-draw-replay `
  --draw-capture-dir "%TEMP%\vultra-20mtd-draw1-final" `
  --draw-replay-external-backend `
  --draw-replay-shader-dir "%TEMP%\vultra-20mtd-draw1-final-shaders" `
  --validation `
  --json docs\benchmarks\2026-12-09-t132-external-draw-replay\replay.json
```

The draw capture directory contains the RTV before/after, VB/IB, three VS
constant buffers, input layout, texture and sampler state. The shader inventory
`manifest.txt` is matched by the draw's captured VS/PS FNV-1a hashes, so the
exact `shader_4_vs.dxbc`/`shader_5_ps.dxbc` pair is translated.

## Implementation changes

- `--translation-draw-replay` now accepts `--draw-replay-external-backend` and
  `--draw-replay-shader-dir <dir>`.
- The replay loads the matching shaders from the inventory by hash, translates
  both with the checked external wrapper, and rejects control/perturbation
  modes.
- The dxbc VS uses cb0/cb1/cb2 at set 0 bindings 0/1/2. The dxbc PS emits
  separate sampler/image descriptors at set 0 bindings 0/1, colliding with the
  VS UBOs; `RemapDescriptorSet` moves the PS decorations to set 1. Set 1 binds
  `VK_DESCRIPTOR_TYPE_SAMPLER` at binding 0 and
  `VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE` at binding 1.
- The external path opts into Vulkan 1.3 with
  `bufferDeviceAddress`/`vulkanMemoryModel`, strips the unsupported 32-bit
  `DenormFlushToZero` mode, and gates success on `validation_clean`.
- The hand-written shader render path is unchanged; `validation_clean` now gates
  both the hand-written and external replay branches.

## Verification

```text
136 unit tests, 0 failures
CTest 3/3 passed
draw replay exit 0
pixels_match=true, max_delta=0, mismatched_pixels=0
validation_clean=true, validation_error_count=0
```

`run-log.txt` records the Vulkan 1.3 instance, enabled memory-model/device-
address features and the denorm strip. `replay.json` is the machine report and
records the validation count, pixel comparison and the fields that drive the
exit code; `verification.txt` is a derived summary. `shader-inventory.txt` is
the captured shader manifest used
for hash matching.

## Limits

- Secondary MIT `dxbc-spirv` backend only; ADR-059's primary
  `vkd3d-compiler` remains unexercised.
- One draw from one game at one resolution. This is not a full frame, a
  multi-pass scene, a game render-path replacement, or general compatibility.
- The PS descriptor remap assumes dxbc-spirv set-0 sampler/image output and the
  captured cb0/cb1/cb2 UBO layout. Other shaders need reflection/mapping.
- `--gpus` is not yet wired into the textured/external draw replay; it selects
  the first usable GPU.
- The denorm fix-up is a compatibility path, not exact float-control semantics.
- The captured DXBC/RTV data stays outside the repository; only derived
  evidence and translated modules are committed.
