# Vultra — Handoff

## Current state (2026-12-07)

The first functional milestone is implemented and validated on real hardware,
but it is still an experimental milestone pending a fresh independent review:

1. Persistent documentation and architecture (read `ARCHITECTURE.md`, `DECISIONS.md`).
2. CMake/Ninja Release build with MSVC and Vulkan SDK shader tooling.
3. Dynamic Vulkan bootstrap and enumeration of both GPUs.
4. Deterministic single/multi-GPU compute and render benchmarks with exact
   validation, recorded in `BENCHMARKS.md` and `docs/benchmarks/`. A 3-GPU
   cross-vendor quick run (2 NVIDIA + AMD integrated) also validates exactly.
5. Native Win32/Direct2D launcher MVP: GPU dashboard, benchmark runner, manual
   game profiles, settings, activity log.
6. 79 unit tests passing; child-process benchmark isolation.
7. Agent 10 completed five review passes. The first gave conditional approval;
   the follow-up found one High and several Medium issues; later passes reduced
   the findings to Low/documentation items. The fifth pass found no
   Critical/High/Medium issues and accepted the milestone as independently
   reviewed with conditional experimental acceptance. It is not production
   approved.
8. The Bridge transfer probe was reviewed separately and merged to main:
   T-036 rejected the initial invalid cross-device `OPAQUE_WIN32` usage, and
   T-038 conditionally accepted the corrected same-device probe. All three GPUs
   validate same-device import with no VUID errors.
9. T-037 implements and measures the valid cross-device fallback:
   `--bridge-host` performs source GPU readback -> host copy -> destination GPU
   upload with exact content verification. Four directions validate; median
   rates are about 2,400-2,720 MiB/s, with one 315 MiB/s RTX 3050 outlier. This
   is not a peer-to-peer path. Accepted as experimental after the T-041
   follow-up; Low residuals are documented.
10. T-040 implements a direct shared-host path: `--bridge-host-memory` imports
    one aligned host allocation into two physical devices with
    `VK_EXT_external_memory_host`, writes it from the source GPU and reads it
    from the destination GPU with no CPU copy. Four directions validate at a
    median 4,012-4,164 MiB/s, with an observed 2,680-6,391 MiB/s range. It is
    still not peer-to-peer. Accepted as experimental after T-043.
11. T-042 adds a D3D12-only cross-adapter shared-texture probe:
    `--bridge-peer-d3d12` creates a shared row-major Texture2D, opens it on the
    destination adapter, copies buffer -> texture -> buffer and verifies the
    readback. Six directions are content-exact with zero D3D12 debug errors;
    median rates are 1,544-4,068 MiB/s. Cross-adapter resources are
    system-memory-backed, not peer VRAM. Accepted as experimental after T-044;
    launcher integration is not implemented.
12. T-045 adds `--bridge-peer-vram`: CUDA reports no peer access in both
    directions between the RTX 5060 and RTX 3050; `nvidia-smi topo -m` shows a
    PHB topology with no NVLink; the AMD integrated GPU has no CUDA device.
    No true peer-VRAM transfer is possible on this machine. The `cuMemcpyPeer`
    exact-readback path is implemented but untested here. Accepted as a
    negative capability result.
13. T-047 adds `--translation-probe`: read-only detection of the system D3D11,
    DXGI, D3D12 and OpenGL DLLs, versions and creation entry points. All are
    available on this machine. It performs no hooking, injection, DLL
    replacement or device creation.
14. T-048 adds `vultra_d3d11_proxy.dll` and
    `--translation-passthrough`. The proxy is staged in a temp directory as
    `d3d11.dll`, loaded explicitly, and forwards device creation to System32.
    Direct and proxied creation both succeed at feature level 11_1 and the
    export addresses differ. This is forwarding only: no DXGI proxy, shader
    translation, launcher activation or game integration. System32 is never
    modified.
15. T-050 adds `--translation-present`: a 256x256 windowed swapchain is
    created, cleared, read back and presented once through both the direct and
    proxied paths. Both succeed at 11_1 and the readback checksums match. The
    probe requires an interactive desktop and briefly shows a small window. It
    is still pass-through, not translation; no shader or scene is involved.
