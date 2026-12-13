# Vultra — Goal.md status

Updated: 2026-12-13
Authoritative detail: `PROJECT_STATE.md`, `ROADMAP.md`, `TASKS.md`,
`KNOWN_ISSUES.md`, `BENCHMARKS.md`, `COMPATIBILITY.md`.

This file maps the major Goal.md sections to their actual state. It is a
status index, not a claim of completeness.

| Goal.md area | State | Evidence / boundary |
|---|---|---|
| Primary directive: functional Windows graphics runtime | Partial | Buildable Vulkan runtime, launcher, benchmarks, Bridge probes and experimental D3D11 draw capture/replay exist. No general game translation or general multi-GPU game rendering. |
| Multi-agent workflow | Implemented as workflow | Independent Agent 10 reviews exist for the benchmark milestone, draw interception, capture/replay, precomputed replacement and live replacement. Subagent limitations are recorded in `PROJECT_STATE.md`. |
| Persistent project memory | Implemented | `PROJECT_STATE.md`, `ARCHITECTURE.md`, `ROADMAP.md`, `TASKS.md`, `DECISIONS.md`, `KNOWN_ISSUES.md`, `BENCHMARKS.md`, `COMPATIBILITY.md`, `CHANGELOG.md`, `HANDOFF.md`, `RESEARCH.md`. |
| Vultra Core / Translate / Compiler / Fusion / Scheduler / Bridge / Memory / Sync / Adaptive / Cache / Inspector / Benchmark / Compatibility / Launcher / Overlay / SDK | Partial | Core, scheduler prototype, Bridge probes, benchmark, launcher, experimental Translate and a minimal Present-time overlay prototype exist. Compiler pipeline, Fusion render modes, Sync/Adaptive/Cache/Inspector, full overlay, SDK and general compatibility are not implemented; VGIR is a single-draw MVP. |
| API translation: D3D8/9/10/11/12, OpenGL, native Vulkan | Very partial | D3D11 app-local proxy pass-through, DXBC capture and per-draw replay/substitution; DXGI swapchain/Present interception. The draw replay now covers PS texture slots 0-7 with 2D, 2D-array, cube and 3D views, MSAA and multi-slice RTVs, R11G11B10 and R16G16B16A16_FLOAT targets; six titles have replayed draws (Racket, 20MTD, DELTARUNE, Lethal Company, ATLYSS, ENA) and a full 42-face cube set replays exactly. A D3D9 proxy and subset token translator and a GLSL-to-SPIR-V boundary exist. No D3D8/10/12 or general OpenGL translation; no general DXVK/VKD3D integration. |
| Automatic pipeline recompilation and VGIR | VGIR MVP only | `--translation-vgir` parses one captured draw into a single-pass graph (resources, state, read/write edges). No frame graph, queue/barrier model, aliasing, automatic pipeline recompilation or multi-pass dependency analysis. |
| Shader compiler/optimizer | External backend; captured pair, full draw, live replacement | One captured Unity VS/PS pair (`shader_4_vs`/`shader_5_ps`) was manually translated to GLSL/SPIR-V and replayed exactly; earlier 20MTD pair also translated. Added `vultra_dxbc_spirv` and a checked external DXBC-to-SPIR-V wrapper (`VULTRA_DXBC_SPIRV_BACKEND`/PATH vkd3d-compiler, dxbc_compiler or dxbc-spirv, configurable timeout, SPIR-V header validation). T-129/ADR-059 selects `vkd3d-compiler` as the primary optional external backend and keeps `dxbc-spirv`/`dxbc_compiler` as secondary, unbundled and process-isolated. T-130 built the MIT `dxbc-spirv` secondary backend at commit `2ecf5bc` in a temporary tree and translated the real captured 20MTD VS/PS pair through the wrapper: both report `translated`, output SPIR-V 1.6 modules (4,388/852 bytes), and both pass `spirv-val --target-env vulkan1.3`. The backend binary is not committed and `vkd3d-compiler` remains absent. T-131 adds `--game-shader-backend`, an opt-in Vulkan 1.3 device with memory-model/BDA features, cb0/cb1 bindings and a reported denorm fix-up; the real 20MTD pair replays against D3D11 with `max_delta=0` and zero validation errors. T-132 adds `--draw-replay-external-backend`: the captured full 20MTD draw (1920x1080, RTV changed) replays through the external VS/PS with the same exact pixel match, zero validation errors, and a tested PS descriptor-set remap. T-133 wires the same external shaders into the live in-process `vultra_live_render.dll` path; the in-game proxy logged `status=ok`, `validation-errors=0` and `translator=external-backend`, and the ABI harness matched the full shared-texture readback with zero mismatched bytes. T-147 generalizes the offline external draw replay to VS CB0-CB3, PS CB0, up to four texture slots and single-sample D32S8 depth; the live 2593-2602 chain replays 10/10 draws exactly with zero validation errors. NVIDIA lacks `DenormFlushToZero`, so the fallback is not exact float-control semantics. No full game frame, optimizer, pipeline cache or general compiler. |
| Multi-GPU rendering: AFR/SFR/RPD/AMGR/HDR | Partial, experimental | Deterministic compute/render distribution, weighted render tiles and distributed presentation validate exactly. T-122 adds synthetic precomputed AFR; T-123 adds real captured consecutive frames with a conservative inter-frame temporal guard, per-assigned-GPU round-trip validation, primary-only fallback, pacing and per-frame readback. T-473 replays a 10-draw captured frame sequence with every draw split into four tiles across three GPUs (matched=10, validation clean) - CPU-composed tiles, not a live cross-GPU frame handoff. No live in-game AFR, TAA/motion-vector analysis, RPD/AMGR/HDR or concurrent/zero-copy submission. |
| Adaptive scheduler / cost model | Prototype + model + experimental render integration | Weighted row-tile scheduler and synthetic benchmark weights. T-016 adds a deterministic transfer-aware cost model, five target policies and confirmation/cooldown hysteresis with a measured-calibration CLI. T-016a adds an opt-in render-benchmark planner with per-run compute/link calibration and an enforce-single control; predictions can disagree with measured results (K-057), and compute/runtime integration remains T-016b. |
| Inter-GPU communication/compression | Probes and baselines | Same-device external memory, host-staged, shared-host-memory, D3D12 cross-adapter and same-adapter D3D11/Vulkan Texture2D import probes validated; true peer VRAM unavailable on this hardware (no CUDA peer access/NVLink); no adaptive compression. |
| Distributed VRAM management | Not implemented | No general per-GPU residency, migration, eviction or unified pool claims. |
| Advanced rendering compatibility | Not implemented | No TAA/temporal history, motion vectors, depth distribution, ray tracing, mesh shaders, bindless, GPU-driven rendering, VRS, HDR or VRR handling. |
| Launcher and game library | MVP + Steam discovery | Native Win32/D2D launcher, manual profiles, Steam library scan/import, benchmark runner, report loading and persisted per-device GPU selection (integrated GPUs can be excluded; selection drives benchmark/bridge children only). GOG/Epic/console discovery, launch URIs, runtime version management and safe rollback are not implemented. |
| UI tabs and per-game profiles | Partial | Dashboard/benchmark/settings/profile surfaces exist, with report history and an automated UI smoke test; compiler, addon and compatibility-management surfaces are not implemented. |
| Performance overlay | Partial, experimental | Separate topmost launcher-owned benchmark/telemetry overlay with no game injection: parsed benchmark FPS/frame time, 1%/0.1% lows, graph, GPU busy/VRAM/weights, transfer/compose medians, live CPU/RAM. Temperature, power, live game FPS, live VRAM usage and sync overhead are unavailable (`docs/OVERLAY.md`). |
| Addon ecosystem / SDK | Manifest loader + permissions + isolated host + launcher run | T-125 defines schema/API v1 manifests with fail-closed permissions. T-126 adds persisted Grant/Revoke controls. T-127 adds ABI v1, a minimal example addon and `vultra_addon_host.exe`, which alone loads addon DLLs. T-128 adds launcher **Run isolated**, gated on all grants, with a 10 s kill-on-close job and JSON result display. Process isolation is not an OS sandbox; signing, installer integration and a restricted-token boundary remain absent (`docs/ADDONS.md`, `docs/ADDON_ABI.md`). |
| Security / DRM / anti-cheat | Guardrails implemented | No DRM/anti-cheat bypass, injection, unsigned drivers or system-wide DLL replacement. Protected games are excluded; app-local opt-in proxies are removed after runs. |
| Benchmarks, correctness, regression tests | Partial | 195 unit tests and CTest 3/3 (unit + automated real-window launcher smoke + isolated addon host), deterministic compute/render benchmarks, an automated out-of-game live-shared harness, Bridge/replay evidence, scheduler-plan evidence and independent reviews. CI workflows are configured but not executed; no broad game regression suite. |
| Packaging/distribution | Partial | Portable zip with static MSVC runtime and SHA-256 manifest; no MSI, signing, auto-update, uninstaller or runtime version management. |

