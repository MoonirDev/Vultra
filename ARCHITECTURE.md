# Vultra — System Architecture

## Overview

Vultra is a Windows-first, vendor-independent graphics runtime and game launcher.
It is organized as a set of modules with explicit interfaces so that each can be
improved or replaced independently.

```
+---------------------------------------------------------------+
|                       Vultra Launcher (Win32/D2D)             |
|  Dashboard | Benchmark | Game library | Settings | About      |
+-----------------------------+---------------------------------+
                              | process boundary (child process)
+-----------------------------v---------------------------------+
|                     vultra_bench (CLI harness)                |
|   benchmark engine: compute + render workloads, JSON reports  |
+-----------------------------+---------------------------------+
                              |
+-----------------------------v---------------------------------+
|  Vultra Core: logging, config, JSON, GPU enumeration, Vulkan  |
|  dynamic loader, capability model, telemetry, cache paths     |
+------+----------------------+----------------------+-----------+
       |                      |                      |
+------v------+       +-------v-------+      +-------v--------+
| Vultra      |       | Vultra        |      | Vultra         |
| Fusion      |       | Scheduler     |      | Bridge         |
| (devices,   |       | (weights,     |      | (transfers,    |
|  modes)     |       |  partitions)  |      |  validation)   |
+-------------+       +---------------+      +----------------+
```

## Modules (current and planned)

| Module | Status | Responsibility |
|---|---|---|
| Vultra Core | Implemented (MVP) | Vulkan bootstrap, GPU enumeration, capabilities, logging, JSON, config |
| Vultra Benchmark | Implemented (MVP) | Deterministic compute + render benchmarks, single vs multi-GPU, correctness validation |
| Vultra Fusion | Implemented (MVP) | Independent logical devices, weighted row-tile distribution |
| Vultra Scheduler | Implemented (MVP) | Measurement-based weights, partition planning, deterministic selection |
| Vultra Launcher | Implemented (MVP) | Native UI: dashboard/GPU view, benchmark runner, manual game library, settings, about |
| Vultra Bridge | Experimental probe | Same-device external-memory import, host-staged and shared-host-memory baselines, D3D12 cross-adapter probe, CUDA peer-VRAM capability probe, capability query; no production P2P path |
| Vultra Compiler | Planned | SPIR-V ingestion/optimization, pipeline cache |
| Vultra Inspector | Planned | VGIR, dependency graph, render analysis |
| Vultra Translate | Research | DXVK/VKD3D-Proton integration strategy |
| Vultra Adaptive | Planned | Online tuning with hysteresis |
| Vultra Cache | Partial | Per-user benchmark/log directory layout only |
| Vultra Compatibility | Partial | Per-game profile schema; no compatibility database yet |
| Vultra Overlay | Planned | Performance overlay (no protected-game injection) |
| Vultra SDK | Planned | Versioned addon API |

The current implementation is an early milestone; "Planned" modules have no
runtime code yet. The launcher exposes five pages and does not show fake pages
for unfinished modules; it is labeled EXPERIMENTAL and states that only the
benchmark/validation path exists.

## Core design decisions

### Dynamic Vulkan loading
Vultra never links `vulkan-1.lib` directly. `vultra::vk::Loader` resolves the
loader at runtime (`LoadLibraryW` / `vkGetInstanceProcAddr`) and loads only the
entry points used by the application. This:
- keeps the binaries runnable on systems without a system-wide loader,
- allows explicit loader/ICD diagnostics,
- prepares a Linux port (dlopen path is isolated in `src/vulkan`).

On this development machine the system Vulkan loader is not registered. The
runtime therefore supports:
1. `VULTRA_VULKAN_LOADER` (explicit loader path),
2. the system loader search path,
3. the NVIDIA driver package's `vulkan-1-x64.dll` in the DriverStore.
ICD selection can be overridden with `VK_DRIVER_FILES` or `VK_ICD_FILENAMES`.

This is an environment bootstrap, not a general requirement. It is logged and
listed in KNOWN_ISSUES.md. No NVIDIA binaries are redistributed.

### GPU model
`vultra::gpu::GpuInfo` captures Vulkan properties (vendor, device, type, API,
driver), memory heaps/budgets, queue families, timestamp validity, device group
membership, and optional PCI bus information. No optimization is hardcoded to a
GPU model; scheduling uses measured throughput.

