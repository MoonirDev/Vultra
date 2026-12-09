# Vultra

Vultra is an experimental, Windows-first Vulkan graphics runtime and launcher
for multi-GPU systems. It is not a finished product or a general game
compatibility layer. See `docs/GOAL_STATUS.md` for a section-by-section
Goal.md status. This repository is an early milestone: it can detect
multiple GPUs, distribute a deterministic Vulkan workload across them, validate
the result against single-GPU output, and show the measurements in a native
launcher.

**Status: EXPERIMENTAL.** Translation layers, game injection, continuous game
presentation and the production Vultra Bridge are **not implemented**. A
read-only Bridge capability probe, a read-only translation capability probe, a
same-device Win32 export/import probe, a host-staged benchmark, a
shared-host-memory benchmark, a D3D12 cross-adapter probe and a CUDA peer-VRAM
capability probe exist. `OPAQUE_WIN32` cannot be
imported across physical devices; host staging is the validated fallback and
shared host memory is an alternative direct shared-host path. Eight games
(R.E.P.O. and seven others) have been run through the opt-in capture probe and
their D3D11 shader bytecode inventoried across Unity, GameMaker and Source 2.
One captured 20 Minutes Till Dawn VS/PS pair has been hand-translated to
GLSL/SPIR-V and matches its original DXBC D3D11 reference exactly
(`max_delta=0`); the draw and matrices are still harness-controlled and no game
draw is replaced. Game compatibility remains unimplemented.

![Vultra launcher dashboard](docs/evidence/launcher-dashboard-2026-12-06.png)

## What works today

- Dynamic Vulkan loading with explicit loader/ICD diagnostics (no link-time
  `vulkan-1.lib` dependency).
- GPU enumeration: vendor/device IDs, driver/API versions, memory, queue
  families, device groups, UUID, PCI bus and selected features.
- Deterministic Vulkan benchmarks:
  - integer compute workload, byte-exact single vs multi-GPU validation;
  - offscreen render workload split by weighted row tiles, zero-tolerance pixel
    mismatch reporting;
  - per-GPU timestamps, transfer/compose/wall breakdown and JSON reports.
- Independent logical devices and calibration-weighted scheduling across GPUs.
- Win32 + Direct2D launcher: dashboard, benchmark runner, manual game library,
  settings, activity log and latest-report summary.
- Validation semantics that distinguish an explicit single-GPU run from a
  requested distributed run that did not execute; schema-2 reports record
  workload identity, build ID, per-GPU usability/participation and distributed
  validation so archived results are reproducible.
- Read-only Vultra Bridge capability probe: `--bridge-capabilities` reports
  Win32 external-memory/semaphore support per GPU.
- Bridge transfer probe: `--bridge-transfer --bridge-same-device` exports and
  re-imports a Win32 handle on two logical devices from one physical GPU and
  compares it with CPU staging. Same-device import validates on all three GPUs.
  `OPAQUE_WIN32` is not a valid cross-device path; T-045 evaluated CUDA peer
  VRAM and found no peer access on this hardware.
- Host-staged cross-device benchmark: `--bridge-host` reads a source GPU buffer
  back to host memory, copies it, uploads it to a destination GPU and verifies
  the bytes. It measures the validated fallback path; it is not peer-to-peer.
- Shared-host-memory benchmark: `--bridge-host-memory` imports one aligned host
  allocation into both GPUs with `VK_EXT_external_memory_host`; the source GPU
  writes it and the destination GPU reads it, with no CPU copy in the measured
  path. It still traverses host memory and is not peer-to-peer.
- D3D12 cross-adapter feasibility probe: `--bridge-peer-d3d12` creates a
  shared row-major texture, opens it on the destination adapter, copies through
  it and verifies the readback. Cross-adapter resources are system-memory-backed,
  not peer VRAM; this is a D3D12-only probe.
- D3D11/Vulkan shared-texture probe: `--bridge-d3d11-texture` creates a D3D11
  `Texture2D` with an NT shared handle and keyed mutex, imports the same
  allocation into Vulkan (`VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT`),
  clears it on Vulkan and reads it back through D3D11 staging. Validated on all
  three GPUs; probe only, not yet used by the live renderer.
