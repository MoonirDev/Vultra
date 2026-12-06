# Translation Integration on Native Windows

**Status:** Research and design only. No translation code exists in Vultra yet. **Owner:** Agent 3 (Graphics Translation).
**Research date:** 2026-12-06. Versions and upstream statements are a snapshot; re-verify before implementation.
**Scope:** D3D8/9/10/11/12 to Vulkan on native Windows 10/11. OpenGL/Zink is covered only as a later option.
**Evidence:** `[V]` verified in upstream docs/source/release notes, `[U]` user report or third-party build, `[?]` unknown and must be measured. `[R#]` are references.

## 0. Summary

- DXVK and VKD3D-Proton ship Windows PE DLLs, but upstream does **not** officially support DXVK on Windows and calls VKD3D-Proton's Windows use "mostly relevant for developer testing" [R1][R2][R10].
- D8VK is merged into DXVK. WineD3D is Wine-internal. Zink is OpenGL-on-Vulkan, not a D3D translator [R14][R15][R17][R19].
- The safe model is **per-game, opt-in, application-local DLL replacement** with staging, hashing and rollback. No global replacement, no automatic registry redirection, no injection into protected titles.
- Phase 3a proves D3D11 through DXVK on a non-protected sample; Phase 3b proves D3D12 through VKD3D-Proton plus DXVK's DXGI, still single-GPU and non-protected. VGIR instrumentation is two-layer: D3D API hooks for semantic intent plus a Vulkan layer for translated barriers, pipelines and presents.
- Licensing: DXVK is zlib; VKD3D-Proton and WineD3D are LGPL-2.1-or-later. Ship separate DLLs, publish notices/source, allow replacement, never statically link LGPL code.
- Hard stops: no anti-cheat evasion, no DRM bypass, no kernel driver, no silent global changes. Protected titles run unmodified in native mode.

## 1. Current state

### 1.1 Vultra repository

`[V]` Vultra has a working Phase 0-2 MVP: dynamic Vulkan loading, GPU enumeration, deterministic single/multi-GPU benchmarks, weighted row/tile distribution, a Win32/Direct2D launcher and tests (`PROJECT_STATE.md`, `ARCHITECTURE.md`). Vultra Translate is **research only**: no `src/translate`, no translation DLL in the repo, and no game launched through translation. `ADR-009` currently keeps third-party binaries out of the repo, so shipping DXVK/VKD3D-Proton needs a new ADR and a `LICENSES.md` update.

### 1.2 Translation projects on native Windows

| Project | Role | Native Windows status (2026-12-06) | Main blockers | License |
|---|---|---|---|---|
| DXVK 3.2 | D3D8/9/10/11 -> Vulkan, plus DXGI | PE DLLs load and run; upstream says "we do **not support it** officially" [R2] | FSE, HDR/VRR, DLL load order, anti-cheat, overlays, AMD/Intel drivers, shared resources [R2][R3] | zlib [R7] |
| VKD3D-Proton 3.2 | D3D12 -> Vulkan | `d3d12.dll` + `d3d12core.dll`; usable on Windows, "mostly relevant for developer testing" [R10] | No DXGI of its own; Agility SDK; strict Vulkan features; Windows builds not stress-tested [R10][R32] | LGPL-2.1-or-later [R12] |
| D8VK | D3D8 -> Vulkan | Merged into DXVK; use DXVK's `d3d8.dll` [R14] | No separate project to integrate | zlib [R7][R14] |
| WineD3D | D3D -> OpenGL/Vulkan inside Wine | No supported modern standalone Windows build; third-party legacy wrappers exist [R17][R18] | Wine-internal; OpenGL/Vulkan renderers but not a standalone translation SDK | LGPL-2.1-or-later [R16] |
| Mesa Zink | OpenGL -> Vulkan | Mesa Windows builds can replace `opengl32.dll`; community packaging [R19][R21] | OpenGL only; WGL/Kopper support is community-tested; known bugs/perf gaps [R22] | MIT core; audit per-file [R20] |
| DXVK Native | DXVK for native Linux apps | Not the Windows path; needs SDL3/SDL2/GLFW WSI [R1] | Requires `DXVK_WSI_DRIVER` and a non-Win32 window system | zlib [R7] |

### 1.3 DXVK

`[V]` DXVK is "A Vulkan-based translation layer for Direct3D 8/9/10/11" for Linux/Wine; its release DLLs are MinGW-built PE binaries [R1]. The Windows wiki warns about DLL loading, fullscreen, overlays, vendor libraries and drivers [R2]:

- Some games load `dxgi.dll`/`d3d11.dll` from `System32`, mixing native and translated DLLs. The wiki mentions registry `DevOverride` as a developer workaround and explicitly says **do not** replace `System32`/`SysWOW64` DLLs [R2][R24].
- DXVK blocks Vulkan exclusive fullscreen by default; `dxvk.allowFse = True` opts in but can break games with additional GDI windows and alt-tab [R2][R6].
- Anti-cheat-protected games may refuse to start; the wiki names Genshin Impact. Overlays (Steam/Epic/Uplay/Origin, GeForce Experience, RTSS, OBS, Bandicam, some mods) can interfere. AMDAGS/NVAPI may crash if resources were not created by native D3D11 [R2].
- AMD and Intel Windows Vulkan drivers are not tested by DXVK; NVIDIA's Vulkan driver is largely shared with Linux. DXVK 2.7 said supporting the AMD Windows driver "is no longer a priority" and noted older Polaris/Vega Windows drivers are effectively discontinued [R2][R39]. Microsoft's Dozen (a Vulkan-to-D3D12 layer) cannot run DXVK and can conflict with a real Vulkan driver; a game creating both D3D11 and D3D12 devices needs DXVK **and** VKD3D-Proton [R2].