### Independent logical devices
Vultra Fusion creates one `VkDevice` per physical GPU by default. Vulkan device
groups are enumerated and reported, but are not assumed: mixed-vendor and
differing-architecture systems cannot form a device group. The MVP validates
that the two GPUs are in separate device groups and executes on independent
devices.

Each `vk::Device` creates a graphics queue and command pool. When the GPU exposes
a distinct compute family with timestamp support, it also creates a compute queue
and command pool; compute benchmarks allocate and submit there and use that
family's timestamp bits. The GPU selector prefers a dedicated compute-only
family; if the split family lacks timestamps, compute falls back to the graphics
queue. On this machine NVIDIA uses compute family 2 and the AMD iGPU family 1,
so the split path is hardware-exercised.

### Benchmark architecture
Each benchmark run is a deterministic, self-validating pipeline:
1. Enumerate devices and select participating GPUs.
2. Compile/load embedded SPIR-V shaders.
3. Run a short calibration workload per GPU to estimate relative throughput.
4. Plan a weighted horizontal row partition (min tile height enforced).
5. Render/compute the same deterministic image on one GPU (reference) and
   distributed across GPUs.
6. Compare outputs byte-exactly (compute) or pixel-exactly (render, zero
   mismatched pixels), and fail on any difference.
7. Report per-GPU times, wall times, transfer/compose time, checksums, speedup,
   workload identity and whether distributed validation actually ran.

Timing semantics are deliberately split: GPU busy time comes from per-device
timestamps; transfer time is the slowest per-GPU readback (the critical path);
wall time includes recording, submission, execution, readback and CPU
composition. A validated run means output correctness only. A speedup below
1.0x is displayed in red rather than being hidden.

Frame data is integer-based so results are reproducible across GPU generations.
Benchmark reports are JSON and are stored under `%LOCALAPPDATA%\Vultra\benchmarks`.

### Report contract (schema 2)
Reports record a configure-time build ID (timestamp + git commit), the full
workload identity, `multi_gpu_requested`, per-result `distributed_validated`,
and per-GPU `usable` / `selected` / `participated` state. A result is only green
when it actually executed and, for a requested distributed run, when the
distributed path validated. Schema-1 reports are treated as legacy and shown as
`unverified`, never as a suite-level validation success.

### Vultra Bridge capability probe
`vultra_bench --bridge-capabilities` performs a read-only physical-device query
for Win32 external buffer/semaphore support. It records feature bits and
compatible handle types but does not export/import handles or measure a
transfer. The probe is a prerequisite for T-010, not a substitute for it.

`vultra_bench --bridge-transfer --bridge-same-device` exports a Win32 NT handle
for a 4 MiB buffer, imports it on a second logical device from the same physical
GPU, reuses the source allocation size/memory type, verifies the bytes, and
measures the external path against a CPU-staged baseline. `OPAQUE_WIN32` is
same-physical-device only; cross-device import is not attempted. If export or
import fails, the report records the failure and the CPU baseline result; the
CLI exits successfully only when the external path or the fallback validates.

`vultra_bench --bridge-host` implements the host-staged fallback: a 4 MiB
source buffer is copied to host-visible staging, copied through host memory,
uploaded to a destination GPU buffer, and verified byte-for-byte. It creates two
independent logical devices (one per physical GPU) and records readback, host
copy, upload and total medians plus effective MiB/s. One warm-up transfer is
excluded; measured GPU copies are synchronous (submit + device idle), so the
result includes submit/wait latency.

`vultra_bench --bridge-host-memory` implements the shared-host-memory path using
`VK_EXT_external_memory_host`. It allocates one aligned host block, creates
`HOST_ALLOCATION` external buffers on both physical devices, imports the same
allocation into both, and measures source GPU -> shared host memory ->
destination GPU. The shared host bytes and destination buffer are verified
byte-for-byte. This removes the CPU copy from the measured path but still
traverses host memory over PCIe; it is not peer-to-peer.

`vultra_bench --bridge-peer-d3d12` is a D3D12-only feasibility probe for
cross-adapter shared resources. It creates a row-major `Texture2D` with
`D3D12_HEAP_FLAG_SHARED_CROSS_ADAPTER`, shares it with `CreateSharedHandle`,
opens it on the destination adapter, and copies source buffer -> shared texture
-> destination buffer. Cross-adapter resources are documented as
system-memory-backed, not peer VRAM. The probe is not a Vulkan transfer path.