- CUDA peer-VRAM capability probe: `--bridge-peer-vram` matches CUDA devices to
  Vulkan UUIDs and queries `cuDeviceCanAccessPeer`. On this machine CUDA reports
  no peer access, so no peer-VRAM transfer is possible.
- Read-only translation capability probe: `--translation-probe` resolves the
  system D3D11, DXGI, D3D12 and OpenGL DLLs, their versions and creation entry
  points. It does not hook, inject, replace DLLs or create a device.
- Opt-in D3D11 pass-through proxy probe: `--translation-passthrough` stages
  `vultra_d3d11_proxy.dll` as `d3d11.dll` in a temporary directory, loads it
  explicitly and forwards device creation to `System32\d3d11.dll`. Direct and
  proxied creation match; this validates forwarding, not translation.
- Windowed D3D11 pass-through probe: `--translation-present` creates a 256x256
  window and swapchain, clears the backbuffer, reads it back and presents once
  through the direct and proxied paths. The readback checksums match.
- Shader-driven D3D11 pass-through sample: `--translation-sample` compiles HLSL
  at runtime with `D3DCompile`, builds a vertex/pixel pipeline, draws a
  fullscreen triangle through the direct and proxied paths, verifies the
  backbuffer within one UNORM step and presents one frame. The direct and proxy
  checksums match. Still pass-through, not translation, and no game is involved.
- Automated swapchain interception probe: `--translation-swapchain` creates a
  window/device/swapchain through System32 and the staged proxy, draws and
  presents three frames, resizes to 320x240, presents two more, reads back the
  first and resized frames within one UNORM step, and verifies that the proxy
  wrapped the swapchain and counted five `Present` and one `ResizeBuffers`
  calls. No game process is involved; only the D3D11 creation entry point is
  wrapped. The wrapper implements `IDXGISwapChain` and `IDXGISwapChain1`, so
  `Present` and `Present1` are counted. Newer interfaces
  (`IDXGISwapChain2`/3/4) and `dxgi.dll` factory swapchains bypass the wrapper
  entirely and have a different COM identity.
- `Present1` interception probe: `--translation-present1` runs the same
  five-present, one-resize sequence through `IDXGISwapChain1::Present1`, with
  the same readback within one UNORM step and a separate `present1_*` counter
  set.
- DXGI factory interception probe: `--translation-dxgi-factory` stages
  `vultra_dxgi_proxy.dll` as `dxgi.dll`, obtains an `IDXGIFactory2` through it,
  creates the swapchain with `CreateSwapChainForHwnd`, and runs the same
  five-frame/one-resize readback sequence. The proxy counts one wrapped
  swapchain, five `Present1` calls and one resize. `IDXGIFactory3`+ and
  system-wide `dxgi.dll` replacement are not attempted.
- Standalone app capture: `--translation-app-capture` copies
  `vultra_d3d11_app.exe` twice, once alone and once with the staged proxies
  named `d3d11.dll`/`dxgi.dll`, runs both, and reads the proxy's per-Present1
  capture file. It requires five 256x256 BGRA frames with checksum
  `0x3e909f32e8ba2325` and clean exit codes. The app contains no Vultra code
  and loads `d3dcompiler_47.dll` by name for capture; it is still a synthetic
  test app, not a game.
- Probe window placement: game-capture windows, the standalone app and the
  translated presenter prefer the largest non-primary display (falling back to
  the primary when there is only one monitor). On this machine the secondary is
  1280x800 at (0,1080); the presenter/app start there, and a normal top-level
  game window is moved into its work area. Games that render through hidden or
  owned windows cannot be visibly placed; the probe reports whether placement
  was confirmed with `secondary_display_found`, `game_window_on_secondary` /
  `window_on_secondary` and the window rectangle.
- Real-game capture: `--translation-game-capture --game-exe <path> [--game-args <args>]`
  stages the proxies beside an unmodified game executable, launches it, captures Present
  frames, terminates it and removes the proxies. R.E.P.O. was captured at
  1280x720 with 39 distinct frames; validation is structural (count, extent,
  format, distinct checksums, no capture errors), not a reference-image
  comparison. No DRM or anti-cheat bypass is involved.