`[V]` D3D11 predication is ignored, video APIs are generally unsupported, and shared resources "will never work **at all** on Windows"; feature level reaches 12_1 [R3]. DXVK 3.x requires Vulkan 1.4 plus `VK_EXT_depth_clip_enable`, `VK_KHR_maintenance5/6`, `VK_KHR_load_store_op_none`, `VK_EXT_robustness2`, `VK_EXT_transform_feedback`, 256-byte push constants, descriptor indexing, 8/16/64-bit integer support and `scalarBlockLayout` [R40]. DXVK 3.2 (2026-11-26) also disables `VK_EXT_descriptor_heap` on AMD's Windows driver due to reported issues, at a considerable CPU-bound cost on RDNA3/4 [R4].

### 1.4 VKD3D-Proton

`[V]` VKD3D-Proton provides native Win32 `d3d12.dll` + `d3d12core.dll` for Wine or Windows, but "Native Windows use is mostly relevant for developer testing purposes" [R10]. It does **not** supply DXGI; DXVK 2.1+ and VKD3D-Proton share a DXGI implementation, so a D3D12 game needs VKD3D-Proton **and** DXVK's `dxgi.dll` [R10].

`[V]` Requirements are aggressive: Vulkan 1.3, descriptor indexing with at least 1,000,000 update-after-bind descriptors, `samplerMirrorClampToEdge`, `shaderDrawParameters`, `VK_EXT_robustness2`, `VK_KHR_push_descriptor`; descriptor buffer and mutable descriptor type are recommended [R10]. The project targets Linux/Proton drivers, so Windows drivers must be probed, not assumed. Building on Windows is supported for testing but "we do not stress test these builds at all" [R10].

`[V]` VKD3D-Proton 3.2 (2026-12-04) makes descriptor heap the default and calls it a major backend change [R11]. Whether that default is safe on AMD/Intel Windows drivers is `[?]`, especially since DXVK disabled the corresponding extension on AMD Windows [R4].

### 1.5 D8VK, WineD3D and Zink

`[V]` D8VK's repository says "d8vk has been merged into dxvk. Development will continue there" [R14]. DXVK ships `d3d8.dll` (which needs `d3d9.dll`); do not integrate the archived fork [R1].

`[V]` WineD3D is built inside Wine, uses Wine headers (`wine/debug.h`, `wine/wined3d.h`), Wine-specific registry keys such as `HKCU\Software\Wine\Direct3D`, and `WINE_D3D_CONFIG` [R17]. It has OpenGL and Vulkan renderers, but it is not published as a standalone Windows translation SDK. `[U]` Third-party "WineD3D for Windows" wrappers are cross-built/patchy, upstream-unsupported, and target OpenGL [R18]. `[V]` Zink is a Gallium driver that emits Vulkan calls for OpenGL; it is not a Direct3D translator [R19]. `[U]` Windows packages expose it through `opengl32.dll`/`libgallium_wgl.dll` and `GALLIUM_DRIVER=zink`; WGL/Kopper is community-maintained, with reported bugs and lower performance than Linux [R21][R22]. Mesa core is MIT, but individual files may differ [R20].

## 2. Activating a runtime per game

### 2.1 Mechanisms

| Mechanism | What it does | Advantages | Risks / limits | Vultra policy |
|---|---|---|---|---|
| Application-local DLLs | Copy the DXVK/VKD3D-Proton DLL set beside the exe | Normal loader; no injection; easy rollback; standard deployment | Modifies install; changes hashes; some games load from `System32`; arch mismatch; anti-cheat/DRM may block | **Default for Phase 3**, staged with manifest + backup |
| Proxy DLL | Small Vultra DLL forwards exports to a versioned runtime | Central updates; signable; one activation point | Must forward every export; extra failure point; still app-local | Later; not Phase 3 |
| DLL injection | Inject a loader/proxy into a running process | Works when app-local is impossible | Invasive; unstable; anti-cheat flags it; protected processes reject it | **Developer harness only; never protected/online titles** |
| Environment variables | Per-child `DXVK_CONFIG`, `DXVK_HUD`, `DXVK_FILTER_DEVICE_NAME`, `VKD3D_CONFIG` | No file changes; per-process; auditable | Only configures DLLs that are already loaded | **Always per-process**, never system-wide |
| Registry `DevOverride` / `.local` | DLL redirection (machine-wide or per-app) | Fixes stubborn load-order cases | `DevOverride` is global, developer-only and can break the system [R2][R24] | Not automatic; manual unsupported workflow at most |
| `System32`/`SysWOW64` replacement | Replace OS DLLs | None | Breaks Windows and anti-cheat/DRM | **Prohibited** |

`[V]` For unpackaged apps the loader normally searches the executable directory before system directories, which is why app-local replacement works [R23]. `[V]` Microsoft documents DLL search-path manipulation as a binary-planting vector; use explicit paths, hash validation and least privilege [R26][R27]. `[V]` Microsoft documents `CreateRemoteThread` as starting a thread in another process; it is an injection primitive and not a safe default [R25].

### 2.2 Activation flow