`vultra_bench --bridge-d3d11-texture` validates same-adapter D3D11/Vulkan
Texture2D interop. D3D11 creates a `Texture2D` with `SHARED_NTHANDLE` and a
keyed mutex; Vulkan imports the NT handle with
`VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT`, a dedicated allocation and
a handle-properties query, clears the image under `VK_KHR_win32_keyed_mutex`,
and D3D11 reads the same allocation back through staging. The keyed-mutex
extension is an explicit device opt-in; the probe poisons the allocation with a
magenta D3D11 clear before the Vulkan clear and verifies those bytes through a
D3D11 staging readback, requests the D3D11 debug layer only when the Vulkan
instance reports validation enabled (normally `--validation`) with a
normal-device fallback, and keeps the final image in `TRANSFER_DST_OPTIMAL`
because D3D11 does not consume Vulkan layouts. The probe is a prerequisite for
removing CPU readback from the live renderer (T-103), not a cross-GPU fabric or
a presentation path.

`vultra_bench --bridge-peer-vram` is a CUDA driver-API feasibility probe. It
matches CUDA devices to Vulkan UUIDs, queries `cuDeviceCanAccessPeer` in both
directions, and runs a `cuMemcpyPeer` exact-readback transfer when peer access
is available. On this machine CUDA reports no peer access and the GPUs are on a
PHB topology without NVLink, so the probe returns an evidence-rich unsupported
result. T-045 evaluated CUDA peer VRAM and found no peer access on this
hardware; true peer VRAM requires a different configuration.

### Translation capability and pass-through

`vultra_bench --translation-probe` is a read-only capability check. It loads the
system D3D11, DXGI, D3D12 and OpenGL DLLs by absolute System32 path with
`LOAD_LIBRARY_SEARCH_SYSTEM32`, reads their string and fixed file versions, and
resolves creation entry points. It does not hook, inject, replace a DLL, create
a device or require Vulkan. The report is evidence of runtime availability, not
of translation support.

`vultra_bench --translation-passthrough` exercises the opt-in proxy mechanism.
It builds `vultra_d3d11_proxy.dll` (statically linked to the CRT), stages it
through the shared `StagedProxy` helper into a uniquely named, exclusively
created temporary directory under the name `d3d11.dll`, and loads it explicitly
with `LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32`. The
helper rejects reparse points and checks `FreeLibrary`, `DeleteFileW` and
`RemoveDirectoryW` on cleanup; the probe reports `cleanup_ok`/`cleanup_error`.
The proxy uses `InitOnceExecuteOnce` to load `System32\d3d11.dll` once by
absolute path and forwards device-creation calls; it contains no graphics
implementation. The probe compares direct and proxy device creation (HRESULT,
requested driver type, feature level, device/context creation), checks that the
two export addresses differ, and checks the actual loaded System32 path.
System32 is never modified, no process is injected, and no game is involved.

`vultra_bench --translation-adapters` creates a DXGI factory and enumerates
adapters with description, vendor/device/subsystem IDs, revision, LUID,
dedicated/shared memory and software/remote flags. It creates no D3D device,
swapchain or rendering context. On this machine it reports the two NVIDIA GPUs,
the AMD integrated GPU and the Microsoft Basic Render Driver.

`vultra_bench --translation-features` is the opt-in feature-level probe. It
loads System32 `d3d11.dll`, `d3d12.dll` and `opengl32.dll`, deliberately creates
a D3D11 device (hardware, WARP fallback), a D3D12 device and an OpenGL context,
and reports the chosen D3D11 feature level, the D3D12 maximum feature level and
the OpenGL version/renderer/vendor. It releases every device/context and checks
module/window cleanup. It does not create a swapchain, render a frame, hook or
touch a game process. On this machine it reports D3D11 11_1, D3D12 12_2 and
OpenGL 4.6.0 on the RTX 5060.

`vultra_bench --translation-sample` extends the pass-through probe to a real
draw: HLSL is compiled at runtime with `D3DCompile`, a vertex/pixel pipeline is
created, a fullscreen triangle is drawn, the backbuffer is read back and
verified, and one frame is presented. It runs through System32 and the staged
proxy and requires matching checksums. It is still pass-through, not
translation; no game shader or game swapchain is intercepted. The separate
T-065 probe wraps only the swapchain created by the D3D11 entry point.