- Real-game shader extraction: `--translation-game-shaders --game-exe <path>`
  stages the `d3d11.dll` proxy, wraps the game's `ID3D11Device` and captures
  successful `Create*Shader` DXBC blobs. Eight titles produced validated,
  hash-checked inventories: R.E.P.O. (Unity; 110 calls, 77 distinct blobs,
  164108 call-summed / 135496 unique bytes), 20 Minutes Till Dawn, ENA: Dream
  BBQ, Schedule I, Subnautica, Subnautica: Below Zero (Unity), DELTARUNE
  (GameMaker) and Aperture Desk Job (Source 2). Shader mode succeeds on a
  validated inventory even when frame capture is static or unsupported;
  `frame_capture_ok` records that separately. The proxies and temporary
  directory are removed afterwards; a post-run sweep stops same-directory
  launcher processes created by the run. Fallout 4 and Dying Light exited 53,
  Generation Zero ran without capture and was force-terminated, and Turbo
  Overkill crashed under direct launch; none produced an inventory. The captured
  inventory mode does not translate or compile the captured game DXBC; one
  separately selected matching VS/PS pair is translated by the next bullet.
  Inventories are scoped to the capture window, not every shader the game can
  create.
- Real-game draw interception: set `VULTRA_DRAW_CAPTURE=<log>` and run the
  shader-inventory probe. The staged proxy patches immediate-context
  `Draw`/`DrawIndexed`/instanced and indirect calls and logs VS/PS hashes, input
  layout, vertex/index buffers, stride, format, topology and viewport. The
  runtime restores draw vtable slots, so the proxy re-patches them at state
  binding. Aperture Desk Job exposes two immediate draws; 20MTD's menu produces
  1,000 immediate draws after re-patching. This log is metadata only.
- Real-game draw replay: set `VULTRA_DRAW_FULL_DIR=<dir>` and
  `VULTRA_DRAW_FULL_INDEX=<n>` to capture one draw's VB/IB, input layout, VS
  constant buffers, SRV0 texture/sampler, blend/raster state and RTV
  before/after. Then run
  `vultra_bench --translation-draw-replay --draw-capture-dir <dir>`. The
  20MTD menu draw replays through `unity_sprite.vert/frag` and matches the
  captured D3D11 RTV exactly (`max_delta=0`, checksum
  `0xd3bee66eb0f86325`); a magenta-PS control mismatches all pixels
  (`max_delta=223`), a texture-perturbation control with the main PS also
  mismatches all pixels (`max_delta=31`), and a UBO-perturbation control
  mismatches exactly half the frame (`max_delta=255`), proving the captured
  texture and vertex constants are used. This replay path itself does not
  write back to D3D11. The depth-tested background has a direct
  `--translation-depth-replay` mode (with magenta control) in addition to the
  gate; the D32_FLOAT_S8X24 plane is repacked to a tight 4-byte depth plane.
- Additional-SRV replay: the proxy records every capturable PS texture slot
  (`texture_slots.txt`) and stencil comparison/op state. A 20MTD UI text draw
  with an A8 font atlas at t0 and an RGBA8 texture at t1 replays exactly through
  `ui_atlas.vert/frag` on RTX 5060, RTX 3050 and the AMD iGPU
  (`0x3a89b85613395525`, 0/1,440,000, `rtv_changed=true`,
  `validation_error_count=0`); a magenta control changes 2,008 pixels, and
  zeroing the second SRV changes 656 pixels. The D32S8 depth plane is repacked
  to a tight 4-byte plane; stencil/padding bytes no longer leak into depth, while
  forcing the depth plane to 1.0 changes 656 pixels. `--translation-atlas-replay-gate`
  requires the exact, non-empty result and zero validation errors. This is one
  hand-translated draw, not a general two-texture translator.
