# Vultra - Task Board

Updated: 2026-12-07, after the D3D11/Vulkan shared-texture probe (T-101).

## In progress
No active implementation task. Next candidates: integrate the validated shared
texture into the live renderer to remove CPU readback (T-103), remaining
live-helper Low items (T-102), deferred capture (T-095) and broader replay
coverage (T-094).

## Completed
| ID | Task | Evidence |
|----|------|----------|
| T-000 | Repository/environment inspection | PROJECT_STATE.md, RESEARCH.md |
| T-001 | Phase 0 docs and build infrastructure | Root docs; `scripts/build.ps1`; Release build passes |
| T-002 | Vulkan foundation + GPU enumeration | `docs/benchmarks/2026-12-06-gpu-enumeration-post-review.json` |
| T-003 | Deterministic compute benchmark (single/multi) | 4K + 1080p reports; byte-exact validation |
| T-004 | Distributed render benchmark (SFR tiles) | 4K + 1080p reports; 0 mismatched pixels |
| T-005 | Launcher MVP (Win32/D2D) | `docs/evidence/launcher-benchmark-run-2026-12-06.png`; child-process benchmark runs from the Dashboard button |
| T-006 | Unit tests (JSON, scheduler, checksum, config) | 44/44 pass, CTest 1/1 |
| T-007 | Research report: multi-GPU fundamentals | `docs/research/MULTIGPU_RESEARCH.md` |
| T-008 | Translation integration research | `docs/research/TRANSLATION_INTEGRATION.md` |
| T-009 | Independent review of milestone 1 | `docs/reviews/2026-12-06-agent-10-initial-milestone.md`; conditional approval, fixes applied |
| T-026 | Follow-up independent review of the first fix pass | `docs/reviews/2026-12-06-agent-10-follow-up.md`; one High and seven Medium findings, fixes applied |
| T-029 | Third independent review | `docs/reviews/2026-12-06-agent-10-third.md`; no Critical/High, one Medium residual, fixes applied |
| T-030 | Bridge capability probe | `docs/benchmarks/2026-12-06-bridge-capabilities.json`; read-only external-memory/semaphore query, no transfer |
| T-031 | Address third-review residual findings | Participation/tile accuracy, list-snapshot exit code, PCI ordering, profile case collisions, legacy unknown state, config limits, docs; 15/15 tests |
| T-032 | Fourth independent review | `docs/reviews/2026-12-06-agent-10-fourth.md`; no Critical/High, T3-5 launcher participation residual, fixes applied |
| T-033 | Fifth independent review | `docs/reviews/2026-12-06-agent-10-fifth.md`; no Critical/High/Medium, Low residuals fixed, conditional experimental acceptance |
| T-034 | Bridge same-device export/import probe | All three GPUs validate same-device import with validation enabled; CPU baseline measured; reports in `docs/benchmarks/2026-12-06-bridge-transfer-*-same-device.json` |
| T-036 | Independent review of initial Bridge transfer probe | `docs/reviews/2026-12-06-agent-10-bridge-transfer.md`; rejected invalid opaque-handle usage and cross-device attempts; fixes applied |
| T-038 | Follow-up review of corrected same-device probe | Same review record; conditional experimental acceptance after VUID-clean same-device runs |
| T-039 | Merge corrected same-device Bridge probe into main | `2aeb8a0`; main build and 17/17 tests verified; reports in `docs/benchmarks/2026-12-06-bridge-transfer-*-same-device.json` |
| T-037 | Host-staged cross-device transfer baseline | `--bridge-host`; 4 MiB source readback -> host copy -> destination upload; four directions content-exact with validation enabled; three runs per direction archived in `docs/benchmarks/2026-12-06-host-bridge-*.json`; 22/22 tests; accepted as experimental after T-041. |
| T-041 | Follow-up review of host bridge fixes | `docs/reviews/2026-12-06-agent-10-host-bridge.md`; accepted as experimental, no Critical/High/Medium findings; Low residuals documented |
| T-040 | Shared-host-memory cross-device transfer baseline | `--bridge-host-memory`; `VK_EXT_external_memory_host` imports one aligned host allocation into two physical devices; four directions content-exact; median 4,012-4,164 MiB/s; reports in `docs/benchmarks/2026-12-06-shared-host-memory-*.json`; accepted as experimental after T-043 |
| T-043 | Follow-up review of shared-host-memory fixes | `docs/reviews/2026-12-06-agent-10-shared-host-memory.md`; accepted as experimental, no Critical/High/Medium findings; Low residuals documented |
| T-042 | D3D12 cross-adapter shared-texture feasibility probe | `--bridge-peer-d3d12`; six directions content-exact, poison-verified, per-iteration verified, D3D12 debug errors zero; median 1,544-4,068 MiB/s; system-memory-backed, not peer VRAM; reports in `docs/benchmarks/2026-12-06-d3d12-peer-*.json`; accepted as experimental after T-044 |
| T-044 | Independent review of D3D12 cross-adapter probe | `docs/reviews/2026-12-06-agent-10-d3d12-peer.md`; accepted as experimental, no Critical/High/Medium findings; Low residuals documented |
| T-045 | Evaluate true peer-VRAM/vendor P2P transfer | `--bridge-peer-vram`; CUDA reports no peer access in both directions, PHB topology/no NVLink, AMD has no CUDA device; accepted as a negative capability result; report in `docs/benchmarks/2026-12-06-peer-vram.json`; review in `docs/reviews/2026-12-06-agent-10-peer-vram.md` |
| T-046 | Translation/interception milestone plan | `docs/research/TRANSLATION_INTERCEPTION_MILESTONE.md`; six phases, safety constraints, acceptance criteria; planning only |
| T-047 | Translation capability probe | `--translation-probe`; D3D11/DXGI/D3D12/OpenGL DLLs available with string version 10.0.26100.9818 (fixed 6.2.26100.9818) and creation entry points resolved; no hooking, injection, DLL replacement, device creation, adapter enumeration or feature-level query; report in `docs/benchmarks/2026-12-06-translation-probe.json`; review in `docs/reviews/2026-12-06-agent-10-translation-probe.md` |
| T-048 | Pass-through D3D11 proxy skeleton | `--translation-passthrough`; proxy staged in a unique exclusive temp directory and loaded explicitly; direct/proxy device creation both succeed at 11_1 hardware; export addresses differ; proxy forwards to System32; checked cleanup; report in `docs/benchmarks/2026-12-06-translation-passthrough.json`; review in `docs/reviews/2026-12-06-agent-10-pass-through.md` |
| T-050 | Windowed D3D11 pass-through probe | `--translation-present`; 256x256 swapchain created, cleared, read back and presented once through direct and proxy paths; both succeed at 11_1 hardware; identical readback checksum; `Present` requires `S_OK`; checked cleanup; report in `docs/benchmarks/2026-12-06-translation-present.json`; review in `docs/reviews/2026-12-06-agent-10-pass-through.md` |
| T-051 | Read-only DXGI adapter enumeration probe | `--translation-adapters`; enumerates 4 DXGI adapters (RTX 3050, RTX 5060, AMD Radeon integrated, Microsoft Basic Render Driver) with vendor/device IDs, LUIDs, VRAM and software/remote flags; no device creation; report in `docs/benchmarks/2026-12-06-translation-adapters.json`; review in `docs/reviews/2026-12-06-agent-10-dxgi-adapters.md` |
| T-053 | Follow-up verification of T-047 fixes | Verified at `e7067c4`/`fcd32f5`; M1/M2/L3-L8 confirmed; two Low notes documented; no Critical/High/Medium findings |
| T-054 | Independent review of the DXGI adapter probe | `docs/reviews/2026-12-06-agent-10-dxgi-adapters.md`; accepted as read-only; Low LUID/coverage/CLI fixes applied |
| T-052 | Opt-in D3D11/D3D12/OpenGL feature-level probe | `--translation-features`; D3D11 hardware 11_1, D3D12 max 12_2, OpenGL 4.6.0 NVIDIA 621.47 on RTX 5060; all contexts released; report in `docs/benchmarks/2026-12-06-translation-features.json`; review in `docs/reviews/2026-12-06-agent-10-feature-probe.md` |
| T-056 | Independent review of the feature-level probe | `docs/reviews/2026-12-06-agent-10-feature-probe.md`; conditional acceptance; M1/M2 and Low fixes applied |
| T-057 | Follow-up verification of T-056 fixes | `docs/reviews/2026-12-06-agent-10-feature-probe.md`; verified success gating, OpenGL cleanup, failure fields and docs; two Low residuals fixed |
| T-011 | Present distributed frames to a Vulkan window | `--present-distributed`; distributed render composed on the host, uploaded and blitted into a Win32 Vulkan swapchain on the reference GPU, readback matches the composed frame exactly, present succeeds; single-GPU fallback validated; validation-clean; report in `docs/benchmarks/2026-12-06-present-distributed.json`; review in `docs/reviews/2026-12-06-agent-10-distributed-presentation.md` |
| T-058 | Independent review of distributed presentation | `docs/reviews/2026-12-06-agent-10-distributed-presentation.md`; conditional acceptance; M1-M3 and Low fixes applied |
| T-059 | Follow-up verification of T-058 fixes | Same review record; verified composed-frame validation, unvalidated outcome, fallback provenance, guards and reports; three Low residuals fixed |
| T-060 | Continuous paced presentation loop | `--present-loop`; persistent window/swapchain, deterministic animated frames, frame pacing, explicit/out-of-date/resize recreation, per-frame readback validation; reports in `docs/benchmarks/2026-12-06-present-loop*.json`; review in `docs/reviews/2026-12-06-agent-10-present-loop.md` |
| T-061 | Independent review of the continuous presentation loop | `docs/reviews/2026-12-06-agent-10-present-loop.md`; conditional acceptance; M1-M4 and Low fixes applied |
| T-062 | Follow-up verification of T-061 fixes | Same review record; accepted as an experimental continuous-presentation probe; no Critical/High/Medium findings; Low docs cleaned up |
| T-063 | Shader-driven D3D11 pass-through sample | `--translation-sample`; runtime HLSL compile, VS/PS pipeline, fullscreen draw, readback within one UNORM step and present through direct and proxied paths; matching checksums `0x3e909f32e8ba2325`; report `docs/benchmarks/2026-12-06-translation-sample.json`; 46 tests |
| T-064 | Independent review of the shader-driven sample | `docs/reviews/2026-12-06-agent-10-shader-sample.md`; conditional then accepted after M1-M3/L1-L4 fixes; no Critical/High/Medium findings; K-032 cross-reference corrected |
| T-065 | D3D11 swapchain interception probe | `--translation-swapchain`; proxy wraps the `IDXGISwapChain` from `D3D11CreateDeviceAndSwapChain`; 5 presents and 1 window/swapchain resize counted; first/resized checksums `0x3e909f32e8ba2325`/`0x428a84fa4e044325`; 53 tests |
| T-066 | Independent review of swapchain interception | `docs/reviews/2026-12-07-agent-10-swapchain-interception.md`; accepted as experimental after M1/M2 and L1-L12 fixes; R1/R2 cleaned up; no Critical/High/Medium findings |
| T-067 | `IDXGISwapChain1`/`Present1` interception probe | `--translation-present1`; 5 Present1 calls/5 `S_OK`, 1 resize, checksums `0x3e909f32e8ba2325`/`0x428a84fa4e044325`; 53 tests |
| T-068 | Independent review of Present1 interception | `docs/reviews/2026-12-07-agent-10-present1.md`; accepted as experimental; L1-L9 fixed; no Critical/High/Medium findings |
| T-069 | DXGI factory/`CreateSwapChainForHwnd` interception probe | `--translation-dxgi-factory`; staged `dxgi.dll` proxy, 5 Present1/1 resize, checksums `0x3e909f32e8ba2325`/`0x428a84fa4e044325`; legacy `CreateDXGIFactory` inherited methods verified; 53 tests |
| T-070 | Independent review of DXGI factory interception | `docs/reviews/2026-12-07-agent-10-dxgi-factory.md`; conditional then accepted after M1/L1-L4 fixes; no Critical/High/Medium findings remain |
| T-071 | Standalone D3D11 app capture through staged proxies | `--translation-app-capture`; `vultra_d3d11_app.exe` with no Vultra code; 5/5 256x256 frames, checksum `0x3e909f32e8ba2325`, both exits 0; 55 tests |
| T-072 | Independent review of standalone app capture | `docs/reviews/2026-12-07-agent-10-app-capture.md`; conditional then accepted after M1/M2/Low fixes; no Critical/High/Medium findings |
| T-073 | Real-game capture through staged proxies | `--translation-game-capture`; R.E.P.O. 39 distinct 1280x720 frames, proxies removed, structural validation; kill-on-close job, stale-proxy recovery; no DRM/anti-cheat bypass; 57 tests |
| T-074 | Independent review of real-game capture | `docs/reviews/2026-12-07-agent-10-game-capture.md`; accepted as experimental after M1/L1-L6 and final Low fixes; no Critical/High/Medium findings |
| T-075 | D3D11 shader extraction + HLSL→SPIR-V prototype | `--translation-shader`; captured 2 HLSL/DXBC shaders, dxc SPIR-V, required spirv-val, validation-enabled Vulkan render matched; 59 tests |
| T-076 | Independent review of shader extraction/SPIR-V | `docs/reviews/2026-12-07-agent-10-shader-extraction.md`; accepted as experimental after M1-M4/Low fixes; no Critical/High/Medium findings |
| T-077 | Translated SPIR-V render comparison | `--translation-shader`; raw D3D11 reference checksum `0x3e909f32e8ba2325`, Vulkan/SPIR-V checksum `0x0cdfd7858b7a2325`, `max_delta=0`; 59 tests |
| T-078 | Independent review of translated render | `docs/reviews/2026-12-07-agent-10-translated-render.md`; accepted as experimental after Low capture/comparison fixes; no Critical/High/Medium findings |
| T-079 | Real-game DXBC extraction via `ID3D11Device` wrapper | `--translation-game-shaders`; R.E.P.O. 110 creation calls (55 VS/55 PS), 77 distinct blobs, 164108 call-summed/135496 unique bytes, inventory `0x8ac3bf566e8afe07`; inventory only |
| T-080 | Present translated SPIR-V frame through Vultra | `--translation-render-present`; presented, swapchain readback match, BGRA checksum `0x3e909f32e8ba2325`, `present_reference_checksum_match=true`, `max_delta=0`; one synthetic scene |
| T-081 | Independent review of real-game shader extraction | `docs/reviews/2026-12-07-agent-10-game-shaders-presentation.md`; accepted as experimental after follow-up; M1/M2 + Low fixes verified; remaining Low capture-scope/cleanup items documented |
| T-082 | Independent review of translated-frame presentation | Same review; accepted as experimental after the checksum-format caveat, window title and readback diagnostics fixes |
| T-083 | Multi-game DXBC inventory | Eight validated hash-checked inventories across Unity/GameMaker/Source 2; four direct-launch failures archived; relaunch cleanup sweep; 60 tests |
| T-085 | Secondary-display placement for probe launches | Presenter/app start on the largest non-primary display; game windows moved best-effort; reports record rectangles; verified on secondary 1280x800 |
| T-086 | Translate one captured real-game pixel shader | 20 Minutes Till Dawn `shader_3_ps.dxbc` (244 bytes, `0x391092b7a0b9817f`) used unchanged in D3D11; hand-written GLSL/SPIR-V on Vulkan; exact match `max_delta=0`, reference `0x7e74e026bf3a2325`, rendered `0xca838611e1922325`; one PS/harness VS |
| T-087 | Independent review of real-game pixel-shader translation | `docs/reviews/2026-12-07-agent-10-game-shader-translation.md`; accepted as experimental after High proxy cleanup, relative-path, temp-file, setup-failure, identity and docs fixes; no Critical/High/Medium findings remain |
| T-088 | Translate the captured real-game vertex shader | 20MTD `shader_2_vs.dxbc` (636 bytes, `0x9a2a922d7dd90590`) + PS used unchanged in D3D11; `game_matrix.vert` + PS on Vulkan; identity CB0/CB1; exact `max_delta=0`; halved-triangle VS control `max_delta=76`; harness draw, no resources/pipeline state, DXBC external (K-046) |
| T-089 | Independent review of real-game VS+PS translation | `docs/reviews/2026-12-07-agent-10-game-shader-vs.md`; accepted as experimental after evidence note/label, current-state docs, UBO test and control-source fixes; no Critical/High/Medium findings |
| T-090 | Real-game draw interception | Proxy patches Draw/DrawIndexed/instanced/indirect entry points, logs VS/PS hashes, layout, buffers, stride, format, topology, viewport; runtime restores draw slots, so state-binding re-patching is required. Aperture 2 draws; 20MTD 1,000 after re-patch; metadata only |
| T-091 | Capture a real draw and replay it through Vulkan | 20MTD menu `DrawIndexed` (6 indices, stride 88, 1920x1080, full-screen fade) captured with VB/IB, input layout, VS CB0-2, 4x4 RGBA texture, sampler, blend state and RTV before/after; `unity_sprite.vert/frag` replay matches byte-for-byte (`max_delta=0`, 0 mismatched pixels, checksum `0xd3bee66eb0f86325`); captured RTV-after is uniform (35,31,32,255); magenta PS control mismatches all 2,073,600 pixels (`max_delta=223`); texture-perturbation control (main PS, magenta texture) mismatches all pixels (`max_delta=31`); UBO-perturbation control (main shaders, halved CB2[17].x) mismatches exactly half the frame (`max_delta=255`); validation layer enabled. Evidence in `docs/benchmarks/2026-12-07-translation-game-draw-replay*.json` and `.txt`. Offline replay only; no in-process replacement or writeback. |
| T-093 | Independent review of real-game draw replay | `docs/reviews/2026-12-07-agent-10-game-draw-replay.md`; accepted as experimental for the immediate-context 20MTD replay, no Critical; deferred capture not accepted. High H1 (shared originals across context vtables), Medium M1 (cleanup verification) and M2 (deferred capture incomplete), plus Low L1-L6. Follow-up T-096. |
| T-096 | Resolve T-091 review findings | Immediate-only hooks remove H1; deferred staging demoted to uninstalled prototype (M2); `scripts/verify-cleanup.ps1` plus fresh capture reports `staged-proxies=0/game-processes=0/tracked-dxbc=0/temp-bgra=0` (M1); evidence wording, control semantics, parser rejections, readback barrier, parser test and Device1 hash note fixed (L1-L6). 65 tests. Follow-up in `docs/reviews/2026-12-07-agent-10-game-draw-replay-followup.md`. |
| T-092 | Replace one real draw in-process with the Vulkan output | `VULTRA_DRAW_REPLACE_DIR/INDEX` verifies the draw signature (args + VS/PS hashes, requires `VULTRA_DXBC_CAPTURE_DIR`), validates single-RTV Texture2D mip-0/slice-0 1-mip/1-array full-target format/dimensions, uploads the validated `rtv_after.bin` and skips draw ordinal 1 (`replace-upload`, `replace-skip`). Normal Present comparison is non-diagnostic (the game's own fade is identical; spinner phase only). Diagnostic evidence: magenta control 6,220,800 bytes/max 223; distinct-image normal-file probe top cyan/bottom magenta, 99.55% pixels match, 9,373 spinner pixels. Precomputed output only; not live in-game Vulkan | `docs/benchmarks/2026-12-07-translation-game-draw-replacement.*`; T-097 |
| T-097 | Independent review of in-process draw replacement | `docs/reviews/2026-12-07-agent-10-game-draw-replacement.md`; accepted as experimental one-draw precomputed substitution, no Critical. High H1 (normal Present comparison non-diagnostic) addressed by explicit docs and a distinct-image normal-branch probe; M1 RTV mip/array/view validation, M2 MRT rejection, M3 full-target viewport requirement, M4 cleanup recursion/marker/explicit raw skip fixed. Remaining Low items tracked as T-099. Follow-up: `...-replacement-followup.md`. |
| T-098 | Live in-process Vulkan draw replacement | Added `vultra_live_render.dll` exporting `VultraLiveRender`; proxy loads it with `VULTRA_LIVE_RENDER=1`/`VULTRA_LIVE_RENDERER`, renders the captured snapshot in the game process, gates the live checksum against the captured RTV, logs `live-render-checksum`/`live-render-status`, uploads via D3D11 staging + CopyResource and skips; live failure/mismatch runs the real draw. Normal live checksum `0xd3bee66eb0f86325` matches offline; magenta-texture live control (with `VULTRA_LIVE_RENDER_CONTROL=1`) checksum `0x7da76a5755f46b25` matches offline and changes Present samples from `(35,31,32)` to `(35,0,32)`. CPU readback + D3D11 upload, not shared texture or live state translation; one draw. Evidence `docs/benchmarks/2026-12-07-translation-game-live-render.*`; review T-100. |
| T-100 | Independent review of live in-process Vulkan replacement | `docs/reviews/2026-12-07-agent-10-game-live-render.md`; accepted as experimental one-draw live Vulkan snapshot replay, no Critical/High. Medium M1 correctness gate, M2 live/fallback marker semantics and M3 cleanup false-negative/helper DLL check addressed; ABI version, absolute path, capture size caps, export catch-all, latency/evidence provenance and snapshot wording also addressed. 66 tests. Remaining Low helper lifetime/Vulkan error-cleanup items tracked as T-102. |
| T-101 | D3D11/Vulkan shared Texture2D probe | Added `vultra_bench --bridge-d3d11-texture`; creates a D3D11 `Texture2D` with `SHARED_NTHANDLE` (+ keyed mutex when supported), imports the NT handle into Vulkan as `VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT`, clears it on Vulkan, and reads the same allocation back through D3D11 staging. Validated byte-exact on the RTX 5060, RTX 3050 and AMD Radeon iGPU (`mismatched_pixels=0`, keyed mutex, dedicated importable). Probe only; the live renderer still uses CPU readback until integration (T-103). Evidence `docs/benchmarks/2026-12-07-d3d11-vulkan-shared-texture.*`. |
| T-049 | Independent review of the D3D11 pass-through probes | `docs/reviews/2026-12-06-agent-10-pass-through.md`; conditional acceptance, M1/M2 and Low fixes verified by T-055 |
| T-055 | Follow-up verification of T-049 fixes | `docs/reviews/2026-12-06-agent-10-pass-through.md`; verified `InitOnce`, exclusive staging, strict present, static CRT, checked cleanup and regenerated reports; Low residuals documented |
| T-021 | Manual launcher verification | Start -> GPU scan -> quick and full-suite runs -> report load -> clean exit; legacy report probe; screenshots captured |
| T-022 | Archive raw benchmark evidence | `docs/benchmarks/*.json` |
| T-023 | Report Windows 11 build label accurately | `report.cpp` build-number mapping |

## Backlog (prioritized)
| ID | Task | Owner | Notes |
|----|------|-------|-------|
| T-010 | External memory transfer benchmark (Vultra Bridge) | Agent 7 | Same-device probe, host staging, shared host memory, D3D12 cross-adapter probe and CUDA peer-VRAM capability probe implemented; true peer VRAM unavailable on this hardware |
| T-012 | SPIR-V optimization pipeline and pipeline cache | Agent 4 | SPIRV-Tools from SDK |
| T-013 | VGIR schema + render graph MVP | Agent 5/4 | Conservative dependency tracking |
| T-014 | Steam/GOG/Epic library discovery | Agent 8 | Currently manual add-game only |
| T-015 | AFR mode with temporal compatibility detection | Agent 5/6 | Benchmark-driven |
| T-016 | Scheduler cost model + hysteresis | Agent 6 | Include transfer costs; link bottleneck measured |
| T-017 | Performance overlay | Agent 8 | No protected-game injection |
| T-018 | D3D11 translation path (non-protected sample) | Agent 3 | License decision + review required |
| T-019 | Installer/portable packaging | Agent 11 | |
| T-020 | CI pipeline with validation layers | Agent 11/9 | Manual validation smoke run passed; automation pending |
| T-024 | Automated launcher UI smoke test | Agent 8/9 | Window creation, report load and button-triggered run verified manually; automation still missing |
| T-025 | Report history UI (not only newest report) | Agent 8 | Launcher currently loads newest `benchmark-*.json` |
| T-027 | Split graphics/compute queue-family support | Agent 5/7 | Current usability check conservatively requires compute on the graphics family |
| T-028 | Automated CLI and report-compatibility tests | Agent 9 | Covers malformed `--gpus`, pass options, skipped-distributed exit codes, legacy reports, launcher parsing and job-attach failure |
| T-035 | 4K/full-suite cross-vendor validation | Agent 5/7 | Three-GPU quick run is exact; 4K and discrete AMD/Intel untested |
| T-084 | Steam-launched capture for DRM/relaunch titles | Agent 3/9 | Direct launch refused by Fallout 4/Dying Light; need process discovery and cleanup without bypassing DRM |
| T-094 | Expand draw replay coverage | Agent 3/4 | Depth-stencil attachments, MSAA resolve, BC textures with mip chains, multiple SRVs/CBs, instanced and indirect draws; validate each against a captured RTV |
| T-095 | Re-enable deferred-context draw capture safely | Agent 3/4 | T-091 review H1 | Add per-vtable/per-context original function tables for draw/state/command-list entries; capture constant buffers and full blend state; validate FinishCommandList/ExecuteCommandList association end-to-end. The current deferred staging code is uninstalled and not accepted |
| T-099 | Address remaining T-097 Low items | Agent 3/4 | T-097 | Automated replacement-loader/fallback tests; fuller draw signature; raw format metadata; shader-hash lifetime; preload/off-thread I/O; scissor capture |
| T-101 | Shared D3D11/Vulkan texture / zero-readback interop | Agent 3/4/7 | T-098 | Shared-texture import/round-trip probe is validated (T-101 completed); the remaining work is integrating it into the live renderer without CPU readback (T-103) |
| T-102 | Harden live-helper lifetime and Vulkan error cleanup | Agent 3/4 | T-100 | Decide module unload/allowlist policy; make all Vulkan early-return paths release objects; add malformed-capture and valid-ABI integration tests; record live latency in an automated report |
| T-103 | Integrate shared texture into live replacement | Agent 3/4/7 | T-101 | Change the live helper ABI to import a caller-owned shared texture, render into it with Vulkan, and let the proxy copy it to the game RTV without CPU readback/staging; preserve the checksum gate and add fallback to the current readback path |

## Blocked / external
- The RTX 3050's current PCIe link limits cross-GPU readback. The machine owner
  reports this is an external hardware issue with a fix pending; Vultra records
  the measured impact rather than compensating for it in scheduler weights.
- The AMD integrated GPU is now available and the 3-GPU quick run validates
  exactly. Discrete AMD/Intel hardware and a 4K cross-vendor run are not
  available yet.