`vultra_bench --translation-swapchain` validates swapchain interception. The
staged proxy wraps the `IDXGISwapChain` returned by
`D3D11CreateDeviceAndSwapChain`; the wrapper implements `IDXGISwapChain` and
`IDXGISwapChain1`, forwards every method, and counts `Present`, `Present1` and
`ResizeBuffers` calls in atomic counters exposed through a fixed-layout
struct. The probe creates the same window/device/swapchain through
System32 and the proxy, presents three frames, resizes to 320x240, presents two
more, reads back the first and resized frames within one UNORM step, and
requires five presents, one resize, matching checksums and exact counters. It
is partial: the wrapper implements `IDXGISwapChain` and `IDXGISwapChain1`, so
`Present` and `Present1` are counted. `QueryInterface` forwards newer
interfaces (`IDXGISwapChain2`/3/4) to the real object, so all methods through
them — `ResizeBuffers`, `GetLastPresentCount`, etc. — bypass the counters and
have a different COM identity. The D3D11 proxy does not intercept swapchains
created through `dxgi.dll` factories; the separate T-069 DXGI proxy does.

`vultra_bench --translation-dxgi-factory` validates DXGI factory interception.
A staged `dxgi.dll` proxy forwards `CreateDXGIFactory`/1/2 to System32 and
wraps the returned `IDXGIFactory`/1/2. `CreateSwapChainForHwnd` returns a
wrapped swapchain, so `Present1` and `ResizeBuffers` are counted by the DXGI
proxy's own counters. The probe creates a D3D11 device without a swapchain,
obtains the factory through the proxy, presents five frames across one resize
and validates first/resized frames by readback. `IDXGIFactory3`+ bypass the
wrapper and the proxy is never installed system-wide.

`vultra_bench --translation-app-capture` validates the proxies against a
separate process. `vultra_d3d11_app.exe` is a standalone D3D11 app with no
Vultra code; the harness copies it alone and with the staged proxies named
`d3d11.dll`/`dxgi.dll`, runs both copies, and reads the proxy's per-Present1
capture file. The proxy copies the current backbuffer to a staging texture and
records its checksum when `VULTRA_PROXY_CAPTURE` is set. The harness requires
five 256x256 BGRA frames with the expected checksum and clean exits. This is a
synthetic app, not a game.

`vultra_bench --translation-game-capture` stages the two proxies beside a real
game executable, launches the game with caller arguments, waits for the proxy
capture file to accumulate frames, terminates the game and removes the
proxies. It validates frame count, consistent extent/format, distinct
checksums and capture errors; it does not compare against a reference image or
claim compatibility. R.E.P.O. was captured at 1280x720 with 39 distinct frames
using `-force-d3d11`. The game binary is unmodified; no DRM/anti-cheat bypass
is attempted. The child runs in a kill-on-close Job Object, is force-terminated
after capture (unsaved progress can be lost), and stale proxies from an
interrupted run are removed on the next run only when they byte-match the
current proxy binaries.

`vultra_bench --translation-shader` captures the standalone app's shaders at the
`D3DCompile` boundary using a staged `d3dcompiler_47.dll` proxy. The captured
HLSL source is compiled to SPIR-V with `dxc`, checked with required
`spirv-val` (Vulkan 1.0 target), and rendered offscreen through a Vulkan
graphics pipeline (optional validation layers); the Vulkan RGBA readback is
compared channel-wise to the raw D3D11 BGRA reference frame captured by the
proxy. The archived scene matches exactly. It is a prototype for one VS/PS
pair and one offscreen scene, not a game shader translation or an in-process
replacement render path. `--translation-render-present` runs the same chain and
then passes the translated RGBA frame to `present::PresentFrame`, which
swizzles it to the swapchain format, presents it through a visible Win32 window
titled "Vultra translated frame", and compares the swapchain readback to the
composed frame. When the swapchain is `B8G8R8A8_UNORM`, the readback checksum
also equals the D3D11 reference checksum; this is reported by
`present_reference_checksum_match` and is not assumed for RGBA swapchains.
Presentation is opt-in. `--translation-shader` opens no presenter window, but
the standalone app it captures still creates and shows its own D3D11 window, so
it is not fully headless. Probe windows prefer the largest non-primary display:
the presenter starts centered there, the standalone app is launched with
secondary-display coordinates, and a normal top-level game window is moved into
that monitor's work area after launch. Games that render through hidden or owned
windows cannot be visibly placed; reports record the resulting rectangle and
whether placement was confirmed.