- More-than-four constant buffers: an ATLYSS character-preview draw uses **six
  VS constant buffers** (CB0-CB5), three PS CBs, a 4x4 texture, two vertex
  streams and a D16 depth target. `--translation-atlyss-preview` replays it
  exactly (`0xcdcefe6aae8ae64e`, 0/160,000, `rtv_changed=true`, validation errors
  0 on RTX 5060/3050); zeroing the sixth VS CB changes 777 pixels and the gate
  rejects it. The captured D16 depth plane has 307 distinct values; forcing it
  to 1.0 rejects all 1,086 shard pixels. The AMD iGPU differs by 8 pixels/max 1.
- Automated live-shared harness: `vultra_bench --translation-live-shared
  --draw-capture-dir <dir> --gpus <dxgi-index>` creates a typeless
  keyed-mutex D3D11 texture, calls ABI-3 `VultraLiveRenderSharedGpu`, reads the
  shared allocation back through staging, compares it byte-for-byte with
  `rtv_after.bin`, compares the GPU checksum with the CPU reduction, and checks
  invalid capture/format/extent/handle/LUID inputs plus a real keyed-mutex
  timeout and a valid cross-adapter LUID. It is an out-of-game correctness/
  fault-injection harness, not a replacement for the in-game Present evidence.
- In-process replacement: set `VULTRA_DRAW_REPLACE_DIR=<capture dir>`,
  `VULTRA_DRAW_REPLACE_INDEX=<n>` and `VULTRA_DXBC_CAPTURE_DIR` while the proxy
  is staged. The proxy verifies the draw signature and a single full-target
  mip-0/slice-0 RTV, uploads the validated `rtv_after.bin` and skips that
  immediate draw (`replace-upload`, `replace-skip`). The normal next-Present
  comparison is non-diagnostic because the game's own fade is identical; the
  magenta wrong-output control and a distinct-image (cyan top/magenta bottom)
  normal-file probe prove the upload reaches the Present. This is
  precomputed-output substitution, not live in-game Vulkan, D3D11 state
  translation or GPU interop; one single-sample full-target draw only.
- Live in-process Vulkan replacement: set `VULTRA_LIVE_RENDER=1` and
  `VULTRA_LIVE_RENDERER=<build>\vultra_live_render.dll` in addition to the
  replacement variables. The helper DLL creates a Vulkan device inside the game
  process, renders the captured snapshot (VB/IB/UBOs/texture/RTV-before from the
  capture directory), and returns pixels; it does not read the game's current
  bound state. The proxy compares the live checksum with the captured RTV,
  uploads through a D3D11 staging texture and skips the draw only on success;
  a mismatch or failure runs the real draw. `VULTRA_LIVE_RENDER_CONTROL=1`
  bypasses the gate only for the explicit magenta-texture diagnostic. The normal
  live checksum matches the offline Vulkan replay (`0xd3bee66eb0f86325`), and a
  magenta-texture live control changes the Present from `(35,31,32)` to
  `(35,0,32)`. This is live Vulkan but CPU-readback + D3D11 upload, not shared
  texture/GPU interop or state translation; one draw only.
- Shared-texture live upload: add `VULTRA_LIVE_RENDER_SHARED=1`. The proxy
  creates a keyed-mutex D3D11 shared texture matching the game RTV; helper ABI 3
  (`VultraLiveRenderSharedGpu`, with ABI 2 as the CPU-readback fallback)
  imports it as `D3D11_TEXTURE` on the matching adapter LUID, renders the
  captured draw into it, and returns the checksum. On
  a gate pass the proxy copies the shared texture to the game RTV on the GPU and
  skips the draw (`replace-shared-upload`, `replace-skip`); the final
  `live-render-shared-status` is emitted after the copy. A copy that was issued
  but cannot be confirmed is a safe skip (`replace-shared-unverified`). ABI 3
  computes the checksum with a GPU reduction (`image_checksum.comp`), so the
  ABI-3 path has no full-frame CPU readback; only 16 bytes are read back for the
  gate. The ABI-2 fallback still does a full-frame readback. A literal
  zero-readback path would need T-107. The normal shared checksum matches the CPU
  reference; a magenta-texture control reaches Present. The typeless-27 import is
  exact on all three GPUs; the in-game path is RTX 5060 only.
  `VULTRA_LIVE_RENDER_VALIDATION=1` enables the Vulkan validation layer for the
  shared helper; `VULTRA_LIVE_RENDER_LOG=<path>` writes the helper's own log
  (including validation messages) separately from the proxy capture log. Same
  one-draw, same-adapter limits.