1. **Probe** the PE (architecture, imports), game directory (Agility SDK `D3D12Core.dll`, anti-cheat/DRM modules), launcher and driver, then **classify** as `Unprotected`, `Unknown`, `AntiCheat` or `Drm`; protected titles force native.
2. **Plan** the exact DLL set, architecture, mode and per-child environment; show the user before writing.
3. **Stage** DLLs into a per-game staging/game directory, back up collisions, write SHA-256 hashes, versions, licenses and a rollback token. Never write outside those roots.
4. **Launch** with a per-process environment block and working directory; do not touch global `PATH` or user variables.
5. **Instrument** via the translation-layer hooks and/or a Vulkan layer; **restore** on exit, crash or request, recovering an incomplete journal before the next launch.
6. **Fall back** to native if activation or repeated runs fail, and record backend version, driver and error.

### 2.3 Security, anti-cheat and DRM

- Treat the game directory as untrusted. Load only validated runtime DLLs from the staging root by full path; use `LOAD_LIBRARY_SEARCH_*` where Vultra controls the load [R23][R26][R27]. Never run the game elevated; translation needs no admin rights, while injection and machine-wide registry redirection do.
- `[V]` DXVK's README warns that manipulating Direct3D libraries in multiplayer "may be considered cheating and can get your account **banned**"; the Windows wiki names Genshin Impact as refusing DXVK [R1][R2].
- `[U]` Reports include Rocket League/EAC "Untrusted System File" [R29], a GameGuard title reporting "Hack attempt found" [R30], and an EA anti-cheat crash in an Authenticode check where DXVK added a compiler-flag workaround, not a bypass [R31].
- `[?]` No public guarantee exists that replacing `d3d11.dll`/`dxgi.dll`/`d3d12.dll` is compatible with any DRM or anti-tamper product. Assume it is not. No executable patching, license emulation, activation redirect or protection bypass is allowed. DRM titles run native; record compatibility only as unknown until a publisher or reproducible public test says otherwise.

### 2.4 Activation manifest

```text
game/backend: <exe, SHA-256, arch> | dxvk-3.2 | vkd3d-proton-3.2
mode/protection: application-local | proxy | native | unprotected | unknown | anti-cheat | drm
files: <source, destination, SHA-256, license>; env: <name=value, child scope>
backups/rollback: <path, SHA-256> | <uuid>
result: success | failed:<stage> | rolled-back
```

## 3. Staged integration plan

### 3.1 Phase 3a - D3D11 via DXVK (non-protected sample)

**Scope:** 64-bit and 32-bit D3D11 samples (one Microsoft DirectX-Graphics-Samples app, one internal test app); DXVK 3.2 `d3d11.dll` + `dxgi.dll` [R1] (+ `d3d10core.dll` only for D3D10); windowed and borderless; HDR off; single GPU; application-local only.

**Work items:** `DxvkBackend` adapter; staging/session/journal; per-process `DXVK_CONFIG`, `DXVK_HUD`, `DXVK_FILTER_DEVICE_NAME/UUID`, `DXVK_LOG_LEVEL` [R1]; D3D11 API hooks for draws/state/resources/shaders plus a Vulkan layer for barriers/pipelines; native-vs-DXVK frame comparison with checksums and RenderDoc/GFXReconstruct captures.

**Exit criteria:** sample renders correctly in windowed/borderless for 30 minutes; draw, pipeline, resource and present events reach VGIR with frame IDs; rollback restores every file and hash; capability report says "unsupported upstream" and lists version, driver and gaps; no writes outside the staging/game directory.

### 3.2 Phase 3b - D3D12 via VKD3D-Proton (non-protected sample)

**Scope:** VKD3D-Proton 3.2 `d3d12.dll` + `d3d12core.dll` plus DXVK 3.2 `dxgi.dll` [R10]; 64-bit D3D12 samples including one Agility SDK sample and one simple DXR sample if supported; single GPU; HDR/VRR as separate cases; no anti-cheat/DRM titles.

**Work items:** `Vkd3dProtonBackend` with strict Vulkan feature probing [R10]; Agility SDK detection (`D3D12Core.dll`, `D3D12SDKVersion`/`D3D12SDKPath`) and refusal/warning rather than silent override [R32][R36]; hooks in `command*.c`/`device.c`; `VKD3D_CONFIG=no_descriptor_heap` A/B test per vendor [R11]; per-driver HDR/VRR runs.

**Exit criteria:** sample renders correctly for 30 minutes; explicit `ResourceBarrier` events carry before/after states and resource IDs; PSO events carry shader IDs, formats, sample count and cache-hit flag; Agility SDK sample works or is rejected clearly; HDR/VRR reported per driver as verified/unsupported/unknown.

### 3.3 Later (not Phase 3 gate)

D3D8/D3D9 through DXVK's `d3d8.dll`/`d3d9.dll` [R1]; OpenGL through Zink only if Windows packaging/WSI is acceptable [R19][R21]; WineD3D as a reference only, never a shipped backend.

### 3.4 VGIR instrumentation and the correct interception layer

VGIR needs API intent, resource identity, pipeline state and dependencies, not only GPU commands.