16. T-051 adds `--translation-adapters`: read-only DXGI adapter enumeration.
    It reports four adapters on this machine (RTX 3050, RTX 5060, AMD Radeon
    integrated, Microsoft Basic Render Driver) with LUIDs and VRAM. It creates
    no D3D device or swapchain. Feature-level probing is the separate opt-in
    `--translation-features` mode (T-052).
17. T-049 review fixes: the proxy uses `InitOnceExecuteOnce` for thread-safe
    System32 loading and is statically linked; both probes use a shared
    `StagedProxy` helper with an exclusive unique temp directory, reparse-point
    rejection and checked cleanup; `Present` requires `S_OK`; the windowed
    report records readback HRESULTs and swapchain details. T-054 accepted the
    DXGI probe; its Low LUID/coverage/CLI fixes are applied. T-055 follow-up
    verified the pass-through fixes; only Low residuals remain (cached System32
    module lifetime, limited stage-failure tests).
18. T-052 adds `--translation-features`: opt-in D3D11 device, D3D12 device and
    OpenGL context creation with feature-level/version reporting. On this
    machine: D3D11 hardware 11_1, D3D12 max 12_2, OpenGL 4.6.0 NVIDIA 621.47.
    It does not render or touch a game. T-056/T-057 review accepted the probe
    as opt-in with no Critical/High/Medium findings; Low residuals fixed.
19. T-011 adds `--present-distributed`: one distributed render is composed,
    uploaded and presented through a Win32 Vulkan swapchain; readback matched
    exactly, a validation-layer run is clean, and the single-GPU fallback
    presented successfully. This is a one-shot probe, not a game presentation
    loop. T-058/T-059 review accepted the probe as experimental with no
    Critical/High/Medium findings; Low residuals fixed.
20. T-060 adds `--present-loop`: a persistent window/swapchain presents an
    animated validated base frame at a target FPS with frame pacing,
    explicit/out-of-date/resize swapchain recreation, separate work/paced
    timing, and per-frame readback validation. It is still a synthetic probe,
    not a game loop. T-061/T-062 review accepted the probe as experimental with
    no Critical/High/Medium findings; Low docs cleaned up.
21. T-063 adds `--translation-sample`: HLSL is compiled at runtime, a
    vertex/pixel pipeline draws a fullscreen triangle, the backbuffer is read
    back and verified, and one frame is presented through both System32 and the
    staged proxy. Checksums match (`0x3e909f32e8ba2325`) at 11_1. It proves the
    proxy forwards creation to a real device on which a render pipeline works,
    but remains pass-through, not translation; no game is involved. T-064 review
    accepted the sample as an experimental probe after M1-M3/L1-L4 fixes, with
    no Critical/High/Medium findings.
22. T-065 adds `--translation-swapchain`: the proxy now wraps the
    `IDXGISwapChain` returned by `D3D11CreateDeviceAndSwapChain` and counts
    `Present`/`ResizeBuffers` calls. The probe draws and presents three frames,
    resizes to 320x240, presents two more, reads back the first and resized
    frames within one UNORM step, and requires five presents, one resize and
    matching direct/proxy checksums. Newer interfaces and `dxgi.dll` factory
    swapchains bypass the wrapper entirely with a different COM identity, and
    the proxy must stay loaded while a wrapper exists. T-066 review accepted the
    swapchain wrapper as experimental.
23. T-067 extends the wrapper to `IDXGISwapChain1` and adds
    `--translation-present1`: the same five-frame/one-resize sequence uses
    `Present1`, with separate `present1_*` counters, readback within one UNORM
    step and matching checksums. `IDXGISwapChain2`/3/4 and `dxgi.dll` factory
    swapchains still bypass the wrapper. T-068 review accepted it as an
    experimental probe; L1-L9 cleanups applied.
24. T-069 adds a staged `dxgi.dll` proxy and `--translation-dxgi-factory`:
    `CreateDXGIFactory*` is forwarded and the returned `IDXGIFactory2` wraps
    `CreateSwapChainForHwnd`, so the created swapchain counts `Present1` and
    `ResizeBuffers`. The probe creates a D3D11 device without a swapchain, gets
    the factory through the proxy, presents five frames across one resize with
    matching checksums, and requires one wrapped swapchain/5 `Present1`/1
    resize. `IDXGIFactory3`+ and system-wide replacement are not attempted.
    T-070 review accepted the DXGI factory probe as experimental.