- Real-game shader translation: `--translation-game-shader [--game-vs-dxbc <path>] --game-ps-dxbc <path>`
  loads captured game DXBC shaders into the D3D11 reference app and renders the
  same fullscreen triangle on Vulkan with hand-written GLSL/SPIR-V translations.
  With both VS and PS supplied, the D3D11 app uses POSITION/COLOR and identity
  CB0/CB1; Vulkan uses `game_matrix.vert` + `game_passthrough.frag` and a
  400-byte matrix UBO. The archived 20 Minutes Till Dawn pair
  (`shader_2_vs.dxbc` 636 bytes, `shader_3_ps.dxbc` 244 bytes) matches exactly
  (`max_delta=0`, reference `0x7e74e026bf3a2325`, rendered
  `0xca838611e1922325`). The distinct 0.1/0.2/0.3 reference color rules out the
  standalone synthetic app capture; red-PS and halved-triangle-VS negative
  controls are archived. This translates one real VS/PS pair with identity
  matrices and a synthetic draw; resources/pipeline state are not translated,
  the game's draw is not replaced in-process, and the captured DXBC is supplied
  externally, never embedded.
- Shader extraction / SPIR-V prototype: `--translation-shader` stages a
  `d3dcompiler_47.dll` proxy that captures the standalone app's HLSL source and
  DXBC blobs, compiles the captured HLSL to SPIR-V with `dxc`, validates it
  with `spirv-val` (required, Vulkan 1.0 target), and renders it offscreen on
  Vulkan with optional `--validation`. The translated Vulkan render is compared
  pixel-by-pixel against the raw D3D11 reference frame captured by the proxy;
  the archived scene matches exactly (`max_delta=0`). `--translation-shader`
  does not open the Vulkan presenter, but the captured standalone app still
  shows its own window. `--translation-render-present` performs the same chain
  and then presents the translated frame through Vultra's Vulkan presenter; the
  swapchain readback is validated, and when the swapchain is BGRA its checksum
  also matches the D3D11 reference (`present_reference_checksum_match`). This is
  a prototype for one synthetic scene, not a game translation path.
- Read-only DXGI adapter probe: `--translation-adapters` enumerates adapters
  with vendor/device IDs, LUIDs, VRAM and software/remote flags. It creates no
  D3D device or swapchain.
- Distributed presentation: `--present-distributed` runs a distributed render,
  composes the frame on the host, uploads and blits it into a Win32 Vulkan
  swapchain on the reference GPU, reads it back for exact validation and
  presents once. If distributed validation fails, it presents the single-GPU
  reference frame and records the fallback.
- Continuous presentation loop: `--present-loop` presents a deterministically
  animated base frame at a target FPS through a persistent swapchain, with
  explicit/out-of-date/resize recreation, separate work/paced timing and
  per-frame readback validation. It is a synthetic probe, not a game
  presentation loop. `--validation` controls Vulkan API layers; readback
  validation is always attempted when the extent matches the base frame.
- Opt-in feature-level probe: `--translation-features` deliberately creates a
  D3D11 device, a D3D12 device and an OpenGL context, reports the actual
  feature levels/version, and releases them. It does not render or touch a
  game process.
- Three-GPU cross-vendor quick validation: two NVIDIA GPUs plus an AMD
  integrated GPU produce exact compute/render output. 4K cross-vendor and
  discrete AMD/Intel remain untested.
- 70 unit tests covering JSON, checksums, scheduling, config/profiles, platform
  helpers, report shape, PCI-order determinism, bridge capability JSON, bridge
  transfer JSON, host-staged bridge JSON, shared-host-memory JSON, D3D12 peer
  JSON, peer-VRAM JSON, translation-probe JSON, pass-through JSON, windowed
  present JSON, shader sample JSON, swapchain probe JSON, Present1 probe JSON,
  DXGI factory probe JSON, app capture JSON, game capture JSON, real-game shader
  inventory/manifest JSON, shader extraction/SPIR-V JSON, real-game shader
  translation JSON, translated-render presentation JSON, DXGI adapter JSON,
  feature-level JSON, presentation JSON, presentation loop JSON and staging
  JSON.

