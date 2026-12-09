# Real external DXBC backend exercise (T-130)

Date: 2026-12-09
Status: the checked external wrapper translated the captured 20 Minutes Till
Dawn VS/PS pair through a real, MIT-licensed backend and both SPIR-V modules
passed `spirv-val`. `vkd3d-compiler` is still not available, and these modules
have not yet been replayed through the Vultra Vulkan pipeline. No pixel-equality
claim is made here.

## Inputs

The pair is the previously captured 20MTD shader pair. Its FNV-1a checksums
match `docs/benchmarks/2026-12-07-translation-game-shader-vs-ps.json`.

| Stage | Source file | Bytes | SHA-256 | Wrapper `input_checksum` |
|---|---|---|---|---|
| VS | `%TEMP%\vultra-20mtd-shaders\shader_2_vs.dxbc` | 636 | `E78E3DFF6AA7FB59C3FCEA8AB4D84E8C71561E90BF2DB50EEECA9505D537DC6E` | `0x9a2a922d7dd90590` |
| PS | `%TEMP%\vultra-20mtd-shaders\shader_3_ps.dxbc` | 244 | `D0699C6FCC984456AE0D38E64398493D3460AADB78DA4E8F7B8133BCF42D7AC5` | `0x391092b7a0b9817f` |

## Backend

The primary ADR-059 candidate `vkd3d-compiler` is not installed on this machine.
There is no `winget` package, the WineHQ source build requires `widl`, and the
vkd3d-proton v3.2 release archive contains only `d3d12.dll`/`d3d12core.dll`.
The existing supported secondary backend was therefore built from source in a
temporary directory and supplied explicitly:

- Project: `doitsujin/dxbc-spirv`, `tools/dxbc_compiler.exe`
- Commit: `2ecf5bc90a18faf8ed54d2e54f5bb973fdfc445f`
- License: MIT (Copyright (c) 2025 Philip Rebohle)
- Build: MSVC 19.52.37029 x64, meson 1.12.1, ninja,
  `--buildtype release -Denable_tools=true -Denable_tests=false`
- Binary SHA-256: `31656A62A86E2D6CC41D97500388E5062F4A7454FBFAF0606A26AB349B2B1FB2`
- Binary bytes: 1,445,888

The binary is **not** committed to this repository. `backend-identity.txt`
records the full identity and help excerpt.

## Commands

```powershell
$env:VULTRA_DXBC_SPIRV_BACKEND = "<temp>\dxbc-spirv-src\build\tools\dxbc_compiler.exe"
.\build\bin\vultra_dxbc_spirv.exe `
  --input "%TEMP%\vultra-20mtd-shaders\shader_2_vs.dxbc" `
  --profile vs_5_0 --timeout-ms 30000 `
  --output "docs\benchmarks\2026-12-09-t130-real-dxbc-backend\20mtd-shader_2_vs.spv" `
  --json   "docs\benchmarks\2026-12-09-t130-real-dxbc-backend\20mtd-shader_2_vs.json"

.\build\bin\vultra_dxbc_spirv.exe `
  --input "%TEMP%\vultra-20mtd-shaders\shader_3_ps.dxbc" `
  --profile ps_5_0 --timeout-ms 30000 `
  --output "docs\benchmarks\2026-12-09-t130-real-dxbc-backend\20mtd-shader_3_ps.spv" `
  --json   "docs\benchmarks\2026-12-09-t130-real-dxbc-backend\20mtd-shader_3_ps.json"

& "C:\VulkanSDK\1.4.363.0\Bin\spirv-val.exe" --target-env vulkan1.3 <module.spv>
& "C:\VulkanSDK\1.4.363.0\Bin\spirv-dis.exe" <module.spv> -o <module.spvasm>
```

The recorded wrapper invocation used the default secondary-backend argument
pattern, visible in the JSON as `<temp>\shader.dxbc --spv <temp>\shader.spv`.
No `VULTRA_DXBC_SPIRV_ARGS` override was used.

## Results

| Stage | Outcome | Exit | Output bytes | Output FNV-1a | Backend duration | `spirv-val` Vulkan 1.3 |
|---|---|---|---|---|---|---|
| VS | `translated` | 0 | 4,388 | `0xa8cde844ddce139b` | 18.2287 ms | exit 0, no diagnostics |
| PS | `translated` | 0 | 852 | `0xd6cb7af2f74b58e2` | 18.4272 ms | exit 0, no diagnostics |

Both JSON reports have `success=true`, empty `backend_stdout` and
`backend_stderr`, and a 30,000 ms timeout. A VS rerun produced the same
4,388-byte count and `0xa8cde844ddce139b` checksum, so this backend output is
deterministic for the captured input.

The disassembly records:

- VS: `OpEntryPoint Vertex %main "main"`, SPIR-V 1.6.
- PS: `OpEntryPoint Fragment %main "main"`, SPIR-V 1.6.
- Capabilities: `Shader`, `PhysicalStorageBufferAddresses`,
  `VulkanMemoryModel`, `RoundingModeRTE`, `DenormFlushToZero`;
  `OpMemoryModel PhysicalStorageBuffer64 Vulkan`.

## Why this is not a runtime translation result

The modules are statically valid, but Vultra's `vk::Device::Create` currently
enables only base `VkPhysicalDeviceFeatures`. A replay would first need the
Vulkan memory-model and buffer-device-address features (plus the float-control
execution modes) enabled and validated on the selected device. Until that is
done, the only real-game pixel-equality evidence remains the earlier
hand-translated 20MTD replay. This run proves the checked external wrapper and
a real DXBC compiler agree on the captured input; it does not prove the Vultra
render path consumes the result.

The primary ADR-059 backend remains unexercised. Supplying or approving a
`vkd3d-compiler` executable is still an operator action, and no third-party
binary is bundled here.

## Files

- `20mtd-shader_2_vs.json`, `20mtd-shader_3_ps.json` - wrapper reports.
- `20mtd-shader_2_vs.spv`, `20mtd-shader_3_ps.spv` - generated modules.
- `20mtd-shader_2_vs.spvasm`, `20mtd-shader_3_ps.spvasm` - `spirv-dis` output.
- `backend-identity.txt` - backend commit, license, binary hash, build recipe.
- `validation.txt` - `spirv-val` commands and exit codes.
