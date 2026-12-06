# Vultra — Research Database

This file indexes technical research. Detailed reports live in `docs/research/`.
Citations must point to sources that were actually consulted; marketing claims
are not treated as verified evidence. Research findings are **not** claims that
the feature is implemented.

## Reports

| Report | Owner | Status | Topics |
|---|---|---|---|
| `docs/research/MULTIGPU_RESEARCH.md` | Agent 2 | Complete (2026-12-06), 425 lines, 49 references | Vulkan device groups, external memory, AFR/SFR, performance methodology, translation landscape |
| `docs/research/TRANSLATION_INTEGRATION.md` | Agent 3 | Complete (2026-12-06), 400 lines, 40 references | DXVK/VKD3D-Proton on native Windows, activation, licensing, staged plan, VGIR instrumentation |

## Key verified findings — multi-GPU (Agent 2)

- **Device groups are driver-formed.** Devices can only be combined into one
  logical device when the driver reports them in the same group; the development
  machine's two GPUs are in separate groups. Cross-vendor merging is not a
  Vulkan feature. Vultra therefore creates one logical device per GPU.
- **External memory handles are UUID-gated.** Sharing a resource requires the
  participating devices/drivers to agree on a compatible UUID; handles are not a
  universal cross-vendor transport.
- **P2P DMA is topology- and driver-dependent.** Resizable BAR and PCIe switch
  topology affect whether peer transfers are possible or beneficial; a
  CPU-staged fallback remains necessary.
- **AFR** can raise throughput but breaks or stresses temporal effects,
  frame-pacing, inputs and titles that assume one device; compatibility detection
  is required before enabling it.
- **SFR** avoids many temporal hazards but introduces tile-boundary work,
  duplicated geometry where required, composition cost and load imbalance.
  Render-pass/device-mask partitioning needs real dependency analysis.
- **Performance methodology:** report GPU busy, transfer, composition and wall
  time separately; never infer correctness from speed or speed from validation.

## Key verified findings — translation (Agent 3)

- **DXVK 3.2** is the proposed D3D11 path; **VKD3D-Proton 3.2 + DXVK DXGI** is
  the proposed D3D12 path. Neither is integrated or validated by Vultra.
- **Activation:** application-local DLL replacement is the Phase 3 default;
  proxy DLLs and injection are deferred; `System32`/`SysWOW64` replacement is
  prohibited. Environment variables are per-process. Protected titles remain
  native and are never patched or bypassed.
- **VGIR instrumentation** belongs inside the translation layer for D3D
  semantics, with a per-process Vulkan layer for barriers, pipelines, submits
  and presents.
- **Licensing:** DXVK is zlib; VKD3D-Proton and WineD3D are
  LGPL-2.1-or-later. Any distribution requires separate, replaceable DLLs,
  notices, source/offer compliance and no static LGPL linking. ADR-009 currently
  forbids bundled third-party binaries; shipping translation DLLs needs a new
  ADR and a `LICENSES.md` update before code.
- **Open questions:** Agility SDK handling, DXGI 1.6 features (flip model,
  DirectComposition, MPO, frame statistics), HDR/color-space behavior, mixed
  D3D11/D3D12 titles, anti-cheat/DRM detection defaults, and Windows vendor
  driver gaps.

## Primary references

- Vulkan specification — https://docs.vulkan.org/spec/latest/
- Vulkan Guide — https://docs.vulkan.org/guide/latest/
- Vulkan Loader — https://github.com/KhronosGroup/Vulkan-Loader
- Vulkan Validation Layers — https://github.com/KhronosGroup/Vulkan-ValidationLayers
- Vulkan Samples — https://github.com/KhronosGroup/Vulkan-Samples
- SPIRV-Tools — https://github.com/KhronosGroup/SPIRV-Tools
- SPIRV-Cross — https://github.com/KhronosGroup/SPIRV-Cross
- DXVK — https://github.com/doitsujin/dxvk
- VKD3D-Proton — https://github.com/HansKristian-Work/vkd3d-proton
- Vulkan Memory Allocator — https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator
- DirectX Graphics Samples — https://github.com/microsoft/DirectX-Graphics-Samples
- DirectX Shader Compiler — https://github.com/microsoft/DirectXShaderCompiler
- RenderDoc — https://github.com/baldurk/renderdoc
- GFXReconstruct — https://github.com/LunarG/gfxreconstruct

## Verified environment facts (this project)

- Windows 11 Pro 10.0.26300, Ryzen 9 7900X.
- GPUs: NVIDIA RTX 5060 (device ID 0x2D05, PCI 0000:01:00.0) and RTX 3050
  (0x2507, PCI 0000:05:00.0), driver 621.47.0.0, Vulkan 1.4.357.
- Device groups: separate (`group 0 of 2`, `group 1 of 2`), confirmed by
  `vultra_bench --list-gpus`; both expose graphics/compute/transfer queues,
  64-bit timestamps, dynamic rendering, descriptor indexing, timeline
  semaphores, memory budget and Win32 external-memory/semaphore extensions.
- Vulkan SDK 1.4.363.0 installed; system loader absent; NVIDIA DriverStore
  loader/ICD works when explicitly selected for the process. Confirmed with
  `vulkaninfoSDK` and Vultra's own enumeration.
- Measured 4K distributed compute/render output matches the single-GPU reference
  exactly (0 mismatches); end-to-end is transfer-bound on the current RTX 3050
  link. See `BENCHMARKS.md`.

## Research principles

- Prefer specifications, source repositories and reproducible measurements.
- Distinguish verified behavior, documented behavior and inference.
- Record uncertainty explicitly; re-check versions and dates.
- A research report is a plan or evidence summary, never an implementation claim.