25. T-071 adds `vultra_d3d11_app.exe`, a standalone D3D11 app with no Vultra
    code, and `--translation-app-capture`. The harness runs the app alone and
    with the staged proxies named `d3d11.dll`/`dxgi.dll`; the proxy writes one
    line per Present1 with the backbuffer checksum. Five 256x256 BGRA frames
    with checksum `0x3e909f32e8ba2325` and clean exit codes are required. This
    is a synthetic test app, not a game. T-072 review accepted it as an
    experimental probe after the Present1-failure exit code, non-ASCII path and
    documentation fixes.
26. T-073 adds `--translation-game-capture --game-exe <path> [--game-args]`.
    It stages the proxies beside a real game, launches it, waits for captured
    frames, terminates it, removes the proxies and validates frame count,
    consistent extent/format, distinct checksums and no capture errors. R.E.P.O.
    was captured at 1280x720 with 39 distinct frames using `-force-d3d11`; the
    proxies were removed afterwards. Validation is structural, not a
    reference-image comparison; no DRM/anti-cheat bypass is involved. T-074
    review accepted it as an experimental probe after the Job Object,
    stale-proxy recovery, termination and reporting fixes.
27. T-075 adds `--translation-shader`: a staged `d3dcompiler_47.dll` proxy
    captures the standalone app's HLSL source and DXBC blobs. The probe
    compiles the captured HLSL to SPIR-V with dxc, validates it with required
    spirv-val (Vulkan 1.0 target), and renders it offscreen on Vulkan with
    optional `--validation`; the translated render is compared pixel-by-pixel
    against the raw D3D11 reference frame and matches exactly. T-076 accepted
    the shader prototype; T-078 accepted the translated-render comparison after
    exact-match and capture-hardening fixes. Still a one-scene offscreen
    prototype, not an in-process replacement or a game translation path.
28. T-079/T-083 add `--translation-game-shaders`: the staged `d3d11.dll` proxy
    wraps the game's base `ID3D11Device` and records successful `Create*Shader`
    DXBC when `VULTRA_DXBC_CAPTURE_DIR` is set. Eight titles produced validated,
    hash-checked inventories scoped to the capture window (Unity, GameMaker,
    Source 2); R.E.P.O. yielded
    110 creation calls, 77 distinct blobs, 164108 call-summed / 135496 unique
    bytes, inventory `0x8ac3bf566e8afe07`. Shader mode succeeds on the
    validated inventory even when `frame_capture_ok=false`. Inventory only: no
    game shader was translated or rendered. `ID3D11Device1`+,
    `IDXGISwapChain::GetDevice` and the real context's `GetDevice` bypass the
    wrapper. T-081 review accepted after inventory completeness/parser coverage
    and Low honesty fixes.
29. T-080 adds `--translation-render-present`: the T-077 synthetic scene is
    presented through Vultra's Vulkan presenter after the exact D3D11
    comparison. The swapchain readback is validated; with a BGRA swapchain its
    checksum equals the D3D11 reference `0x3e909f32e8ba2325`
    (`present_reference_checksum_match=true`). The window is titled "Vultra
    translated frame". Presentation is opt-in, so `--translation-shader` opens
    no presenter window (the captured app still shows its own); this is still
    one synthetic scene, not a game or distributed presentation path. T-082
    review accepted after the format-dependent checksum wording and diagnostics
    fixes.
30. T-083's multi-game run: 8/12 direct-launch attempts yielded validated
    inventories; Fallout 4 and Dying Light exited 53, Generation Zero ran
    without capture and was force-terminated, and Turbo Overkill crashed with
    the staged proxies. The
    harness now terminates same-directory processes created by the run (with a
    five-second sweep when no output appears) so Steam/launcher relaunches do
    not outlive it. No compatibility claim is made.