| VGIR need | D3D11 source | D3D12 source | Vulkan layer |
|---|---|---|---|
| Draw/dispatch | DXVK `D3D11CommonContext::Draw*`/`Dispatch` [R8] | VKD3D `d3d12_command_list_Draw*`/`Dispatch` [R13] | `vkCmdDraw*`, `vkCmdDispatch*` |
| Pipeline | DXVK state objects + shader modules; Vulkan PSO created lazily | VKD3D `CreateGraphics/ComputePipelineState` [R13] | `vkCreate*Pipelines` |
| Barriers | D3D11 has none; DXVK inserts them | VKD3D `ResourceBarrier` [R13] | `vkCmdPipelineBarrier2` |
| Resources | DXVK `CreateBuffer`/`CreateTexture*` [R8] | VKD3D committed/placed resources | `vkCreateBuffer`/`vkCreateImage` |
| Descriptors | DXVK shader-resource/sampler/CB binds | VKD3D descriptor heaps + root signature | `vkCmdBindDescriptorSets` |
| Submit/present | DXVK `Flush`/`Present` | VKD3D `ExecuteCommandLists`/`Present` | `vkQueueSubmit2`/`vkQueuePresentKHR` |

- **D3D11:** hook inside DXVK. A Vulkan-only capture loses D3D11 state, feature-level behavior and deferred/immediate context distinction; barriers must come from DXVK's Vulkan path or a layer.
- **D3D12:** hook inside VKD3D-Proton. Draws, barriers, PSOs and heaps are explicit there; a Vulkan-only capture loses original D3D12 state.
- **Vulkan layer:** use for translated barriers, actual pipeline creation, queue submits/presents and driver-level truth. Load it explicitly per child process via `VK_INSTANCE_LAYERS`, never as a system-wide implicit layer [R37].
- **Do not double-count.** Tag events `source = d3d11 | d3d12 | vulkan` and correlate by `frame_id`, `command_list_id`, `pipeline_id`, `resource_id`, `submit_id`. VGIR merges streams.

**Phase 4 gates:** instrumentation allocates no heap and blocks no render thread per frame; dropped events are counted; a frame is reconstructible from events alone; D3D11 implicit and D3D12 explicit barriers map to one VGIR dependency model; capability/manifest data is stable enough for honest launcher display.

## 4. Licensing obligations

### 4.1 Components

| Component | License | Shipping model | Key obligations |
|---|---|---|---|
| DXVK (`d3d8/9/10/11`, `dxgi`) | zlib [R7] | Separate PE DLLs | Keep notice; mark altered versions; do not misrepresent origin |
| VKD3D-Proton | LGPL-2.1-or-later [R12] | Separate DLLs, dynamically loaded | Notices + license; source and modifications; relink/replace; LGPL §6 |
| WineD3D | LGPL-2.1-or-later [R16] | Not planned | Same LGPL obligations if shipped |
| Mesa/Zink | MIT core; per-file licenses [R20] | Optional later | Preserve notices; audit the build |
| VKD3D-Proton build deps (dxil-spirv; Vulkan/SPIRV-Headers) | MIT; Apache-2.0/MIT; MIT | dxil-spirv linked; headers compile-time | Audit the exact release; LGPL is not the only license |

### 4.2 zlib (DXVK)

`[V]` zlib permits commercial use, modification and redistribution if origin is not misrepresented, altered source is plainly marked, and the notice is not removed [R7]. Unmodified binaries need no source distribution. Vultra should include the license/copyright in `THIRD_PARTY_NOTICES`, mark patched DLLs as "Vultra-modified DXVK <version>", publish patches, and not imply endorsement.

### 4.3 LGPL-2.1-or-later (VKD3D-Proton, WineD3D)

`[V]` LGPL 2.1 §6 requires a prominent notice that the Library is used, a copy of the license, and one of: complete source + relinkable object code (6a), a suitable shared-library mechanism (6b), a written offer valid at least three years (6c), equivalent access from the same download location (6d), or proof the user already received the materials (6e) [R28].

Practical rules:

- Ship `d3d12.dll`/`d3d12core.dll` as separate, unmodified-interface DLLs; never static-link LGPL code into `vultra.exe` or a proprietary adapter.
- Do not strip/obfuscate or prevent replacement with an interface-compatible modified build.
- Because Vultra itself ships the DLL, do **not** rely on 6(b) alone; pair dynamic linking with source or a written offer under 6(a)/6(c)/6(d).
- Publish the exact source, build scripts and Vultra's instrumentation patches next to the binary; include LGPL text, copyright, version/commit and source URL.
- A modified VKD3D-Proton is a derivative work and must be published under LGPL-2.1-or-later. A separate adapter that talks over a narrow C ABI can remain proprietary only if it is not a derivative; get legal review.
- Running the game in another process isolates Vultra's code but does not remove obligations for the distributed DLL.

### 4.4 Packaging rules

1. Separate, versioned DLL directories keyed by upstream release/commit and SHA-256.
2. `THIRD_PARTY_NOTICES.md` with component, version, license, source URL, modifications and hashes.
3. No LGPL code in kernel drivers, shell extensions, injected agents or static libraries.
4. Keep upstream headers/licenses; re-audit every upstream bump.
5. Add source/license links to the launcher's about page and update `LICENSES.md` in the same change that introduces the dependency.

## 5. API compatibility risks on Windows