## Session update (2026-12-13)

Validated increments T-413 to T-473 in this session (details in `TASKS.md`):

- Draw replay: PS texture slots 0-7; 2D-array, cube and 3D views captured and
  replayed; MSAA and multi-slice RTVs; mip-slice RTV capture; R11G11B10 and
  R16G16B16A16_FLOAT targets; exact-subresource readback.
- Live game draws replayed exactly: Lethal Company (cube, array, layered and
  mip-slice faces - the full 42-face cube set is exact), ENA, ATLYSS.
- Multi-GPU: a 10-draw frame sequence with four tiles per draw across three
  GPUs replays with 10/10 matches.
- Remaining mismatches are documented 1-4 ULP filtering-precision differences.

Still open at the goal level: general D3D translation, live in-game multi-GPU
rendering as a product, a production overlay and a stable SDK API. Racket
draw_1 needs an HMD re-capture and the `opengl32` ICD design is undecided.

Later in the same session (after the first summary):

- Multi-GPU chains: six draws on one GPU, six draws across two GPUs in
  both directions (primary and second device each run the full sequence),
  exposed through `vultra_sdk_replay_chain` (chain2-chain5).
- OpenGL shim: intercepts `wglGetProcAddress`, captures complete draws
  (manifest, VB/IB, attribute layout by location, GLSL sources, texture
  units with mip chains, sampler state, uniform blocks, blend/depth/stencil
  and rasterizer state) and replays them exactly through GLSL -> SPIR-V ->
  Vulkan; works in both bitnesses.