31. Probe launches target the largest non-primary display: game windows are
    moved into its work area when a normal top-level window is found, the
    standalone app starts with secondary-display coordinates, and
    `--translation-render-present` centers its window there. Games that render
    through hidden/owned windows cannot be visibly placed. Reports record
    `secondary_display_found`, `game_window_on_secondary` /
    `window_on_secondary` and the window rectangle. The current secondary is
    1280x800 at (0,1080); if its mode changes, the same non-primary selection
    follows it.
32. T-086/T-088 translate the captured 20 Minutes Till Dawn VS/PS pair.
    `shader_2_vs.dxbc` (`vs_4_0`, 636 bytes, `0x9a2a922d7dd90590`,
    POSITION/COLOR, CB0[4]/CB1[21]) and `shader_3_ps.dxbc` (`ps_4_0`, 244
    bytes, `0x391092b7a0b9817f`) are loaded unchanged by the D3D11 reference
    app with identity CB0/CB1. Vulkan uses `game_matrix.vert` +
    `game_passthrough.frag`, a 400-byte matrix UBO and the same vertices.
    Output matches exactly (`max_delta=0`, reference `0x7e74e026bf3a2325`,
    rendered `0xca838611e1922325`). A halved-triangle VS control produced
    reference `0xd6bc8e2e1de61525`, `max_delta=76`. The draw, matrices and
    resources are still harness-controlled; no game draw/frame, and captured
    DXBC is not embedded. T-087 accepted the PS prototype; T-089 accepted the
    VS+PS translation as experimental after evidence/docs/UBO-test fixes.
33. T-090 adds opt-in draw interception via `VULTRA_DRAW_CAPTURE`:
    `Draw`, `DrawIndexed`, instanced and indirect entry points log VS/PS
    hashes, layout, vertex/index buffers, stride, format, topology and viewport.
    The runtime restores draw vtable slots, so the proxy re-patches them from
    `VSSetShader`/`IASetVertexBuffers`/`OMSetRenderTargets`; after this, 20MTD's
    menu produces 1,000 immediate draws. Aperture Desk Job still exposes only
    two immediate draws. Metadata only (K-047).
34. T-091 captures one full 20MTD menu `DrawIndexed` with `VULTRA_DRAW_FULL_DIR`
    + `VULTRA_DRAW_FULL_INDEX=1`: VB/IB contents, input layout, VS CB0-2, 4x4
    RGBA8 texture, sampler, blend state and 1920x1080 RTV before/after.
    `vultra_bench --translation-draw-replay --draw-capture-dir <dir>` starts
    Vulkan from RTV-before, runs `unity_sprite.vert/frag`, and matches
    RTV-after byte-for-byte (`max_delta=0`, checksum `0xd3bee66eb0f86325`);
    a magenta-PS control mismatches all 2,073,600 pixels (`max_delta=223`), a
    texture-perturbation control with the main PS also mismatches all pixels
    (`max_delta=31`), and a UBO-perturbation control with the main shaders
    mismatches exactly half the frame (`max_delta=255`), proving the captured
    texture and vertex constants are used. Validation layer enabled. This is
    offline replay only; the game draw is still executed, nothing is written
    back, and no game frame is presented through Vultra (T-092, K-048).
35. T-093 independently reviewed T-091 and accepted the immediate-context 20MTD
    replay as experimental, with no Critical finding. H1 (shared originals
    across immediate/deferred vtables) was fixed by making hooks immediate-only
    and removing device/deferred hook installation; the deferred staging path
    is now an uninstalled prototype for T-095. M1 added
    `scripts/verify-cleanup.ps1` and a fresh capture/cleanup check; M2 demoted
    deferred capture in the docs. L1-L6 fixed evidence wording, control
    semantics, parser rejections, the readback barrier, a parser test and the
    Device1-shader-hash note. Review and follow-up:
    `docs/reviews/2026-12-07-agent-10-game-draw-replay.md` and
    `...-followup.md`. Deferred capture is not accepted.