| Area | Verified | Risk | Unknown / must test |
|---|---|---|---|
| DXGI swapchain | DXVK implements DXGI; VKD3D-Proton relies on it [R9][R10]. 3.1 added present parameters; 3.1.1 added `DXGI_SCALING_NONE`/`SetBackgroundColor` [R5][R38] | Unimplemented features fail or render wrong; coverage still moves | Flip-model, DComp, MPO, output enumeration, frame statistics; which DXGI 1.6+ interfaces games use |
| DirectComposition | Dummy DComp swapchain is "not a valid implementation" [R6] | Titles requiring real DComp fail | Whether they can fall back to HWND |
| Fullscreen exclusive | Default blocks FSE; `dxvk.allowFse=True` can break alt-tab/GDI windows [R2][R6] | VRR/HDR may need FSE; FSE may break overlays | Windows 10 vs 11; multi-monitor |
| HDR | `dxgi.enableHDR` reports Windows HDR mode as enabled but does not build an HDR pipeline [R6]; VKD3D maps metadata to `VkHdrMetadataEXT` [R13] | Wrong gamma/metadata; driver-dependent | HDR10 correctness per vendor; HDR+VRR |
| Overlays | Launcher/GeForce/RTSS/OBS/Bandicam interference is documented [R2] | Lost overlay/recording or crashes | D3D12 overlay behavior; RTSS layer |
| AMD/Intel drivers | Not tested by DXVK; 2.7 deprioritized AMD Windows; 3.2 disables descriptor heap on AMD Windows [R2][R4][R39] | Rendering bugs/perf regressions | Per-driver matrix; VKD3D descriptor-heap safety |
| Vulkan features | NVIDIA's driver is largely shared with Linux [R2]; DXVK 3.x needs Vulkan 1.4 + maintenance5/6, VKD3D 3.2 needs Vulkan 1.3 + descriptor indexing/robustness2 [R10][R40] | Older drivers fail the probe, especially AMD/Intel Windows | Which Windows driver versions qualify; minimum NVIDIA version |
| Agility SDK | Apps can ship local `D3D12Core.dll` selected by `D3D12SDKVersion`/`D3D12SDKPath` [R36] | Replacing `d3d12.dll` may not control the core | Whether VKD3D honors/ignores Agility selection |
| Shared resources | "will never work at all on Windows" [R3] | D3D11/D3D12 interop, capture/overlay paths fail | Which games rely on them |
| Multi-GPU | Translation layers select one Vulkan device [R1] | No automatic multi-GPU; scheduler cannot assume splitting | Device selection/visibility; swapchain failures [R33] |
| Frame pacing | Windows does not sufficiently support `VK_EXT_present_timing` [R4] | Cannot rely on present timing | Alternative: DXGI frame statistics/ETW |

### 5.1 Notes

`[U]` Windows users report `VK_ERROR_NATIVE_WINDOW_IN_USE_KHR`/`CreateSwapChainForHwnd` failures in multi-GPU setups [R33], mixed Flip/Blt presenter flicker [R34], and HDR over-exposure [R35]. These are reports, not root-cause analyses. Treat DXGI as a risk surface: the capability probe must actually create HWND/flip/tearing/DComp swapchains on the machine, not merely check that `dxgi.dll` exists.

`[V]` `dxgi.enableHDR` only makes the game believe the global Windows HDR mode is enabled; it does not build an HDR pipeline [R6]. `[V]` VKD3D-Proton's swapchain code handles `DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020` when `VK_EXT_hdr_metadata` is available [R13]. Vultra must test HDR separately per vendor and default to SDR for the first Phase 3 samples.

`[?]` It is not established whether VKD3D-Proton's `d3d12.dll` honors a game's Agility SDK selection or always loads its own core. Until measured, detect local `D3D12Core.dll`/`D3D12SDKVersion` and refuse translation or test the exact title; never silently replace the game's chosen core.

## 6. Interface proposal: `ITranslationBackend`

### 6.1 Principles

Per-game session, not a global mode; capability-first (probe without activating); no exceptions or STL types across the exported DLL boundary (public C ABI, opaque handles); instrumentation is optional and non-blocking; backends are adapters, while anti-cheat/DRM policy lives in a separate `ProtectionPolicy`; activation touches only paths listed in the request/result.

### 6.2 Interface sketch (C++20, internal)