- D3D9: the 32-bit proxy captures real draws and the replay matches with the
  documented 32-pixel tolerance; the recursive capture lock was fixed.
- `scripts/run-regressions.ps1` runs the whole standard set (unit tests,
  game draw replays, frame chain, live and cross-GPU chains, SDK chain,
  D3D9 draws, GL shim in both bitnesses).
- Open: a GL small-viewport color mismatch where GL samples textures the
  shim cannot observe at the queried units - needs a GPU frame debugger.

## Current experimental milestones

- **T-091:** one immediate-context 20MTD `DrawIndexed` captured with VB/IB,
  input layout, VS CB0-2, texture/sampler, blend/raster state and RTV
  before/after; offline Vulkan replay matches the captured D3D11 RTV exactly
  (`max_delta=0`, `0xd3bee66eb0f86325`), with magenta-PS, texture-perturbation
  and UBO-perturbation controls. Review: accepted experimental.
- **T-092/T-097:** precomputed Vulkan output uploaded in-process and the draw
  skipped; normal Present comparison is non-diagnostic (identical fade plus
  spinner), while a magenta control and distinct-image probe prove the upload.
  Review: accepted experimental, one draw.
- **T-098/T-100:** `vultra_live_render.dll` loaded inside the game process
  renders the captured **snapshot** on Vulkan and returns pixels; the proxy
  gates the live checksum against the captured RTV, uploads through D3D11
  staging and skips only on success. It does not read current game draw state.
  Normal live checksum matches the offline replay; a magenta-texture live
  control changes the Present samples. This is live Vulkan + CPU readback, not
  shared texture/zero-copy or state translation. T-133 adds the external-DXBC
  variant: the same live DLL translates the captured VS/PS through
  `dxbc-spirv`, uses the shared-texture path and records validation-clean
  state; the ABI harness matched the full readback byte-for-byte and the in-game
  proxy logged the expected GPU checksum with zero validation errors.