36. T-092 adds precomputed-output in-process replacement:
    `VULTRA_DRAW_REPLACE_DIR/INDEX` uploads the validated `rtv_after.bin` into
    the bound D3D11 RTV and skips one immediate `DrawIndexed`
    (`replace-upload`, `replace-skip`), after verifying draw args, VS/PS hashes
    and a single full-target mip-0/slice-0 RTV (`VULTRA_DXBC_CAPTURE_DIR`
    required). The normal Present comparison is non-diagnostic because the
    game's own fade is identical; the magenta control (6,220,800 bytes/max 223)
    and a distinct-image normal-file probe (cyan top/magenta bottom, 99.55%
    Present match, 9,373 spinner pixels) are the proof. This is not live
    in-game Vulkan and covers one single-sample full-target draw. T-097 accepted
    as experimental; remaining Low items T-099. Evidence:
    `docs/benchmarks/2026-12-07-translation-game-draw-replacement.*` (K-049).
37. T-097 independently reviewed T-092 and accepted the one-draw precomputed
    substitution as experimental, no Critical. H1 (normal Present comparison
    non-diagnostic) was addressed by explicit docs plus a distinct-image
    normal-file probe (cyan top/magenta bottom, 99.55% Present match, 9,373
    spinner pixels). M1 RTV mip/array/view checks, M2 MRT rejection, M3
    full-target viewport requirement and M4 cleanup recursion/marker/raw-skip
    were fixed. Remaining Low items are T-099; live Vulkan/shared texture is
    T-098. Review: `docs/reviews/2026-12-07-agent-10-game-draw-replacement.md`;
    follow-up: `...-replacement-followup.md`.
38. T-098 adds live in-process Vulkan replacement. With `VULTRA_LIVE_RENDER=1`
    and `VULTRA_LIVE_RENDERER=<build>\vultra_live_render.dll`, the proxy loads
    the helper into the game process; it renders the captured snapshot (not
    current game state) on Vulkan and returns pixels. The proxy gates the live
    checksum against the captured RTV; a mismatch or failure runs the real draw.
    On success it uploads via D3D11 staging + CopyResource and skips. Normal
    live checksum `0xd3bee66eb0f86325` matches offline; magenta-texture live
    control (`VULTRA_LIVE_RENDER_CONTROL=1`) `0x7da76a5755f46b25` matches the
    offline modified render and changes Present samples from (35,31,32) to
    (35,0,32). CPU readback + upload, not shared-texture/GPU interop or state
    translation; one draw; review T-100 accepted experimental. Evidence:
    `docs/benchmarks/2026-12-07-translation-game-live-render.*`; K-050.
39. T-101 adds `--bridge-d3d11-texture`. It creates a D3D11 `Texture2D` with
    `SHARED_NTHANDLE` + keyed mutex, imports it into Vulkan with
    `VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT`, clears it on Vulkan and
    reads the same allocation through D3D11 staging. Byte-exact on the RTX 5060,
    RTX 3050 and AMD iGPU (`mismatched_pixels=0`); same-adapter only, probe only.
    The live renderer still uses CPU readback; integration is T-103. Review
    `docs/reviews/2026-12-07-agent-10-shared-texture.md` accepted it, no
    Critical/High; L1/L2/L4/L5/L8/L9 and the keyed-mutex retry/used reporting
    fixed, remaining Low items T-104. Evidence:
40. T-103 adds the shared-texture live upload. With `VULTRA_LIVE_RENDER_SHARED=1`
    and helper ABI 2, the proxy creates a keyed-mutex D3D11 shared texture, the
    helper imports it as `D3D11_TEXTURE` on the matching LUID and renders the
    captured draw into it, and the proxy GPU-copies it to the game RTV. Normal
    checksum `0xd3bee66eb0f86325`; magenta control `0x7da76a5755f46b25` reaches
    Present (`(35,31,32)`→`(35,0,32)`); magenta without control falls back
    without uploading. The helper still reads the frame back for the checksum,
    so this is not zero-readback (T-105). One same-adapter 1920x1080 RGBA8 draw.
    Evidence: `docs/benchmarks/2026-12-07-translation-game-live-shared.*`;
    K-052. Review `docs/reviews/2026-12-07-agent-10-game-live-shared.md`
    conditionally accepted the partial, no Critical/High; M1/M2/M3/M5 and the
    typeless-27/28 part of M6 fixed, M4 tracked as T-106.