`vultra_bench --translation-game-shaders` stages the same `d3d11.dll` proxy but
wraps the game's base `ID3D11Device` from `D3D11CreateDevice*`. When
`VULTRA_DXBC_CAPTURE_DIR` is set, successful `CreateVertexShader`,
`CreatePixelShader`, geometry/hull/domain/compute creations write their bytecode
and a manifest into that directory, then forward the original call unchanged.
The harness validates every manifest entry against the actual file size and
recomputed FNV-1a hash, reports call-summed and unique bytes, distinct hashes,
inventory checksum and completeness, removes the directory and the proxies, and
sweeps same-directory processes created by the run. Shader mode succeeds on a
complete inventory even when `frame_capture_ok` is false (static loading screen
or no wrapped presentation). This is extraction only: the game's DXBC is not
decompiled, translated, compiled to SPIR-V or executed through Vulkan. The
wrapper implements the base interface, so a game that queries `ID3D11Device1`+
and uses that pointer bypasses it; `IDXGISwapChain::GetDevice` and the real
immediate context's `GetDevice` also return the real device.

`vultra_bench --translation-game-shader` loads captured game DXBC shaders into
the D3D11 reference app. With both VS and PS supplied, it uses POSITION/COLOR
vertices, identity CB0/CB1 matrices and the captured shaders unchanged. Vultra
renders the same triangle on Vulkan using `shaders/game_matrix.vert` and
`game_passthrough.frag`, a 400-byte identity matrix UBO, reads back RGBA and
compares channel-wise to the D3D11 BGRA reference. The archived pair is
20 Minutes Till Dawn `shader_2_vs.dxbc` (636 bytes) + `shader_3_ps.dxbc`
(244 bytes); the comparison is exact. A halved-triangle VS control changes the
reference, proving the supplied VS is used. The captured DXBC is supplied
externally, never embedded. This validates one game VS/PS pair with
harness-controlled matrices/draw, not arbitrary input layouts, resources,
pipeline state or a game draw.

With `VULTRA_DRAW_CAPTURE` set, the staged proxy patches the four main draw
entry points, the indirect/auto draw entry points, and logs bound shader
hashes, input layout, vertex/index buffer pointers, stride, format, topology and
viewport. The D3D11 runtime/overlay restores the draw vtable slots after
installation; the proxy re-patches them at `VSSetShader`,
`IASetVertexBuffers` and `OMSetRenderTargets`, which is required for 20MTD's
menu draws to reach the hooks. The log is metadata-only.

With `VULTRA_DRAW_FULL_DIR`/`VULTRA_DRAW_FULL_INDEX`, the proxy captures one
draw's VB/IB contents, input layout, VS CB0-2, SRV0 texture/sampler,
blend/raster state and RTV before/after. `vultra_bench --translation-draw-replay`
loads that directory, starts Vulkan from the captured RTV-before, runs the
hand-written translation, and compares the result with the captured RTV-after.
The accepted 20MTD menu draw matches exactly; a magenta pixel-shader control
mismatches every pixel. The replay path itself is offline and does not modify
D3D11. The same capture path records every capturable PS SRV in
`texture_slots.txt` (slot, format, extent, mips, SRV range, file/chain) and the
stencil comparison/pass/fail/depth-fail state in `manifest.txt`; the
`--translation-atlas-replay` path consumes two captured SRVs (A8 atlas + RGBA8
texture), four VS CBs and a D32_FLOAT_S8X24 depth target, repacked to a tight
4-byte depth plane before upload, and a gate requires an exact, non-empty RTV
with zero validation errors. Research-only capture filters select
a draw by stencil state, minimum SRV count, shader hash pair, match skip or a
trigger file; they read D3D state and never alter it. The capture now records
VS/PS constant-buffer slots 0-7 and supports minimum-VS/PS-CB selectors; the
ATLYSS character-preview replay consumes six VS CBs, three PS CBs, two vertex
streams, a 4x4 texture and a D16 depth target, with the stride-0 constant-color
stream expanded per vertex for Vulkan. A separate replacement mode
(`VULTRA_DRAW_REPLACE_DIR`/`VULTRA_DRAW_REPLACE_INDEX`) verifies the draw's
index arguments, VS/PS hashes and a single full-target mip-0/slice-0 RTV
(requires `VULTRA_DXBC_CAPTURE_DIR`), uploads the validated `rtv_after.bin` and
skips that immediate draw; on failure the real draw runs. The normal Present
comparison is non-diagnostic because the game's own fade is identical; a
deliberately wrong magenta upload and a distinct-image (cyan top/magenta bottom)
normal-file probe prove the upload reaches the Present. This is
precomputed-output substitution, not live in-game Vulkan, D3D11 state
translation or GPU interop. Six VS constant buffers are covered for one ATLYSS
preview (T-117); non-trivial stencil comparisons/ops, multiple render targets,
additional PS CBs, multiple indirect argument records, non-full-target scissors,
multi-frame replacement and a Vultra-presented game frame are future work
(T-094/T-098).