```cpp
namespace vultra::translate {

enum class Backend : uint8_t { NativeD3D11, NativeD3D12, NativeVulkan,
                               DxvkD3D11, Vkd3dProtonD3D12, DxvkD3D9, ZinkOpenGL };
enum class Mode : uint8_t { None, ApplicationLocal, ProxyLoader, DeveloperInjection };
enum class Protection : uint8_t { Unprotected, Unknown, AntiCheat, Drm };
enum class StatusCode : uint8_t { Ok, Unsupported, ProtectedTitle, MissingDependency,
                                  ActivationFailed, RollbackFailed, InternalError };

struct Status { StatusCode code = StatusCode::Ok; std::string message; };
struct Capabilities {
    Backend backend;
    std::string_view name, version, license_spdx, source_url;
    uint32_t api_major = 0, api_minor = 0, max_feature_level = 0;
    bool hdr = false, vrr = false, fse = false, raytracing = false, overlay_compatible = false;
    bool instrumentation = false, requires_dxgi = false;
    std::span<const std::string_view> modules, required_vulkan; // DLLs; VK extensions/features
    std::span<const std::string_view> limitations;
};

struct Request {
    std::filesystem::path executable, working_directory, staging_root;
    Mode mode = Mode::ApplicationLocal;
    Protection protection = Protection::Unknown;
    bool allow_online = false;
    bool instrumentation = false;
    std::string device_uuid;                        // empty = backend default
};
struct Result { Status status; std::vector<std::filesystem::path> installed_files, backup_files;
                std::string rollback_token; };
struct Frame { uint64_t id = 0, sequence = 0; };
struct Draw { Frame frame; uint64_t pipeline_id = 0; uint32_t vertices = 0, instances = 0,
              indices = 0, first_index = 0, base_vertex = 0; bool indexed = false, indirect = false; };
struct Dispatch { Frame frame; uint64_t pipeline_id = 0; uint32_t x = 0, y = 0, z = 0; };
struct Barrier { Frame frame; uint64_t resource_id = 0;
                 uint32_t before_access = 0, after_access = 0, queue = 0, reason = 0; };
struct Pipeline { Frame frame; uint64_t id = 0, hash = 0;
                  uint32_t api = 0, samples = 0, depth_format = 0; std::span<const uint64_t> shader_ids; };
struct Present { Frame frame; uint64_t swapchain_id = 0;
                 uint32_t sync_interval = 0, flags = 0; bool hdr = false; };

class IInstrumentationSink {
public:
    virtual ~IInstrumentationSink() = default;
    // Called on game/render threads: must be non-blocking, allocation-free, thread-safe.
    virtual void on_frame_begin(const Frame&) noexcept = 0;
    virtual void on_draw(const Draw&) noexcept = 0;
    virtual void on_dispatch(const Dispatch&) noexcept = 0;
    virtual void on_barrier(const Barrier&) noexcept = 0;
    virtual void on_pipeline(const Pipeline&) noexcept = 0;
    virtual void on_present(const Present&) noexcept = 0;
    virtual void on_frame_end(const Frame&) noexcept = 0;
};

class ITranslationBackend {
public:
    virtual ~ITranslationBackend() = default;
    virtual Backend backend() const noexcept = 0;
    virtual const Capabilities& capabilities() const noexcept = 0;

    virtual Status probe(const Request&) = 0;                   // dry run; no writes
    virtual Status select_runtime(std::string_view runtime_id,
                                  std::string_view device_uuid) = 0; // retained until activate()
    virtual Result activate(const Request&, IInstrumentationSink*) = 0;
    virtual Status deactivate() = 0;                            // idempotent; crash-safe
    virtual bool active() const noexcept = 0;
};

class ITranslationRegistry {
public:
    virtual ~ITranslationRegistry() = default;
    virtual std::span<const Capabilities> enumerate() const noexcept = 0;
    virtual std::unique_ptr<ITranslationBackend> create(Backend) = 0;  // destroy = reset()
};

} // namespace vultra::translate
```

### 6.3 Lifecycle and threading

- `probe`/`select_runtime`/`activate`/`deactivate` run on the launcher's control thread, never the game render thread.
- `activate` is atomic from the launcher's view: full staging + committed manifest, or restored state; `deactivate` drains callbacks, restores files, is safe to call twice and recovers from a crash journal.
- Callbacks come from game threads; the sink copies into a lock-free ring and returns. If full, count dropped events; never block.
- Public DLL surface is a C ABI (`vultra_translate_create/destroy/probe/select_runtime/activate/deactivate/poll_events`) with fixed-width types and opaque handles; the C++ types above stay internal. The C ABI wrapper catches internal exceptions and returns `InternalError`; sink callbacks and getters remain `noexcept`.

### 6.4 Proposed module layout

```text
src/translate/
  include/vultra/translate/ITranslationBackend.h
  registry.cpp
  protection_policy.cpp       // anti-cheat/DRM classification, deny rules
  activation_planner.cpp      // DLL set, architecture, staging, manifest
  runtime_store.cpp           // versioned DLLs, hashes, licenses
  session.cpp                 // per-game lifecycle + rollback journal
  instrumentation_bridge.cpp  // C ABI ring buffer + VGIR ingest
  backends/{dxvk,vkd3d_proton,native,zink}_backend.cpp
```

This matches ARCHITECTURE.md's "Vultra Translate" module and keeps policy, storage, instrumentation and the launcher decoupled.

## 7. What Vultra will not do, and safe mode

### 7.1 Prohibited

Vultra will **not**:

1. Bypass, disable, spoof or evade any anti-cheat (EAC, BattlEye, GameGuard, Vanguard, XignCode), including blocking telemetry or hiding modules.
2. Bypass, emulate, patch or circumvent any DRM, license check, activation server or anti-tamper product.
3. Replace `System32`/`SysWOW64` DLLs, modify global `PATH`, or enable machine-wide `DevOverride` automatically.
4. Inject into protected/anti-cheat processes, services or higher-integrity processes, or install a kernel driver, unsigned driver, hypervisor or boot-level component.
5. Silently activate translation for all games or for a game the user did not select.
6. Ship game executables, assets, DRM keys or pre-modified binaries.
7. Add title-specific anti-cheat workarounds or claim a protected title is "supported" without vendor confirmation.
8. Remove license notices or statically link LGPL code into proprietary Vultra binaries.
9. Set system-wide `DXVK_*`/`VKD3D_*` variables or leave translation DLLs behind after failure.

### 7.2 Safe mode

Safe mode is the default with no verified profile, after a translation crash, for `AntiCheat` (always native), for `DRM` by default, or for `Unknown` without opt-in. It launches the game with original DLLs, working directory and environment; stages/copies/injects/hooks nothing; writes nothing to the game directory or registry; verifies existing files without modifying them; keeps translation off until the user reviews the failure and explicitly re-enables it where policy allows; and offers repair/rollback. It must be selectable in the launcher and via CLI, and be the fallback for any `activate` failure other than a clean `ProtectedTitle` refusal.

### 7.3 Protected-title policy and disclosure