41. T-105 adds helper ABI 3 GPU checksum. `VultraLiveRenderSharedGpu` copies the
    rendered image to a device-local buffer, runs `image_checksum.comp` (four
    32-bit sums), and reads back only 16 bytes; the proxy computes the same
    reduction over `rtv_after.bin`. Normal GPU checksum
    `253801eb904e01153e44ac6396e10102` matches CPU exact; magenta control
    reaches Present; mismatch falls back. No full-frame readback in the ABI-3
    path (ABI 2 fallback still reads back); the 16-byte gate readback and
    captured-resource host uploads remain, so literal zero-readback is T-107. Evidence:
    `docs/benchmarks/2026-12-07-translation-game-live-gpu-checksum.*`.
42. T-106 adds `vultra_bench --translation-live-shared --draw-capture-dir <dir>
    --gpus <dxgi-index>`. It creates an out-of-game 1920x1080 typeless
    keyed-mutex D3D11 texture, loads the helper, calls ABI 3, reads the shared
    allocation back, compares it byte-for-byte with `rtv_after.bin`, checks the
    GPU checksum against the CPU reduction, and rejects invalid
    capture/format/extent/handle/LUID inputs plus a real keyed-mutex timeout and
    a valid cross-adapter LUID. It records the Vulkan GPU/validation state and
    propagates `--validation`. Exact on RTX 5060, RTX 3050 and AMD iGPU; magenta
    mismatch detected; query/device-loss injection remains out of scope.
    Evidence: `docs/benchmarks/2026-12-07-live-shared-harness.*`.

## How to resume

1. Read `PROJECT_STATE.md`, `ROADMAP.md`, `TASKS.md`, `KNOWN_ISSUES.md`, `BENCHMARKS.md`.
2. Build:
   ```powershell
   powershell -ExecutionPolicy Bypass -File .\scripts\build.ps1 -Configuration Release
   ```
3. Run tests:
   ```powershell
   .\build\bin\vultra_tests.exe
   ```
   `ctest` is not on `PATH` by default; use the CMake-bundled copy:
   ```powershell
   & "C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe" --test-dir .\build --output-on-failure -C Release
   ```
4. Verify GPUs and run benchmarks:
   ```powershell
   .\build\bin\vultra_bench.exe --list-gpus
   .\build\bin\vultra_bench.exe --bridge-host --gpus 1,2 --iterations 5 --validation
   .\build\bin\vultra_bench.exe --bridge-host-memory --gpus 1,2 --iterations 5 --validation
   .\build\bin\vultra_bench.exe --bridge-peer-d3d12 --gpus 1,2 --iterations 5 --validation
   .\build\bin\vultra_bench.exe --bridge-peer-vram --gpus 1,0 --iterations 5
   .\build\bin\vultra_bench.exe --translation-probe
   .\build\bin\vultra_bench.exe --translation-passthrough
   .\build\bin\vultra_bench.exe --translation-present
   .\build\bin\vultra_bench.exe --translation-shader --validation
   .\build\bin\vultra_bench.exe --translation-game-shader --game-ps-dxbc <captured.dxbc> --validation
   .\build\bin\vultra_bench.exe --translation-render-present --validation
   .\build\bin\vultra_bench.exe --translation-game-shaders --game-exe <REPO.exe> --game-args "-force-d3d11"
   .\build\bin\vultra_bench.exe --translation-adapters
   .\build\bin\vultra_bench.exe --translation-features
   .\build\bin\vultra_bench.exe --present-distributed
   .\build\bin\vultra_bench.exe --present-loop --frames 60 --fps 30 --recreate-every 20
   .\build\bin\vultra_bench.exe --benchmark all --quick
   .\build\bin\vultra_bench.exe --benchmark all --width 3840 --height 2160 --iterations 5
   ```
   The full defaults are 128 compute passes, 32 render passes and 48 layers.
   Use `--compute-passes` / `--render-passes` to override them independently.
   A requested distributed run that cannot execute now exits 3 and writes
   `status=distributed-skipped`; `--single-only` is the explicit opt-out.
5. Launch the UI:
   ```powershell
   .\build\bin\Vultra.exe
   ```