With `VULTRA_LIVE_RENDER=1`, the proxy loads `vultra_live_render.dll` from
`VULTRA_LIVE_RENDERER` and calls `VultraLiveRender` inside the game process. The
path must be absolute and name `vultra_live_render.dll`; this filename allowlist
is a developer opt-in, not a signature check. The module is loaded once and
retained for the process lifetime because the helper may own Vulkan state and
callbacks after the first render; initialization failure is sticky. The `ready`
flag is set only after ABI/export validation, so a rejected helper is never
called later through a partially resolved table. The
out-of-game harness may unload its own copy because it owns the call lifecycle.
The helper creates a Vulkan instance/device, renders the captured snapshot (VB/IB/
UBOs/texture/RTV-before from the capture directory) live with the same SPIR-V as
the offline replay, and returns pixels through a caller-owned buffer. It does
not read the game's current bound draw state; this is live Vulkan rendering of a
captured snapshot, not live D3D11 state translation. The proxy uploads them via
a D3D11 staging texture and skips the draw.
The normal live checksum matches the offline Vulkan result; a magenta-texture
live control changes the next Present. This is live Vulkan, but CPU readback +
staging upload, not shared-texture/GPU interop. It creates a Vulkan device and
blocks the render thread, so it is a one-draw diagnostic path, not a frame-loop
design; the automated live-shared harness records the helper call at about
161.1 ms on the RTX 5060 (T-102). Shared Vulkan replay resources are released
through one cleanup path on every post-allocation failure. A same-adapter
shared D3D11/Vulkan texture path is validated (T-101),
and `VULTRA_LIVE_RENDER_SHARED=1` now uses it for the live upload: the proxy
creates a keyed-mutex shared texture, helper ABI 3 (GPU checksum; ABI 2 CPU
readback fallback) imports it and renders into it, and the proxy GPU-copies it
to the game RTV. ABI 3 copies the internal image to a device-local buffer, runs
`shaders/image_checksum.comp` over four 32-bit sums, and reads back only 16
bytes; the proxy computes the same reduction over `rtv_after.bin`. A copy that
was issued but not confirmed is a safe skip (`replace-shared-unverified`). The
ABI-2 fallback still reads the full frame back; the 16-byte ABI-3 gate readback
and captured-resource host uploads mean the path is not literal zero-readback
(T-107).

`vultra_bench --translation-present` extends the probe to a windowed path. It
creates a 256x256 `WS_OVERLAPPEDWINDOW`, a D3D11 swapchain
(`DXGI_FORMAT_B8G8R8A8_UNORM`, discard model), clears the backbuffer to a known
color, copies it to a staging texture, reads it back, verifies the pixels within
one UNORM step, and presents once. `Present` must return `S_OK`; a
`DXGI_STATUS_OCCLUDED` status does not satisfy the "presented once" claim. It
runs the same sequence through System32 and the staged proxy, compares the
readback checksums, and records create/readback/present HRESULTs plus cleanup
status. The probe briefly shows a fixed-size window and requires an interactive
desktop; it is still pass-through, not translation.

### Frame-range capture and sequence replay

The frame-range tools are validation instrumentation, not a general frame graph.
They are opt-in through the staged D3D11/DXGI proxies; games run unmodified and
no injection or system modification is used.

- `VULTRA_DRAW_FULL_DIR` + `VULTRA_DRAW_FULL_RANGE=start-end` capture each draw
  in the inclusive range into `draw_<ordinal>` with `manifest.txt`,
  `rtv_before.bin` and `rtv_after.bin`; `frame.txt` lists the range and ordered
  directories.
- `VULTRA_FRAME_EVENTS` (or `<dir>\frame_events.txt`) records clears, copies,
  resolves and stable RTV/resource IDs with `at_draw` semantics. IDs are
  assigned on first sight and reused for the process lifetime.
- `ValidateCapturedFrame` parses manifests and checks that draws on the same
  target chain. Targets are grouped by stable `rtv_resource_id` when present and
  by format/extent/samples otherwise; `valid` means the per-group chains are
  consistent, not that the frame has a single replayable target.
