# Vultra — Third-Party Dependencies and Licensing

Vultra itself is an original implementation. This file records every third-party
component, its license, and how it is used. Update it before integrating any
external code or binary.

## Build-time / development dependencies (not distributed with Vultra)

| Component | License | Use | Distribution |
|---|---|---|---|
| Khronos Vulkan-Headers (`vulkan/vulkan.h`) | Apache-2.0 OR MIT | Compile-time API declarations | Header only; no binaries redistributed |
| Khronos Vulkan SDK tools (`glslc`, `spirv-opt`, etc.) | Apache-2.0 / various | Build-time shader compilation | Not redistributed |
| CMake / Ninja | BSD-3-Clause / Apache-2.0 | Build system | Not redistributed |
| MSVC / Windows SDK | Microsoft license | Compiler/platform SDK | Not redistributed |
| NVIDIA display driver | NVIDIA license | Vulkan loader/ICD used at runtime on the dev machine | **Not redistributed**; loaded from the installed driver |

## Runtime dependencies

Vultra links no third-party runtime libraries in the MVP. It uses the Windows
system APIs (Win32, Direct2D, DirectWrite, Shell) under the Windows SDK license.
Vulkan is loaded dynamically from the user's installed driver; Vultra does not
ship Vulkan binaries.

## Test/validation tools (not shipped)

| Component | License | Use |
|---|---|---|
| Khronos Validation Layers | Apache-2.0 | Optional runtime validation during development |
| RenderDoc / GFXReconstruct | MIT / Apache-2.0 | Optional future frame debugging |

## Planned integrations (research only, not yet used)

| Component | License | Status / obligations |
|---|---|---|
| DXVK | Zlib | Research. If shipped: preserve copyright/license notice; per-game activation |
| VKD3D-Proton | LGPL-2.1-or-later | Research. If shipped as a separate DLL: provide source, notices, relinking means; no static linking |
| D8VK | Zlib | Research |
| WineD3D | LGPL-2.1-or-later | Research; LGPL obligations as above |
| SPIRV-Tools | Apache-2.0 | Planned optimization integration (can be linked or invoked) |
| SPIRV-Cross | Apache-2.0 | Planned shader reflection |
| Vulkan Memory Allocator | MIT | Planned allocator integration |
| Dear ImGui | MIT | Optional developer-tools UI (not used in shipped launcher) |

No translation-layer binary, source snapshot or vendor DLL is present in this
repository. `docs/research/TRANSLATION_INTEGRATION.md` records the obligations
that would apply if one is added. ADR-009 currently forbids bundled third-party
binaries; shipping DXVK/VKD3D-Proton requires a new ADR and an update to this
file in the same change.

`vultra_d3d11_proxy.dll` and `vultra_dxgi_proxy.dll` are original Vultra
implementations. They use only the Windows SDK `d3d11.h`/`dxgi1_2.h`
declarations and forward to the system DLLs at runtime; they contain no
third-party translation code. The proxies are built from this repository and
are not a redistribution of DXVK, VKD3D-Proton or a vendor DLL.
`vultra_d3d11_app.exe` is an original standalone test application built from
this repository; it contains no third-party code. `vultra_d3dcompiler_proxy.dll`
is an original forwarding/capture proxy; dxc, spirv-val and the Vulkan SDK are
external tools invoked at runtime, not bundled or redistributed.

The Vultra source, GLSL shaders and benchmark reports in this repository are
original work produced for this project unless a file states otherwise.

## Rules

1. Never copy code without recording its origin, license and modifications.
2. Preserve all copyright and license notices in source and binary distributions.
3. LGPL components must remain dynamically replaceable; do not statically link
   them into Vultra without a legal review and a relink path.
4. Do not redistribute GPU vendor binaries (loader, ICD, driver DLLs).
5. Third-party binaries are never downloaded and executed silently at runtime.
6. This file must be updated in the same change that introduces a dependency.