`AntiCheat`: refuse translation, run native, explain why, no "ignore" button for online titles. `DRM`: refuse by default; research only on an offline, explicitly authorized test title without circumvention. `Unknown`: require explicit offline/single-player confirmation and default to native when any multiplayer/launcher/anti-cheat signal exists. `Unprotected`: allow Phase 3 translation after probe and consent.

Before activation, disclose backend/version and upstream support status ("unsupported/experimental"), files and hashes to be copied, child-process environment changes, known limitations for this title/GPU/driver, protection status and native fallback, LGPL notices/source links, and one-click rollback. Never mark a title "supported" until it passes the acceptance gate.

## 8. Open questions

1. Does VKD3D-Proton's `d3d12.dll` honor a game's Agility SDK `D3D12SDKVersion`/`D3D12SDKPath`, or always load its own `d3d12core.dll`?
2. Which Windows driver versions satisfy DXVK 3.x (Vulkan 1.4 + maintenance5/6) and VKD3D-Proton 3.2 (descriptor indexing/robustness2), and is VKD3D's descriptor-heap default safe on AMD/Intel Windows after DXVK disabled `VK_EXT_descriptor_heap` there?
3. How correct is HDR10 metadata/color-space handling per Windows driver, with and without FSE, and do Windows 10/11 differ enough to need separate profiles?
4. Which DXGI 1.6+ features (flip model, DComp, MPO, output enumeration, frame stats) do target games use, and which are missing in DXVK 3.2?
5. Can a D3D12 game that also loads D3D11 work with VKD3D-Proton + DXVK DXGI + DXVK D3D11, or does mixed-API interop fail?
6. How should Vultra detect anti-cheat/DRM without false positives, and is there public reproducible evidence of DRM/anti-tamper compatibility with translated DLLs? (Assume no; default `Unknown` to native.)
7. Lowest-overhead instrumentation transport on Windows (shared-memory ring, ETW, named pipe, in-process C ABI), and how do we correlate D3D11 implicit barriers with Vulkan barriers without double-counting in VGIR?
8. Can Vultra's future multi-GPU scheduler virtualize one `VkDevice`, or must it fork DXVK/VKD3D-Proton? What is the 32-bit instrumentation cost?
9. Which overlays still work after D3D11/D3D12 replacement, and can Vultra detect incompatible ones pre-launch?
10. Does Vultra's instrumentation fork of VKD3D-Proton create LGPL obligations for the adapter DLL? (Legal review.)
11. Ship translation DLLs or require the user to supply them? ADR-009 currently keeps third-party binaries out; Phase 3 needs a decision.

## 9. Native Windows probe evidence (2026-12-06)

These are Vultra's own probes, not third-party results. They validate runtime
availability and a pass-through proxy mechanism; they do not validate DXVK,
VKD3D-Proton, shader translation or game compatibility.

- T-047 `--translation-probe`: `d3d11.dll`, `dxgi.dll`, `d3d12.dll` and
  `opengl32.dll` are available (file version 6.2.26100.9818 on this machine);
  the probed creation entry points resolve. No device is created.
- T-048 `--translation-passthrough`: an original `vultra_d3d11_proxy.dll` is
  staged as `d3d11.dll` in a temporary directory and loaded explicitly. Direct
  and proxied `D3D11CreateDevice` both create a hardware device at feature level
  11_1; the export addresses differ; the proxy reports System32 as its target.
- T-050 `--translation-present`: the same proxy path creates a 256x256 D3D11
  swapchain, clears the backbuffer, reads it back and presents once. Direct and
  proxied readback checksums match exactly. The proxy uses thread-safe
  `InitOnce` loading, exclusive staging with checked cleanup and a static CRT;
  T-049/T-055 accepted it as experimental with Low residuals.
- Not yet validated: DXGI proxy/interception, shader extraction, D3D11 command
  instrumentation, DXVK/VKD3D-Proton on native Windows, swapchain hooks,
  per-game activation, anti-cheat behavior. No game has been run through
  Vultra.
- The proxy is a Vultra original and is not a third-party translation layer;
  shipping DXVK/VKD3D-Proton still requires the licensing ADR and a `LICENSES.md`
  update.

## References

All URLs accessed 2026-12-06.