Reports without `--json` land in `%LOCALAPPDATA%\Vultra\benchmarks\`; the
launcher auto-loads the newest `benchmark-*.json`, `bridge-host-*.json` and
`bridge-host-memory-*.json`. Logs are in `%LOCALAPPDATA%\Vultra\logs\`.

## Environment caveats

- The machine lacks a system Vulkan loader. Vultra locates the NVIDIA
  DriverStore loader and `nv-vk64.json` for its own process. If the driver
  updates, the path changes; the code searches by pattern. Override the loader
  with `VULTRA_VULKAN_LOADER`; the ICD can be overridden with `VK_DRIVER_FILES`
  or `VK_ICD_FILENAMES`.
- MSVC and CMake are not on `PATH`; `scripts/build.ps1` imports `vcvars64.bat`
  and uses the CMake bundled with Visual Studio.
- Vulkan SDK is at `C:\VulkanSDK\1.4.363.0`; `VULKAN_SDK` is set.
- The RTX 3050 currently links at PCIe 1.0 x4 at idle (max 4.0 x16). The machine
  owner has identified an external fix. Multi-GPU readback is dominated by this
  link; see `BENCHMARKS.md` before judging distributed performance.

## Presentation (T-011/T-060) - implemented

`vultra_bench --present-distributed` presents one host-composed distributed
frame through a Win32 Vulkan swapchain and validates the readback.
`vultra_bench --present-loop` keeps the swapchain alive, presents an animated
base frame at a target FPS, recreates on explicit/out-of-date/resize events,
and validates each frame by readback when the extent matches. Both have a
single-GPU fallback.

Next steps for presentation:
1. Intercept and present a real game's swapchain instead of a synthetic frame.
2. Present directly from GPU-composed tiles where possible instead of a host
   round-trip.
3. Optimize the 60 fps path (readback synchronization currently limits
   throughput) and handle DPI/close/minimize polish.
4. Add temporal/presentation-order handling before any AFR work.
5. Keep the single-GPU/native fallback and record it explicitly.

## Priorities for next session

1. The same-device Bridge probe, host-staged baseline (T-037),
   shared-host-memory baseline (T-040) and D3D12 cross-adapter probe (T-042)
   are implemented. `OPAQUE_WIN32` is same-physical-device only; do not attempt
   cross-device `OPAQUE_WIN32` imports. D3D12 cross-adapter resources are
   system-memory-backed, not peer VRAM. Accepted as experimental after T-044.
   T-045 CUDA peer-VRAM probe reports no peer access and no NVLink on this
   machine; true peer VRAM requires different hardware.
2. Continue the translation/interception milestone. T-090/T-091 now intercept
   real draws and replay one captured 20MTD draw exactly through Vulkan. The
   next concrete step is T-092: upload the Vulkan replay result to the game's
   D3D11 RTV and skip the captured draw for one frame, then compare the game's
   next Present against a reference run. Do not skip depth/state-dependent draws
   without a dependency check. No anti-cheat bypass.
3. Keep T-028/T-024 automated coverage on the backlog.
4. T-016 adds the transfer-aware cost model, target policies and
   confirmation/cooldown hysteresis with a measured-calibration CLI and
   evidence. The remaining step is T-016a: wire it into the distributed
   benchmark planner and then the runtime, using measured per-GPU transfer
   calibration.
5. T-011/T-060 present one frame and a continuous synthetic loop through a
   Vulkan swapchain. Review the loop fixes (T-062), then move toward game
   swapchain interception and direct GPU composition.
6. Make the translation-distribution decision (new ADR) before Phase 3 code.
7. Add automated launcher smoke tests, CLI/report regression tests and report
   history (T-024/T-025/T-028).
8. Support split graphics/compute queue families or keep the conservative
   restriction documented (T-027).
9. Expand draw replay coverage beyond the visible BC1/MSAA sprite, resolved
   POSITION/COLOR draw and depth-tested background (T-094: real-game MRT,
   stencil change, instancing, indirect, multiple games). T-095 now implements
   per-vtable original tables, deferred constant-buffer/full-blend capture and
   Finish/Execute association with a synthetic end-to-end probe; remaining work
   is real-game deferred evidence, deferred instanced/indirect capture, depth
   readback and Vulkan replay. Independent review of the replay/VGIR work is
   T-111.

## Session limits

This is a long-running project. Commit after each coherent milestone and update
this file so another session can resume without reading the entire repository.