The benchmark/launcher milestone completed five independent review passes and
is accepted as experimental. The Bridge transfer probe had a separate initial
review rejection (T-036) for invalid cross-device `OPAQUE_WIN32` usage; the
corrected same-device probe received conditional experimental acceptance
(T-038) after validation-clean runs. The host-staged baseline was accepted as
experimental after report-discovery/provenance fixes. The shared-host-memory
baseline was accepted as experimental after the T-043 follow-up. The D3D12
cross-adapter probe was accepted as experimental after the T-044 follow-up. The
CUDA peer-VRAM probe was accepted as a negative capability result. The
translation capability probe is read-only. The pass-through probes forward
D3D11 device/swapchain creation; clear/readback/present run on the real D3D11
objects, and the proxy is not a drop-in `d3d11.dll`. None is a translation layer
or production-approved. See `docs/reviews/` for the records.

## Requirements

- Windows 10/11 x64.
- Visual Studio with the C++ workload (MSVC), CMake/Ninja (bundled with Visual
  Studio is fine), Vulkan SDK (for `glslc`), Python 3 (for shader embedding).
- A Vulkan-capable GPU and driver.

## Build

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\build.ps1 -Configuration Release
```

Outputs go to `build\bin\`:

- `Vultra.exe` — launcher;
- `vultra_bench.exe` — benchmark/CLI harness;
- `vultra_tests.exe` — unit tests.

Portable package:

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\package.ps1 -Configuration Release
```

This writes `artifacts\Vultra-<version>-win64.zip` with the launcher, CLI,
live/proxy DLLs, docs and a `package-manifest.json` containing the git commit and
per-file SHA-256 hashes. See `docs/PACKAGING.md`. No MSI, signing or auto-update
is implemented yet.

## Run

```powershell
.\build\bin\vultra_tests.exe
.\build\bin\vultra_bench.exe --list-gpus
.\build\bin\vultra_bench.exe --bridge-capabilities
.\build\bin\vultra_bench.exe --bridge-host --gpus 1,2 --iterations 5 --validation
.\build\bin\vultra_bench.exe --bridge-host-memory --gpus 1,2 --iterations 5 --validation
.\build\bin\vultra_bench.exe --bridge-peer-d3d12 --gpus 1,2 --iterations 5 --validation
.\build\bin\vultra_bench.exe --bridge-d3d11-texture --gpus 0
.\build\bin\vultra_bench.exe --bridge-peer-vram --gpus 1,0 --iterations 5
.\build\bin\vultra_bench.exe --translation-probe
.\build\bin\vultra_bench.exe --translation-passthrough
.\build\bin\vultra_bench.exe --translation-present
.\build\bin\vultra_bench.exe --translation-shader --validation
.\build\bin\vultra_bench.exe --translation-game-shader --game-vs-dxbc <captured_vs.dxbc> --game-ps-dxbc <captured_ps.dxbc> --validation
.\build\bin\vultra_bench.exe --translation-draw-replay --draw-capture-dir "%TEMP%\vultra-20mtd-draw1-final" --validation
.\build\bin\vultra_bench.exe --translation-live-shared --draw-capture-dir "%TEMP%\vultra-20mtd-draw1-final" --gpus 0
.\build\bin\vultra_bench.exe --translation-draw-replay --draw-replay-control --draw-capture-dir "%TEMP%\vultra-20mtd-draw1-final" --validation
.\build\bin\vultra_bench.exe --translation-draw-replay --draw-replay-perturb-texture --draw-capture-dir "%TEMP%\vultra-20mtd-draw1-final" --validation
.\build\bin\vultra_bench.exe --translation-draw-replay --draw-replay-perturb-ubo --draw-capture-dir "%TEMP%\vultra-20mtd-draw1-final" --validation
.\build\bin\vultra_bench.exe --translation-render-present --validation
.\build\bin\vultra_bench.exe --translation-game-shaders --game-exe "C:\Games\REPO\REPO.exe" --game-args "-force-d3d11"
.\build\bin\vultra_bench.exe --translation-adapters
.\build\bin\vultra_bench.exe --translation-features
.\build\bin\vultra_bench.exe --present-distributed --width 1280 --height 720
.\build\bin\vultra_bench.exe --present-loop --width 1280 --height 720 --frames 60 --fps 30 --recreate-every 20
.\build\bin\vultra_bench.exe --present-loop --width 640 --height 360 --frames 60 --fps 60
.\build\bin\vultra_bench.exe --present-loop --width 640 --height 360 --frames 60 --fps 30 --resize-at 20 --resize-width 800 --resize-height 500 --resize-back-at 40
powershell -ExecutionPolicy Bypass -File .\scripts\verify-cleanup.ps1
powershell -ExecutionPolicy Bypass -File .\scripts\compare-raw.ps1 -Reference .\ref.bgra -Candidate .\repl.bgra
.\build\bin\vultra_bench.exe --benchmark all --quick
.\build\bin\vultra_bench.exe --benchmark all --width 3840 --height 2160 --iterations 5
.\build\bin\Vultra.exe
```