- **T-101:** `--bridge-d3d11-texture` validates same-adapter D3D11/Vulkan
  `Texture2D` sharing: D3D11 exports an NT handle with a keyed mutex, Vulkan
  imports the allocation as `D3D11_TEXTURE`, clears it, and D3D11 reads the same
  allocation back byte-exactly on all three GPUs. The same import path is used
  by the T-103 live upload.
- **T-103/T-105:** `VULTRA_LIVE_RENDER_SHARED=1` + helper ABI 3 renders the
  captured draw into a proxy-owned keyed-mutex shared texture and GPU-copies it
  to the game RTV. ABI 3 computes the checksum with a GPU reduction and reads
  back only 16 bytes instead of the full frame; normal checksum matches the CPU
  reference and the magenta control reaches Present. A copy that was issued but
  not confirmed is a safe skip (`replace-shared-unverified`). T-133 reuses this
  path with external DXBC shaders; the in-game proxy logged the expected
  checksum, `validation-errors=0`, `translator=external-backend` and
  `denorm-fallback=1`, and the ABI harness matched the full frame with zero
  mismatched bytes. T-108 adds ABI 4 `VultraLiveRenderSharedFlagged` and an
  opt-in post-draw pass: the GPU writes a 1x1 flag (correct=1, wrong=0) and the
  real draw is conditionally overwritten after it runs. The flag harness and
  exact RTV capture pass, but the pre-draw gate remains the default; literal
  zero-readback is not yet the default. The
  typeless-27 import is exact on all three GPUs; the in-game path is RTX 5060
  only.
