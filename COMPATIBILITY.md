# Vultra — Compatibility

## Graphics APIs

| API | Status | Notes |
|---|---|---|
| Native Vulkan | Supported (1.3+ recommended; validated on 1.4.357) | GPU management + compute/render benchmarks |
| Direct3D 11 | Runtime detected / translation not integrated | `d3d11.dll` 10.0.26100.9818 and `D3D11CreateDevice` available; no translation DLL shipped or loaded |
| Direct3D 12 | Runtime detected / translation not integrated | `d3d12.dll` 10.0.26100.9818 and `D3D12CreateDevice` available; VKD3D-Proton is feasibility only |
| Direct3D 9/10 | Research / not integrated | D8VK/DXVK considerations |
| OpenGL | Runtime detected / translation not integrated | `opengl32.dll` 10.0.26100.9818, `wglCreateContext`/`wglGetProcAddress` available; Zink evaluation pending |
| DXGI | Runtime detected | `dxgi.dll` 10.0.26100.9818 and `CreateDXGIFactory1` available; no proxy or interception |

## Hardware validation status

| Configuration | Status | Notes |
|---|---|---|
| Single NVIDIA GPU | Validated | Single-GPU reference uses the first selected GPU (RTX 5060 in archived reports) |
| 2x NVIDIA (RTX 5060 + RTX 3050) | Validated in benchmark | Independent logical devices; exact output match at 1080p and 4K; both GPUs participate in distributed runs |
| 2x identical NVIDIA GPUs | Untested | No such configuration available |
| AMD GPUs | Integrated validated in quick cross-vendor run | Discrete AMD untested |
| Intel GPUs | Untested | No hardware available |
| Mixed-vendor | Validated in 3-GPU quick run | 2 NVIDIA + AMD integrated; compute and render exact; 4K untested |
| Integrated + discrete | Validated in 3-GPU quick run | AMD integrated received ~5% of rows; measured weights |
| Launcher GPU selection | Validated on this machine | Dashboard/Settings per-device selection excludes the AMD iGPU; `--gpus 0,1` benchmark marks GPU 2 `selected=false`, and a single selected GPU (GPU 1) runs `single-gpu-only` with GPU 0/2 idle. A stale list selects nothing and bridge probes refuse with no child process. Selection applies to benchmark/bridge children only; games are unaffected |
| 3+ GPUs | Validated for 3 GPUs in quick run | 4+ GPUs untested; scheduler supports N devices |
| eGPU / different PCIe generations | Untested | PCIe/UUID info captured; current NVIDIA link issue documented |
| Win32 external-memory import | Same-device validated on all three GPUs | `OPAQUE_WIN32` is same-physical-device only; cross-device import is not a valid path |
| Host-staged cross-device transfer | Validated on four directions | 4 MiB readback -> host copy -> upload, exact content; median 2,400-2,720 MiB/s, one 315 MiB/s RTX 3050 outlier. Not peer-to-peer |
| Shared-host-memory transfer | Validated on four directions | `VK_EXT_external_memory_host`; one host allocation imported into two GPUs; median 4,012-4,164 MiB/s, with observed 2,680-6,391 MiB/s range. Not peer-to-peer |
| D3D12 cross-adapter shared texture | Validated on six directions | D3D12-only feasibility probe; exact readback, poison-verified and debug-clean; median 1,544-4,068 MiB/s. System-memory-backed, not peer VRAM |
| D3D11/Vulkan shared Texture2D | Validated on all three GPUs | `--bridge-d3d11-texture`; D3D11 NT shared handle + keyed mutex imported as `D3D11_TEXTURE`, Vulkan clear read back through D3D11 staging byte-exactly. Same-adapter only; integrated as the T-103 shared live upload |
| D3D11/Vulkan typeless shared Texture2D | Validated on all three GPUs | `--bridge-d3d11-texture-typeless`; `R8G8B8A8_TYPELESS` (27) imported as Vulkan UNORM (28), `mismatched_pixels=0` on RTX 5060, RTX 3050 and AMD iGPU. Same-adapter probe; in-game shared path still RTX 5060 only |
| CUDA peer VRAM | Unsupported on this machine | `cuDeviceCanAccessPeer=0` both directions; PHB topology, no NVLink; AMD has no CUDA device. No transfer possible |
| Translation runtimes | Available, probe only | D3D11, DXGI, D3D12 and OpenGL system DLLs and creation entry points resolved; read-only probe. The D3D11 proxy separately wraps a probe-created swapchain; no game interception or translation |
| D3D11 pass-through proxy | Validated in a probe process | Statically linked temporary `d3d11.dll` proxy forwards device/swapchain creation to System32; direct/proxy both 11_1 hardware; three creation exports, not a drop-in DLL; no game integration |
| Windowed D3D11 pass-through | Validated in a probe process | 256x256 swapchain clear/readback/present through direct and proxied paths; identical checksum; no shader, scene or game integration |
| Shader-driven D3D11 pass-through | Validated in a probe process | Runtime HLSL compile, vertex/pixel pipeline, fullscreen draw, readback within one UNORM step and present through direct and proxied paths; identical checksums (`0x3e909f32e8ba2325`); no game integration or translation |
| D3D11 swapchain interception | Validated in a probe process | Proxy wraps the `IDXGISwapChain` from `D3D11CreateDeviceAndSwapChain`; 5 presents and 1 window/swapchain resize counted, first and resized frames read back within one UNORM step, direct/proxy checksums match; only the D3D11 entry point is wrapped. `IDXGISwapChain2`/3/4 and `dxgi.dll` factory swapchains bypass it entirely with a different COM identity |
| D3D11 Present1 interception | Validated in a probe process | `IDXGISwapChain1::Present1` is wrapped and counted separately (`present1_calls=5`, `present1_s_ok=5`); same five-frame/one-resize readback sequence and matching checksums; `IDXGISwapChain2`+ still bypass the wrapper |
| DXGI factory interception | Validated in a probe process | Staged `dxgi.dll` proxy forwards `CreateDXGIFactory*`; `CreateSwapChainForHwnd` returns a wrapped swapchain; 5 `Present1` calls and 1 resize counted, first/resized checksums match; `IDXGIFactory3`+ bypass and no system-wide replacement |
| Standalone app capture | Validated in a child process | Standalone D3D11 test app (loads `d3dcompiler_47.dll` by name for capture) run with staged `d3d11.dll`/`dxgi.dll`; proxy captured 5/5 256x256 BGRA frames, checksum `0x3e909f32e8ba2325`, both direct and proxy runs exit 0; synthetic app, not a game |
| Real-game capture | Validated with R.E.P.O. | Unmodified game executable launched with staged proxies and `-force-d3d11`; 39 distinct 1280x720 frames captured, no capture errors, proxies removed after run; structural validation only, no reference-image comparison, game compatibility or DRM/anti-cheat bypass claim |
| Shader extraction / SPIR-V | Validated in a probe process | Staged `d3dcompiler_47.dll` proxy captured the app's HLSL and DXBC; captured HLSL compiled to SPIR-V with dxc, passed required spirv-val (Vulkan 1.0), and the Vulkan translated render matched the raw D3D11 reference frame exactly (`max_delta=0`); validation-layer run clear; `--translation-render-present` then presented the translated frame, the swapchain readback matched, and the BGRA readback checksum matched `0x3e909f32e8ba2325` (`present_reference_checksum_match=true`); one synthetic scene only |
| Real-game shader extraction | Validated with eight games | Staged `d3d11.dll` proxy wrapped each game's `ID3D11Device` and captured successful `Create*Shader` DXBC. Validated hash-checked inventories: R.E.P.O., 20 Minutes Till Dawn, ENA: Dream BBQ, Schedule I, Subnautica and Subnautica: Below Zero (Unity), DELTARUNE (GameMaker), Aperture Desk Job (Source 2). R.E.P.O.: 110 calls/77 distinct/164108 call-summed/135496 unique bytes; inventory `0x8ac3bf566e8afe07`. Inventories are scoped to the capture window, not exhaustive. Shader mode records `frame_capture_ok` separately; four titles produced no inventory under direct launch. The inventory path does not translate bytecode; one separately selected PS is translated in the next row |
| Real-game shader translation | Validated with one VS/PS pair | Captured 20 Minutes Till Dawn `shader_2_vs.dxbc` (636 bytes, `0x9a2a922d7dd90590`) and `shader_3_ps.dxbc` (244 bytes, `0x391092b7a0b9817f`) are used unchanged in the D3D11 reference; hand-written `game_matrix.vert` + `game_passthrough.frag` render the same triangle on Vulkan and match exactly (`max_delta=0`, reference `0x7e74e026bf3a2325`, rendered `0xca838611e1922325`). Identity matrices and a synthetic draw; no resources/pipeline state or game draw replaced |
| Real-game draw replay | Validated with one 20MTD draw | Captured menu `DrawIndexed` at 1920x1080 with VB/IB, input layout, VS CB0-2, 4x4 RGBA8 texture, sampler, blend state and RTV before/after; Vulkan `unity_sprite` replay matches the captured D3D11 RTV byte-for-byte (`max_delta=0`, checksum `0xd3bee66eb0f86325`); magenta-PS control mismatches all 2,073,600 pixels (`max_delta=223`); texture-perturbation control with the main PS also mismatches all pixels (`max_delta=31`); UBO-perturbation control with the main shaders mismatches exactly half the frame (`max_delta=255`); validation clean. Offline replay only; no in-process replacement or D3D11 writeback. A second path replays the Aperture Desk Job POSITION/COLOR draw into its 4x MSAA-resolved R8G8B8A8_SRGB RTV exactly (`max_delta=0`, checksum `0xd395e456e4e72325`, 0/921,600 mismatched pixels; magenta control mismatches all 921,600), but that captured draw is a transparent fullscreen quad (`rtv_changed=false`). A third path replays the visible Aperture draw 10 with BC1 sRGB sampling from the full 9-mip captured chain, PS CB0 and source-alpha blending; it matches exactly (`0x3f6f41105ca8d063`, `max_delta=0`, `rtv_changed=true`) and its texture/CB/top-mip controls mismatch 11,607/32,123/6,430 pixels. A fourth path captures the D32_FLOAT_S8X24 depth attachment and three vertex streams for 20MTD draw 2 and replays its GREATER_EQUAL depth test exactly (1920x1080, `0xf2c6d30f04050f96`, 0 mismatches); forcing depth to 1.0 changes 4,911 pixels. `--translation-depth-replay-gate` requires that exact match plus zero Vulkan validation errors. The sprite and depth paths are exact on RTX 5060 and RTX 3050; the AMD iGPU differs by 2,568 pixels/max 4 and 5,731 pixels/max 1 (T-113) |
| In-process draw replacement | Validated with one 20MTD draw | Proxy verifies draw args/VS-PS hashes and a single full-target Texture2D mip-0/slice-0 RTV, uploads the validated `rtv_after.bin` and skips draw ordinal 1 (`replace-upload`, `replace-skip`). Normal Present comparison is non-diagnostic (identical uniform fade + spinner phase). Diagnostic evidence: magenta wrong-output control changes 6,220,800 channel bytes/max 223; distinct-image normal-file probe (cyan top/magenta bottom) appears in the Present with 99.55% pixels matching. Precomputed-output substitution, not live in-game Vulkan; one game/draw only; review T-097 accepted experimental |
| GPU-shared pre-draw RTV | Experimental, one 20MTD DrawIndexed | ABI 5 imports a keyed-mutex shared NT-handle copy of the game RTV (UNORM/SRGB; creation layout UNDEFINED, first oldLayout GENERAL) and copies it GPU-to-GPU, skipping the 8 MB `rtv_before` host upload. In-game: `postdraw-live-before=applied`, flag=1, target exact. ABI 4 fallback remains only when ABI 5 is unavailable; an ABI 5 failure fails closed; texture/VB/IB/CB uploads and persistent residency remain on this path | `docs/benchmarks/2026-12-10-t109-live-before/`; T-109 |
| Persistent pack resource cache | Experimental, one 20MTD shader pair | ABI 6 pack keeps its compiled compute shader, params, raw-view buffer/SRV and shared texture/UAV/keyed mutex/resource/handle in a process-persistent cache reused while the layout matches. Same-prepare self-test: `cache-miss`, `cache-hit`, `hits=1 misses=1`, flag=1, exact target; draw 4 (same pair, different start/base; unchanged RTV) also passes. Cross-frame hits are not exercised because the replacement fires once per process. Helper Vulkan instance/device/pipeline and the 64-byte texture upload remain; second game blocked by Aperture MSAA/sRGB and Lethal Company BC3/mips | `docs/benchmarks/2026-12-10-t109-live-cache/`; T-109 |
| Per-frame replacement matching | Experimental, one 20MTD shader pair, one immediate context/swapchain | Separate frame draw ordinal reset by a named event signalled in D3D11/DXGI Present/Present1. Pinned 20MTD draw log: 12 segments, 11 consumed resets, 12 frame-1 candidates, one first-segment-only exact replacement; the exact captured Unity tuple is one-time while the Unity pair recurs at frame ordinal 0 with advancing args. Process-global event/ordinal; deferred/multi-context/multi-device/multi-swapchain and `Present2` are untested/not covered. Event-creation failure is logged but has no DXGI-only fallback; the event name is predictable by same-session processes. The pre-draw fallback remains once-per-process via the global ordinal; only the live post-draw path is per-frame. Repeated NT-handle imports and the ABI 7/8 depth/pack caches are exercised (8/1 and 7/1 hit/miss runs). Re-review accepted experimental retention with residual Lows. 143 tests | `docs/benchmarks/2026-12-10-t109-perframe/`; T-109 |
| Live depth reference gate | Experimental, positive for one 20MTD depth draw, opt-in | ABI 9 `VultraLiveRenderSharedFlaggedLiveDepthReference` plus `VULTRA_LIVE_RENDER_DEPTH_REFERENCE=1`: the helper runs after the real draw, imports a shared copy of the real RTV, and compares both four-word GPU sums in `image_flag_compare.comp`. Clean-build: 11 frames, 8 gate runs, 8 applied, 8 helper `flag_result=1`, 8 reference `flag=1`, 8 `postdraw-flag=1`, 0 failures, 8 validation lines, 0 errors; sums identical and 8/8 test-only pixel diffs show mismatched=0 max_delta=0. First positive byte-identical helper render against the pre-overwrite post-draw target for the tested draw/adapter; the final RTV after the fullscreen pass is not read back. Still opt-in: the always-on gate is a four-sum equality without a positive control; no second game, AMD/Intel/WARP coverage or GPU handle-leak measurement. 144 tests | `docs/benchmarks/2026-12-10-t109-depth-positive/`; T-109 |
| Live depth bundle + cache | Experimental, one 20MTD depth draw | ABI 8 `VultraLiveRenderSharedFlaggedLiveDepthResourcesStrided` plus `VULTRA_LIVE_RENDER_LIVE_DEPTH_RESOURCES=1` packs live IA VB0-2/IB/VS CB0-3 and reuses the shared depth texture/KMT handle across frames. Default ABI 7 path: 8/8 flag=1, depth cache 7 hits/1 miss, 0 validation errors. Live-bundle opt-in: 8/8 resources prepared, pack cache 7 hits, 8/8 flag=0; live VB/IB/CB1/CB3 match the capture but CB0/CB2 differ, so the captured checksum is stale and rejection is correct. No positive ABI 8 flag=1 run, second game, cross-vendor coverage or GPU handle-leak measurement. 144 tests | `docs/benchmarks/2026-12-10-t109-depth-bundle/`; T-109 |
| Live depth-background wrapper | Experimental, one 20MTD depth draw | ABI 7 `VultraLiveRenderSharedFlaggedLiveDepth` plus `VULTRA_LIVE_RENDER_LIVE_DEPTH_PREFLIGHT=1`. Imports shared color/before/flag and the legacy KMT depth, transitions/copies both depth aspects, renders with the captured invariant BC3/3VB/IB/4CB data, and writes the GPU flag. On flag=1 the existing post-draw fullscreen pass overwrites the RTV; the real draw still runs. Clean-build in-game: 11 frames, 8 draws reached, 8 applied with flag=1, 8 `postdraw-applied`, 0 helper/depth failures, 0 validation errors; a wrong-checksum control reached 7 draws with 7 `flag=0`/`postdraw-flag=0` and 0 `flag=1`, so the shader discarded the overwrite. `flag=1` proves the four 32-bit GPU checksum sums of the helper color match the captured `rtv_after`, not byte-exact pixels or the final presented RTV; no visual/frame capture, live bundle, depth content/stencil, reverse sync or AMD/Intel/WARP coverage. Cross-frame depth/pack caches are in the ABI 8 row. One adapter; no D3D11 debug layer or GPU handle-leak measurement; no positive automated ABI 7 harness test. 144 tests | `docs/benchmarks/2026-12-10-t109-depth-live/`; T-109 |
| Live depth-target preflight | Experimental, one 20MTD depth draw | Direct D3D11 `SHARED_NTHANDLE` depth creation fails with `E_INVALIDARG`; legacy `D3D11_RESOURCE_MISC_SHARED`/KMT succeeds and the helper imports/binds the KMT depth as `VK_FORMAT_D32_SFLOAT_S8_UINT`, transitions it from `GENERAL`, and copies both depth/stencil aspects into an internal attachment image (validation enabled; no content/checksum, depth-attachment draw, or helper-render-device import). 2 prepared/2 observed copies in the latest run; 0 observed failures; the preflight returns false so the real draw runs (code-inspected). Limits: one RTX 5060/NVIDIA adapter (Vulkan 1.4.357), no AMD/Intel/WARP; legacy route not strictly runtime-validated; D32S8 only, single-sample, 1 mip/1 array, 1920x1080; no keyed mutex/reverse sync; borrowed KMT handle released after the probe; ~16.6 MB copy plus Vulkan instance/device per matched frame; no D3D11 debug layer or GPU handle-leak measurement; no positive automated preflight test. The ABI 7 depth renderer is now wired experimentally (see the live depth-background row); cross-frame replacement and caching remain. The ABI cap and stale/bad-ABI fixtures moved to 7. 144 tests | `docs/benchmarks/2026-12-10-t109-depth-preflight/`; T-109 |
| GPU-shared live VB/IB/CB bundle | Experimental, one 20MTD DrawIndexed | ABI 6 `VultraLiveRenderSharedFlaggedLiveResources` plus `VULTRA_LIVE_RENDER_LIVE_RESOURCES=1` compute-packs the live VB/IB/VS-CB bytes into a keyed-mutex shared R8_UINT texture; the helper imports it and binds one device buffer at offsets, skipping those host uploads. In-game: `postdraw-live-resources=prepared/applied`, flag=1, target exact, 0 validation errors. Imported source images transition from `GENERAL` (D3D11 implied layout); over-limit bundles are rejected with a 64-bit layout check; CS class instances/predication are restored; packing is ABI 6-gated; live IA stride/offset/index format must match the capture. Test-only poison flips the first used index and yields flag=0. The ABI 5 live-before path remains when the bundle or ABI 6 export is unavailable; an ABI 6 failure fails closed. One game/draw/UNORM/RTX 5060; 64-byte texture upload, disk read/host vectors and host-visible upload buffers remain; the D3D pack objects are process-cached, while the helper Vulkan instance/device/pipeline and per-prepare before/color/flag objects remain per-call. A helper failure invalidates the pack cache; packing is gated on live-before. No positive automated ABI 6 harness test or GPU-handle-leak measurement; 142 tests | `docs/benchmarks/2026-12-10-t109-live-resources/`; T-109 |
| GPU flag / post-draw overwrite | Experimental, one 20MTD DrawIndexed | ABI 4 adds `VultraLiveRenderSharedFlagged`; the GPU writes a 1x1 flag (1=match, 0=mismatch) without a checksum readback. `VULTRA_LIVE_RENDER_POSTDRAW=1` runs the real draw, then conditionally overwrites the RTV with a fullscreen D3D11 pass. Harness: correct/wrong flag 1/0, `mismatched_bytes=0`, validation clean. In-game post-draw RTV capture matched `rtv_after.bin` exactly; poison controls prove flag=1 overwrite and flag=0 discard. The pre-draw checksum gate remains the default; only DrawIndexed; sRGB helper target validated but real sRGB proxy target untested; test-only capture readback | `docs/benchmarks/2026-12-10-t108-postdraw-flag/`; T-108 |
| Live in-process Vulkan replacement | Validated with one 20MTD draw | `vultra_live_render.dll` loaded inside the game process renders the captured snapshot (not current game state); the proxy gates the live checksum against the captured RTV and only skips on success. Normal live checksum exactly matches the offline Vulkan checksum (`0xd3bee66eb0f86325`). A magenta-texture live control (`VULTRA_LIVE_RENDER_CONTROL=1`) matches the offline modified render (`0x7da76a5755f46b25`) and changes Present samples from (35,31,32) to (35,0,32). T-133 adds external DXBC shaders (`VULTRA_LIVE_RENDER_EXTERNAL=1` + `VULTRA_LIVE_RENDER_SHADER_DIR`): the in-game proxy logged `status=ok`, GPU checksum `253801eb...`, `validation-errors=0`, `translator=external-backend`, `external=verified` and `denorm-fallback=1`, while the ABI harness full readback matched `rtv_after.bin` with 0 mismatched bytes. External mode fails closed: it requires ABI 3 plus translator/validation exports at load and verifies the backend after both shared and pixel renders; missing-shader-dir and stale ABI 3 DLL controls skip no draws. CPU readback + D3D11 upload or shared texture, still a snapshot; one draw; reviews T-100/T-133 |
| Shared-texture live upload | Validated with one 20MTD draw on the RTX 5060 | `VULTRA_LIVE_RENDER_SHARED=1` + helper ABI 3; proxy creates a keyed-mutex shared texture, helper imports it and renders the captured draw into it, computes a GPU checksum, and the proxy GPU-copies it to the game RTV. Normal GPU checksum `253801eb904e01153e44ac6396e10102` matches the CPU reference; magenta control `0a4179920aa445ddfc11de1171c3b61d` reaches Present. Only 16 checksum bytes are read back; the ABI-3 full-frame readback is gone
(the ABI-2 fallback still reads back). Captured resources are still host-uploaded and the 16-byte gate readback remains, so literal zero-readback is T-107. Requires `VK_KHR_external_memory_win32` + `VK_KHR_win32_keyed_mutex`; same-adapter, one draw |
| Live-shared harness | Validated on all three GPUs | `--translation-live-shared --draw-capture-dir <dir> --gpus <dxgi-index>` creates a typeless keyed-mutex texture, calls ABI 3, reads the shared allocation back, compares with `rtv_after.bin`, checks the CPU/GPU checksum, and rejects invalid capture/format/extent/handle/LUID inputs plus a real keyed-mutex timeout and a cross-adapter LUID. All three GPUs: `mismatched_bytes=0`, `max_delta=0`, exact checksums; magenta mismatch detected; query-timeout/device-loss injection out of scope |
| DXGI adapter enumeration | Validated read-only | Four adapters (3 hardware + Basic Render Driver) with vendor/device IDs, LUIDs and VRAM; no D3D device or swapchain |
| D3D11/D3D12/OpenGL feature levels | Validated opt-in | D3D11 hardware 11_1; D3D12 max 12_2; OpenGL 4.6.0 NVIDIA 621.47 on RTX 5060; devices/context released; no rendering |
| Distributed presentation | Validated on this machine | One distributed frame composed on the host, uploaded to a Win32 Vulkan swapchain on the RTX 5060, read back exactly and presented; single-GPU fallback validated. One-shot probe, not a game loop |
| Continuous presentation loop | Validated on this machine | 60 frames at a 30 fps target (27.0 measured), every frame readback-validated, 2 explicit recreations; 60 fps 640x360 sample (52.5 fps, 52-60 variance); resize/fallback reports archived. Work/paced timing separate; resized frames unvalidated. Synthetic probe, not a game loop |