- `vultra_bench --translation-frame-sequence` requires one target group and
  every consecutive draw chained. It replays each draw through the existing
  per-draw Vulkan path, writes the rendered pixels as the next draw's
  `rtv_before`, carries the rendered depth plane into the next draw's
  `depth_before`, applies matching between-draw clears, and compares the final
  image with the last `rtv_after`. With several `--gpus` indices, draws are
  assigned round-robin across the selected devices (each draw replays on its
  GPU; color/depth hand off through host memory). The optional
  `--draw-replay-external-backend --draw-replay-shader-dir` path translates
  captured DXBC from an inventory and replays generic draws with VS CB0-CB3,
  PS CB0, up to four captured texture slots, and a single-sample
  `D32_FLOAT_S8X24` depth attachment. The external binding convention is set 1,
  keyed by the D3D `cbN`/`sN`/`tN` register named in the translated SPIR-V:
  uniform buffer N, sampler 4+N, image 8+N. Missing or mismatched resource
  names, storage descriptors and unsupported block layouts fail closed. The VS
  input signature is verified against the supported semantic locations.
  `A8_UNORM` textures are expanded to RGBA8 and every sampler binding reuses
  captured sampler slot 0; stencil is accepted only as an `ALWAYS`/`KEEP`
  no-op. Specialized hand-written fixtures (depth-background, aperture, color)
  are still rejected in external mode.
- Event guards fail closed: malformed lines, unknown events, non-RGBA8/MSAA
  clears, missing IDs and copies/resolves that write the replayed resource are
  rejected. Read-only copies/resolves are left to the per-draw capture.
- `--frame-sequence-image` exports the final RGBA image as a dependency-free
  32-bit BMP; a failed final draw exports its own attempted image or none,
  never an earlier frame.

Limits are recorded in `KNOWN_ISSUES.md`: the pipeline is experimental, the
live captures are one title/adapter, pointer-keyed IDs can alias after release,
the event log is process-wide and unbounded, and the replay covers only the
supported per-draw shader paths. It is not full-frame replay or presentation.

### Distributed presentation

`vultra_bench --present-distributed` runs one distributed render and exposes the
composed host buffer through `BenchmarkOptions::composed_output`. It creates a
Win32 window, a `VkSurfaceKHR`, and a `VK_KHR_swapchain` device on the reference
GPU. The composed RGBA8 pixels are swizzled to the chosen swapchain format
(`B8G8R8A8_UNORM` or `R8G8B8A8_UNORM`), uploaded to a device-local image through
a staging buffer, blitted into an acquired swapchain image, optionally copied
back to a host buffer for an exact comparison, and presented once. The swapchain
uses FIFO or mailbox presentation and a fixed-size probe window. If the
distributed render does not validate, the CLI runs a single-GPU render, presents
that frame, and records `fallback_used=true`. The path is synchronous and
one-shot; it is not a continuous game presentation loop and has no frame pacing.

### Continuous presentation loop

`vultra_bench --present-loop` keeps the Win32 window, surface, device and
swapchain alive across frames. It starts from a validated distributed (or
single-GPU fallback) base frame, applies a deterministic moving-bar animation,
uploads the frame, blits it into an acquired swapchain image, optionally reads
it back for exact validation, and presents it. A steady-clock deadline enforces
the target FPS using a short spin-window sleep; the report separates work time
(upload/blit/readback/submit) from the paced period and reports actual FPS,
p95 paced time and p95 work time. The swapchain is recreated on explicit
intervals, on `VK_ERROR_OUT_OF_DATE_KHR`, on `VK_SUBOPTIMAL_KHR`, and when the
window client area changes; recreation reasons are counted separately.
Deterministic `--resize-at`/`--resize-back-at` diagnostics exercise resize
handling. Readback is skipped when the swapchain extent differs from the base
extent, so resized frames are reported as unvalidated. `--validation` controls
Vulkan API layers; readback validation is always attempted when supported. The
loop is still a synthetic probe, not a game presentation loop. Average work is
small; pacing, scheduling and occasional readback spikes dominate throughput.

### Process isolation
The launcher starts the benchmark harness as a child process with a timeout and
pipe capture. When job creation/configuration succeeds, the child is created
suspended; if attachment succeeds it is resumed under the kill-on-close job,
otherwise it is resumed without the job. If job creation/configuration fails,
the child is created unsuspended. The launcher records a warning in either
fallback case. A hung or crashed benchmark cannot take down the UI. Reports are
parsed after exit; exit codes other than 0 (success) or 3 (reported validation
failure) are displayed with an explicit "not trusted" warning.