- **T-094/T-110/T-013 (partial):** two Aperture Desk Job draws were captured
  from 1280x720 4x MSAA resolved `R8G8B8A8_UNORM_SRGB` targets. The first is a
  POSITION/COLOR pass-through that matches exactly (`max_delta=0`,
  `0xd395e456e4e72325`) but is a transparent fullscreen quad
  (`rtv_changed=false`). The second is a visible BC1 sRGB sprite with a 9-mip
  chain, PS CB0 and source-alpha blending; it matches exactly
  (`0x3f6f41105ca8d063`, `rtv_changed=true`), with texture/CB/top-mip controls
  proving the captured resources are used. T-135 extends this to an opt-in live
  KMT sprite overwrite for draw 10: the helper renders the captured sprite into
  the live shared texture, the proxy compares the live post-draw resolve, and
  on a match blits into the real 4x MSAA RTV. A poisoned-target run proves the
  overwrite: the clear is read back (`poison=1 changed=1`), then
  `post-blit-match=1` with post=sprite=`56bf7d97,36a2a9e2,166ed019,983f19f9`;
  a forced wrong-sprite run is discarded (`match=0`). The executed `4d24f50`
  build preserved UAV slots at or above the new RTV count with
  `D3D11_KEEP_UNORDERED_ACCESS_VIEWS`; round-2 review found KEEP does not
  preserve slots below `NumRTVs`. The final source removes both OM
  render-target/UAV rebinding calls: the blit requires the target to be the sole
  bound RTV and fails closed otherwise, draws with the existing OM state, and
  disables depth with a temporary depth-stencil state. The post-blit sentinel is
  chosen so its checksum differs from the sprite. The live-run build passed all
  151 tests (including both Aperture WARP tests); the later
  `aperture_sprite_blit_rejects_non_slot_zero_states` test adds multiple-RTV,
  sole-RTV-at-slot-1 and UAV-slot-3 coverage. The suite now registers 153 tests;
  every Aperture test passes. The truth-table build runs 149/153 because Smart
  App Control blocks four freshly linked binaries (`vultra_dxbc_spirv.exe` for
  two CLI tests, `vultra_d3d11_proxy.dll`/staged copy for two proxy tests); the
  pre-truth-table binary passed 152/0 on a rerun. These are environment blocks.
  The
  no-rebind/sentinel path was then executed live on the same source
  (build `2026-12-10T18:08:07Z 23acff5e58cc-dirty`, source committed as
  `4743784`): normal and poison runs both `replaced` with `post-blit-match=1`,
  the poison clear changed the target and the post resolve matched the sprite,
  and a forced wrong sprite was discarded (`match=0`); all helper logs report 0
  validation errors. No live UAV-bound case was exercised. A later opt-in
  per-frame run (`VULTRA_LIVE_RENDER_APERTURE_SPRITE_PERFRAME=1`,
  `VULTRA_DRAW_REPLACE_INDEX=0`) logged 80 frame resets and 48 sprite-pair hits
  in a 12-second investigation, one in each of the 48 frames where the pair
  appeared, then replaced 4 of 6 prepared frames in the live run
  and discarded 2 on a different live reference, with 0 validation errors. The
  helper still creates a Vulkan device per replacement. The H1
  follow-up evidence build is source-identical to `4d24f50` but carries a
  dirty id because Smart App Control blocked the clean rebuild. The new
  `--translation-frame-validate` mode loads a frame-range capture
  (`VULTRA_DRAW_FULL_RANGE`), checks draw order and the `rtv_after` ->
  `rtv_before` chain; a live 20MTD 3-draw range validates (2 chained pairs, 0
  mismatches), while a 5-draw control fails at 2-3 because clears/copies are
  not captured. This is capture coverage, not frame replay.
  `--translation-frame-sequence` then replays a validated two-draw chain
  through the existing per-draw Vulkan paths, feeding the first rendered image
  into the second draw's before image; the 20MTD sprite -> depth-background
  test is exact (both match=1, delta=0, final `frame-sequence-replayed`). This
  is a two-draw host-memory composite, not a general frame replay. T-138 now
  captures clears/copies/resolves and stable target IDs (WARP test plus a live
  20MTD 0-2 capture; all three manifests `rtv_id=1`); T-139 applies
  between-draw clears and the test executed (`applied=1`, final mismatch
  2,073,600 pixels). T-140 fails closed when a copy/resolve writes the replayed
  resource, skips/counts pre-first or wrong-`rtv_id` clears, and rejects
  non-RGBA8 clears; copies/resolves are still not replayed. Malformed event
  lines, unknown events and mixed stable resource IDs fail closed. The
  review-fix build executed 163 tests, 0 failures; an earlier build was
  intermittently SAC-blocked, and the new guard cases also ran through the CLI.
  A live 806-810 capture
  assessment found a two-resource frame that the validator accepted but the
  resource-ID guard rejects; T-142 now makes the validator group by stable
  resource ID, so the same capture reports two groups and the sequence rejects
  it at the one-group preflight. No in-window clear reproduced, and two of five
  draws use an unsupported shader pair. T-143 exports the final replay image as
  a 32-bit BMP (`--frame-sequence-image`); the 1920x1080 synthetic composite
  exports with `image_checksum=0xf2c6d30f04050f96`. T-144 adds stable
  RTV/resource IDs to the draw log; its WARP test executed (165/0, IDs
  1,1,2,2) while a live scan remains blocked. T-145 threads the external DXBC
  backend through the sequence replay and CLI; the plumbing executed
  (missing-shader-dir exits 2; the inventory attempt reports
  `unsupported-backend` at draw 1), but there is no successful external replay.
  T-146 captured a live 2593-2602 single-resource chain (10 draws, 9 chained
  pairs); its only clear is at the first draw, and replay fails at the
  depth-testing gate. The new `--translation-vgir` mode
  builds a single-pass dependency graph from either capture. A fourth path
  captures the 20MTD draw 2 D32_FLOAT_S8X24 depth attachment and three vertex
  streams, and replays its GREATER_EQUAL depth test exactly (`0xf2c6d30f04050f96`,
  `rtv_changed=true`); a forced-depth-fail control changes 9,901 pixels and a
  stencil/padding-byte control remains exact after the depth-plane repack. The
  captured depth plane is uniformly 0.0, so varied nonzero game depth content is
  not yet exercised. Both paths are exact on RTX 5060/3050; the AMD iGPU differs
  by small amounts
  (sprite 2,568 pixels/max 4; depth 5,731 pixels/max 1, T-113). A fifth path
  (T-116) captures an additional-SRV 20MTD UI text draw: t0 is a 1024x1024 A8
  atlas, t1 a 4x4 RGBA8 texture, and the translated `ui_atlas.vert/frag` pair
  samples both. It matches exactly (`0x3a89b85613395525`, 0/1,440,000,
  `rtv_changed=true`, `validation_error_count=0`) on RTX 5060, RTX 3050 and the
  AMD iGPU; the magenta control changes 2,008 pixels and zeroing t1 changes 656,
  proving the second SRV is consumed. The D32S8 depth plane is repacked to 4
  bytes per texel: stencil/padding-byte perturbation remains exact, while a 1.0
  depth-plane control changes 656 pixels. A sixth path (T-117) captures an
  ATLYSS character preview whose VS consumes **six** constant buffers
  (CB0-CB5); the replay uploads all six, three PS CBs, two vertex streams, a
  4x4 texture and a D16 depth target. It matches exactly
  (`0xcdcefe6aae8ae64e`, 0/160,000, `rtv_changed=true`,
  `validation_error_count=0`) on RTX 5060/3050; the AMD iGPU differs by 8
  pixels/max 1. Zeroing CB5 changes 777 pixels and fails the gate, proving the
  sixth CB is consumed. The D16 depth plane has 307 distinct values and depth
  writes change 2,171 bytes; forcing depth 1.0 rejects all 1,086 shard pixels.
  A seventh path (T-118) captures a Lethal Company stencil-only fullscreen draw:
  3 vertices, no VB/IB, no color RTV, 1920x1200 `D32_FLOAT_S8X24`, read/write
  mask `0x12`, reference 16, EQUAL/ZERO/KEEP, depth ALWAYS/no write. The
  captured stencil planes are all zero, so the exact loader rejects the replay;
  the new `--stencil-replay-seed` path runs the captured state with 16/17/1
  bands and expects 0/1/1, plus an internal NEVER control that must preserve the
  seed. The loader pins triangle-list topology, no scissor, the exact
  full-target viewport, the Lethal Company VS/PS pair, read/write mask
  0x12/reference 16, writable stencil and the full sample mask; mutated captures
  are rejected, and the JSON emits the captured state. It matches exactly (`0x5b9d714f89dab325`, 0/2,304,000 bytes,
  `seeded_control_match=true`, `validation_error_count=0`) on RTX 5060, RTX 3050
  and the AMD iGPU; the gate passes. A 2026-12-08 scan of ten pending Lethal
  Company captures found zero changed stencil bytes in every original capture;
  only the disposable `badref` mutation differs by one byte, so a gameplay
  capture where the game writes stencil is still required. T-119 adds
  `--stencil-readback-probe`, which clears a synthetic D32S8 texture to a
  nonzero stencil and verifies the proxy's `CaptureDepthStencil` readback byte
  for 0x5A/0xA5 on hardware, 0x3C on WARP and 0x7E at 640x360; all report zero
  mismatches. An eighth path (T-121) captures a synthetic two- to four-target MRT draw
  (640x360 RGBA8 red/blue) through slot-aware proxy capture and replays both
  attachments exactly (`0x9d121f29b37f2b25`/`0x459a5e98ca69cb25`, 0/230,400
  each, both changed, zero validation errors) on all three GPUs; a control
  changes every pixel and an altered byte fails the gate. This is synthetic
  only, not a real G-buffer. The depth, atlas and preview gates require
  an exact RTV and zero validation errors; VGIR validates per-slot VB sizes.
  Independent reviews T-111/T-112 accepted these one-draw scopes as
  experimental. The T-116 atlas review initially rejected the depth import; the
  4-byte depth repack fixed it and follow-up verification accepted T-116 as
  experimental for the one-draw scope. The T-117 review accepted the six-CB
  preview as experimental after ADR/coverage/rasterizer-state fixes. T-117 adds
  varied nonzero D16 depth for one draw; T-118 validates non-trivial stencil
  state with seeded contents. A game-authored stencil change and varied D32
  depth remain open.