The 2-GPU 4K/full-suite and 3-GPU quick configurations validate correctness but
are **not performance endorsements**: the RTX 3050's current PCIe link and the
integrated GPU's lower throughput limit end-to-end speedup. See `BENCHMARKS.md`
and `KNOWN_ISSUES.md` K-013. The owner reports a pending external hardware fix;
all affected numbers must be re-measured afterwards.

## Games

No game-specific compatibility profile is claimed. The library supports manually
adding an executable; the launcher launches it unmodified with no injection,
hooking, DLL replacement or translation layer. The optional performance overlay
is a separate topmost launcher-owned window: it reads the last benchmark report
and standard Windows CPU/RAM counters, not game frames, and never attaches to a
game process. The separate opt-in
`--translation-game-capture` probe does stage app-local proxy DLLs beside a
game executable and removes them afterwards; it is not used by the launcher and
does not provide translation. The shader-extraction probe has inventoried
D3D11 DXBC from eight titles across Unity, GameMaker and Source 2. One captured
20 Minutes Till Dawn VS/PS pair has been hand-translated and validated against
its DXBC reference using identity matrices and a harness draw. A separate
capture/replay path now records one real 20MTD menu `DrawIndexed` with its
geometry, UBOs, texture, sampler and blend state, replays it through Vulkan and
matches the captured D3D11 RTV exactly. A precomputed replacement mode uploads
that RTV and skips the one draw. A live mode loads `vultra_live_render.dll`
inside the game process, renders the draw on Vulkan and uploads the pixels
before skipping; the normal live checksum matches the offline Vulkan result, and
a magenta-texture live control changes the Present. Both modes are one-draw
diagnostics, not general game compatibility or shared-texture/GPU interop. The
independent reviews accepted the replay and the one-draw replacement as
experimental. T-095 adds deferred-context capture with per-vtable originals and
synthetic Finish/Execute association evidence; it is accepted as experimental
but has no real-game or Vulkan-replay evidence (review
`docs/reviews/2026-12-09-agent-10-deferred-context-t095.md`). T-100 covers the
live mode. The rest of the bytecode has not been
translated or rendered by Vultra. The captured DXBC is supplied externally and
is not embedded. Direct launch was
refused by Fallout 4 and Dying Light (exit 53), and Generation Zero/Turbo
Overkill produced no inventory; this is a launch-path limitation, not a
compatibility result. Automatic Steam/GOG/Epic library scanning is not
implemented. Games therefore run with their native graphics stack and are
outside Vultra's distributed-rendering path.

## Runtime requirements

- Windows 10/11 x64.
- A Vulkan 1.1+ capable GPU and driver (1.3+ recommended).
- Vultra loads the Vulkan loader dynamically: the system loader is used when
  present; otherwise explicit loader/ICD configuration or the development
  bootstrap is required.
- No kernel driver, service, or system graphics modification is installed.
- Benchmark children need `vultra_bench.exe` beside `Vultra.exe`.
- The benchmark harness submits compute on the graphics queue. A device whose
  graphics queue family does not advertise compute is marked unusable until
  split graphics/compute queue-family support is implemented (T-027).

## Compatibility policy

- Protected/anti-cheat games are launched unmodified.
- An explicitly requested single-GPU run (`--single-only`) is valid without
  distributed validation. If multi-GPU is requested but the distributed path
  cannot run, the result is `distributed-skipped`, not a successful fallback
  (ADR-013).
- Every applied optimization must be reversible; no silent settings changes.
- Unknown workloads are treated conservatively and remain on the primary GPU.
- A benchmark being "validated" means output correctness only; performance is
  reported separately and is never inferred from validation.
- Profile `environment` entries are stored but not yet applied when launching a
  game; only the executable and launch arguments are used.