1. [R1] DXVK README (D3D8/9/10/11, DLL dependencies, DXVK Native, anti-cheat warning). https://github.com/doitsujin/dxvk#readme
2. [R2] DXVK wiki, "Windows" (unsupported status, DLL loading, fullscreen, overlays, drivers). https://github.com/doitsujin/dxvk/wiki/Windows
3. [R3] DXVK wiki, "Feature support" (feature levels, predication, video, shared resources). https://github.com/doitsujin/dxvk/wiki/Feature-support
4. [R4] DXVK 3.2 release notes (2026-11-26; present timing, AMD Windows descriptor heap). https://github.com/doitsujin/dxvk/releases/tag/v3.2
5. [R5] DXVK 3.1 release notes (DXGI present parameters). https://github.com/doitsujin/dxvk/releases/tag/v3.1
6. [R6] DXVK `dxvk.conf` (HDR, DComp, `allowFse`, frame latency). https://github.com/doitsujin/dxvk/blob/master/dxvk.conf
7. [R7] DXVK LICENSE (zlib/libpng). https://github.com/doitsujin/dxvk/blob/master/LICENSE
8. [R8] DXVK D3D11 source (`d3d11_context.cpp`, `d3d11_device.cpp`). https://github.com/doitsujin/dxvk/tree/master/src/d3d11
9. [R9] DXVK DXGI source (`dxgi_swapchain.cpp`). https://github.com/doitsujin/dxvk/tree/master/src/dxgi
10. [R10] VKD3D-Proton README (Win32 DLLs, Windows testing caveat, DXGI dependency, driver/build requirements). https://github.com/HansKristian-Work/vkd3d-proton#readme
11. [R11] VKD3D-Proton CHANGELOG (3.2 descriptor heap default). https://github.com/HansKristian-Work/vkd3d-proton/blob/master/CHANGELOG.md
12. [R12] VKD3D-Proton COPYING (LGPL-2.1-or-later). https://github.com/HansKristian-Work/vkd3d-proton/blob/master/COPYING
13. [R13] VKD3D-Proton source (`command*.c`, `device.c`, `swapchain.c`). https://github.com/HansKristian-Work/vkd3d-proton/tree/master/libs/vkd3d
14. [R14] D8VK README (merged into DXVK). https://github.com/AlpyneDreams/d8vk
15. [R15] Wine README (Windows programs on Unix-like systems). https://github.com/wine-mirror/wine/blob/master/README.md
16. [R16] Wine LICENSE (LGPL-2.1-or-later). https://github.com/wine-mirror/wine/blob/master/LICENSE
17. [R17] Wine `dlls/wined3d` source (Wine headers, registry, `WINE_D3D_CONFIG`). https://github.com/wine-mirror/wine/tree/master/dlls/wined3d
18. [R18] wined3d4win build scripts (third-party Wine cross-build). https://github.com/adolfintel/wined3d4win
19. [R19] Mesa documentation, "Zink" (OpenGL-on-Vulkan Gallium driver). https://docs.mesa3d.org/drivers/zink.html
20. [R20] Mesa license/copyright information (MIT core; per-file licenses). https://gitlab.freedesktop.org/mesa/mesa/-/raw/main/docs/license.rst
21. [R21] pal1000/mesa-dist-win README (Windows Zink packaging, `GALLIUM_DRIVER=zink`). https://github.com/pal1000/mesa-dist-win
22. [R22] pal1000/mesa-dist-win issue #242 (Zink on Intel Arc; blank window, performance). https://github.com/pal1000/mesa-dist-win/issues/242
23. [R23] Microsoft Learn, "Dynamic-Link Library Search Order". https://learn.microsoft.com/en-us/windows/win32/dlls/dynamic-link-library-search-order
24. [R24] Microsoft Learn, "Dynamic-Link Library Redirection" (`DevOverride`, private DLLs). https://learn.microsoft.com/en-us/windows/win32/dlls/dynamic-link-library-redirection
25. [R25] Microsoft Learn, `CreateRemoteThread`. https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-createremotethread
26. [R26] Microsoft Learn, "Dynamic-Link Library Security" (binary planting, search-path risk). https://learn.microsoft.com/en-us/windows/win32/dlls/dynamic-link-library-security
27. [R27] Microsoft Learn, "Dynamic-Link Library Best Practices" (`DllMain`, loader lock). https://learn.microsoft.com/en-us/windows/win32/dlls/dynamic-link-library-best-practices
28. [R28] GNU LGPL 2.1, sections 5-6 (linking, notices, source/relink/offer). https://www.gnu.org/licenses/old-licenses/lgpl-2.1.html
29. [R29] DXVK issue #5672, Rocket League/EAC "Untrusted System File" (user report). https://github.com/doitsujin/dxvk/issues/5672
30. [R30] DXVK issue #5316, GameGuard "Hack attempt found" (user report). https://github.com/doitsujin/dxvk/issues/5316
31. [R31] DXVK PR #5968, EA anti-cheat Authenticode workaround (compiler flags, not a bypass). https://github.com/doitsujin/dxvk/pull/5968
32. [R32] VKD3D-Proton issue #1390, Forspoken/Agility SDK libraries (user report). https://github.com/HansKristian-Work/vkd3d-proton/issues/1390
33. [R33] DXVK issue #3903, Windows `VK_ERROR_NATIVE_WINDOW_IN_USE_KHR` (user report). https://github.com/doitsujin/dxvk/issues/3903
34. [R34] DXVK issue #5314, mixed Flip/Blt presenter flicker (user report). https://github.com/doitsujin/dxvk/issues/5314
35. [R35] DXVK issue #5660, HDR over-exposure (user report). https://github.com/doitsujin/dxvk/issues/5660
36. [R36] Microsoft DirectX Developer Blog, "Getting Started with the Agility SDK". https://devblogs.microsoft.com/directx/gettingstarted-dx12agility
37. [R37] Vulkan Loader, "Layer Interface to the Loader" (layer discovery and interception). https://github.com/KhronosGroup/Vulkan-Loader/blob/main/docs/LoaderLayerInterface.md
38. [R38] DXVK 3.1.1 release notes (`DXGI_SCALING_NONE`, `SetBackgroundColor`). https://github.com/doitsujin/dxvk/releases/tag/v3.1.1
39. [R39] DXVK 2.7 release notes (`VK_KHR_maintenance5`, AMD Windows support deprioritized). https://github.com/doitsujin/dxvk/releases/tag/v2.7
40. [R40] DXVK wiki, "Driver support" (Vulkan 1.4 and required extensions). https://github.com/doitsujin/dxvk/wiki/Driver-support

---

*Prepared by Agent 3 (Graphics Translation). Initial feasibility/design research; native Windows probe evidence was added after T-047/T-048/T-050. Translation, shader extraction and game compatibility remain unimplemented.*