## Remaining high-level milestones

1. Literal zero-readback is blocked on the T-107 architecture decision: removing
   the 16-byte gate while preserving exact real-draw fallback needs a post-draw
   conditional GPU overwrite (T-108), and removing captured-resource host
   uploads needs live GPU resource residency (T-109). See
   `docs/T107_ZERO_READBACK.md`.
2. Broader captured state/geometry: real-game MRT/G-buffer
   (`docs/MRT_REPLAY.md`), real-game indirect draws, scissor
   rects, a game-authored stencil change and varied nonzero D32 depth (T-094).
   Resolved 4x MSAA POSITION/COLOR, visible BC1/MSAA sprite, depth-tested
   background, additional-SRV UI text replay, the six-VS/three-PS-CB preview,
   seeded non-trivial stencil state (T-118), the stencil readback/capture-state
   checks (T-119/T-120), a synthetic two- to four-target MRT capture/replay (T-121) and a
   synthetic non-indexed, indexed, indexed-indirect and non-indexed-indirect instanced
   capture/replay (T-124). Four games are
   represented by specialized paths, not a shared translator; more than six VS
   or three PS CBs is untested.
3. Deferred-context capture: T-095 implements per-vtable original functions,
   constant-buffer staging, full blend state and Finish/Execute command-list
   association with a synthetic end-to-end probe; independent review accepted it
   as experimental. It captures vertex-buffer slot 0 only, excludes deferred
   instanced/indirect draws and depth resources, and has no real-game or
   Vulkan-replay evidence yet (`docs/DEFERRED_CAPTURE.md`,
   `docs/reviews/2026-12-09-agent-10-deferred-context-t095.md`).