Reports are written to `%LOCALAPPDATA%\Vultra\benchmarks\` unless `--json` is
given. Logs are in `%LOCALAPPDATA%\Vultra\logs\`. Full defaults are 128 compute
passes, 32 render passes and 48 render layers; override them independently with
`--compute-passes` and `--render-passes`. A requested multi-GPU run that cannot
execute writes `status=distributed-skipped` and exits 3; use `--single-only` to
opt out explicitly.

## Measured result

On the development machine (RTX 5060 + RTX 3050, 4K, full defaults), distributed
compute and render outputs match the single-GPU reference exactly (0
mismatches). The distributed GPU phase is ~1.43x/1.40x faster, but end-to-end
wall time is slower (0.24x/0.61x) because the RTX 3050's current PCIe link makes
readback dominant. The host-staged cross-device benchmark is content-exact in
all four tested directions, with median effective rates of about 2,400-2,720
MiB/s; one RTX 3050 run fell to 315 MiB/s because of the same link. The
shared-host-memory path is also content-exact at about 4,010-4,160 MiB/s median
because it removes the CPU copy; one RTX 3050 run fell to 2,680 MiB/s and one
AMD -> 5060 run reached 6,391 MiB/s, showing cache/latency variability. The
D3D12 cross-adapter probe is content-exact and debug-clean on all six
directions, with median rates of about 1,544-4,068 MiB/s and one 300 MiB/s
RTX 3050 link outlier. D3D12 cross-adapter resources are system-memory-backed,
not peer VRAM. The CUDA peer-VRAM probe reports no peer access (PHB topology,
no NVLink), so no true peer-VRAM measurement is possible on this machine. This
is a hardware/link limitation, not a performance win. The full breakdown and
raw reports are in `BENCHMARKS.md` and `docs/benchmarks/`.

## Documentation

- `PROJECT_STATE.md` — current status and verified evidence.
- `ARCHITECTURE.md` — module design and data flow.
- `ROADMAP.md`, `TASKS.md` — plan and task board.
- `BENCHMARKS.md` — methodology and measured results.
- `KNOWN_ISSUES.md`, `COMPATIBILITY.md` — limitations and tested configurations.
- `DECISIONS.md` — architectural decision records.
- `RESEARCH.md` + `docs/research/` — cited research (not implementation claims).
- `docs/reviews/` — independent review records and dispositions.
- `HANDOFF.md` — how to resume the project.
- `AGENTS.md` — multi-agent development rules.

## Safety and policy

Vultra does not bypass DRM or anti-cheat, does not modify system files, does not
install kernel drivers and does not inject into protected games. Games are
launched unmodified. Any future translation/overlay work must be per-game,
reversible and documented in `LICENSES.md`.

Vultra's own source license has not been selected yet; do not redistribute the
project until that decision is recorded.