## Directory layout

```
src/core      JSON, logging, config, paths, process helpers
src/vulkan    dynamic loader, instance, device, resources, shaders
src/benchmark compute/render workloads, validation, report writer
src/scheduler throughput estimation, weighted partition planning
src/translate opt-in D3D11 pass-through proxy and probe
src/launcher  Win32 + Direct2D launcher UI
src/cli       vultra_bench command-line harness
shaders       GLSL compute/render shaders (compiled to embedded SPIR-V)
tests         unit tests (ctest)
docs/research research database (citations)
```

## Key interfaces (C++)

- `vultra::vk::Loader` — loads loader, resolves instance/device functions.
- `vultra::vk::Instance` — owns `VkInstance`; `EnumerateGpus()`.
- `vultra::gpu::GpuInfo` — immutable capability snapshot.
- `vultra::gpu::Device` — owns `VkDevice`, queue, command pool; RAII.
- `vultra::bench::BenchmarkHarness` — `RunCompute(...)`, `RunRender(...)`.
- `vultra::sched::PartitionPlan` — weighted, validated row splits.
- `vultra::sched::EvaluateSchedule` — transfer-aware single/distributed cost
  estimate with target policies.
- `vultra::sched::UpdateAdaptiveSchedule` — confirmation/cooldown hysteresis.
- `vultra::launcher::DiscoverSteamLibrary` — Steam root/library VDF/ACF parsing
  and installed-game executable resolution.
- `vultra::launcher::ImportDiscoveredGames` — idempotent profile import.
- `vultra::json::Value` — minimal JSON DOM used for reports/config.
- `vultra::paths` / `vultra::config::ConfigStore` — per-user data directories,
  settings and game profiles.
- `vultra::launcher::BenchmarkClient` — child-process jobs, JSON parsing,
  detached polling; `Ui` renders a `ViewModel` snapshot.
- `vultra::translate::RunPassthroughProbe()` — stages the proxy DLL in a
  temporary directory, compares direct and forwarded D3D11 device creation, and
  returns a JSON-serializable result.
- `vultra::translate::RunCapturedInstancedReplay()` — replays synthetic
  `DrawInstanced`/`DrawIndexedInstanced`/`DrawIndexedInstancedIndirect`/
  `DrawInstancedIndirect` captures with a zero-based instance index and
  compares the RTV exactly.
- `vultra::translate::TranslateDxbcToSpirv()` / `vultra_dxbc_spirv` — checked
  external DXBC-to-SPIR-V backend wrapper; no translator is bundled and no
  backend is installed here, so the fallback is `unsupported-backend`.
- `vultra_d3d11_proxy.dll` — original proxy that forwards D3D11 device-creation
  exports to `System32\d3d11.dll`; never installed over the system DLL.
- `vultra_dxgi_proxy.dll` — original proxy that forwards DXGI factory-creation
  exports to `System32\dxgi.dll` and wraps factory-created swapchains; never
  installed over the system DLL.

## Threading and synchronization

- One thread drives Vulkan submission in the benchmark harness.
- Each GPU has its own command pool and fence. Work is submitted on all GPUs,
  then all fences are waited on (no inter-GPU dependencies in the MVP workload,
  which is embarrassingly parallel by construction).
- Readback uses host-visible staging buffers, preferring host-cached memory when
  the device exposes it, and one fence per device. The benchmark validates that
  every device finished before composition. GPU work on the two devices is
  independent by construction; there are no inter-GPU dependencies in the MVP.
- The launcher never blocks the UI thread: benchmark execution and process I/O
  occur on a worker thread; UI reads snapshots atomically.

## Failure handling

- If a GPU fails device creation, it is excluded and the run continues if at
  least one GPU remains. Reports record `usable`, `selected` and `participated`
  separately; the failure reason is logged but not serialized.
- If multi-GPU output differs at all, the run is marked failed; the report
  records the mismatch and the launcher advises reviewing it. Automatic runtime
  fallback is not implemented.
- If multi-GPU was requested but the distributed path could not run, the result
  is `distributed-skipped`, not `validated`; `all_valid()` is false and the CLI
  exits 3. A single-GPU run is valid only when explicitly requested.
- If no Vulkan device is found, the launcher shows explicit loader/ICD status
  text instead of pretending GPUs exist.
- If the distributed path validates but is slower end-to-end, the launcher
  reports that explicitly and points at the transfer time instead of calling the
  run a performance success.