4. VGIR and command/dependency analysis: the single-captured-draw graph is an
   MVP; frame ordering, queues, barriers, aliasing and multi-pass are pending.
5. Automatic DXBC/DXIL ingestion and shader translation/optimization, pipeline
   cache and fallback validation. A checked external DXBC-to-SPIR-V interface
   exists and ADR-059 selects `vkd3d-compiler` as the optional primary backend.
   T-130 exercised the MIT `dxbc-spirv` secondary backend on the real captured
   20MTD VS/PS pair through the wrapper and both modules pass `spirv-val`.
   T-131 replays them through Vultra's Vulkan pipeline with `max_delta=0` and
   zero validation errors, with a reported denorm compatibility fix-up. T-132
   replays the captured full 20MTD draw (1920x1080) through the same external
   VS/PS with `max_delta=0`, zero mismatched pixels and zero validation errors.
   `vkd3d-compiler` is still absent, and full game frames, optimization and
   caching remain pending.
6. Game-scale multi-GPU modes (AFR/SFR/RPD/AMGR/HDR) with temporal/dependency
   safety and measured frame pacing. T-122 is a deterministic precomputed AFR
   probe; T-123 adds offline captured real frames with a pixel-change temporal
   guard and primary-only fallback. Neither is live in-game AFR; SFR is the
   existing synthetic distributed-render benchmark.
7. Transfer-aware adaptive scheduler, distributed VRAM management and
   compression.
8. Game library discovery, runtime management, rollback and compatibility
   profiles.
9. Performance overlay and SDK/addon ecosystem. T-017 adds a non-injected
   benchmark/telemetry overlay (`docs/OVERLAY.md`); live in-game FPS and vendor
   temperature/power remain absent. T-125 adds a validated manifest schema and
   read-only loader; T-126 adds launcher Grant/Revoke controls persisted in
   config; T-127 adds ABI v1, a native example and an out-of-process host that is
   the only loader of addon DLLs; T-128 adds launcher-driven runs behind an
   all-grants check with a 10 s job timeout and JSON result display
   (`docs/ADDONS.md`, `docs/ADDON_ABI.md`). The host is not OS-sandboxed, and
   signing, installation and restricted-token boundaries remain absent.
10. Packaging, CI, licensing and broad compatibility validation.

No item above is claimed complete because of the experimental one-draw work.
