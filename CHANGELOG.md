# Vultra — Changelog

## [Unreleased]

### Added
- Generic external D3D11 draw replay: VS CB0-CB3 at captured sizes, PS CB0,
  single-sample D32_FLOAT_S8X24 depth with the captured compare/write state,
  up to four captured texture slots, TEXCOORD1, A8_UNORM expansion to RGBA8,
  and a canonical external pixel-stage descriptor layout (set 1: uniform 0,
  samplers 4-7, images 8-11). The live 2593-2602 chain replays 10/10 draws
  byte-for-byte with zero validation errors; inverted-comparison controls on
  draws 2598/2602 reject 41,140/1,748 pixels, proving the depth test is active,
  while depth-disabled controls still match because all visible fragments pass
  the captured comparison. Draw 2593 leaves the target unchanged. See
  `docs/benchmarks/2026-12-10-live-2593-generic-replay/`.

## [0.1.0] — First functional milestone — 2026-12-06

### Added
- Repository bootstrap from an empty directory; `Goal.md` retained as the directive.
- Persistent project documentation: AGENTS, PROJECT_STATE, ARCHITECTURE, ROADMAP,
  TASKS, DECISIONS, RESEARCH, KNOWN_ISSUES, BENCHMARKS, COMPATIBILITY, CHANGELOG,
  LICENSES, HANDOFF, plus README and archived benchmark evidence.
- CMake + Ninja build targeting Windows x64 with MSVC 19.52 and warnings-as-errors.
- Dynamic Vulkan loader with environment bootstrap for systems without a
  registered loader; explicit loader/ICD diagnostics; no system changes.
- GPU enumeration with vendor/device IDs, API/driver versions, memory heaps,
  queue families, device-group membership, UUID, PCI bus and feature support.
- Multi-GPU benchmark harness (`vultra_bench`):
  - deterministic integer compute workload with byte-exact single vs multi-GPU
    validation and FNV-1a 64 checksums;
  - offscreen render workload distributed by weighted horizontal tiles with
    zero-tolerance pixel mismatch reporting;
  - one logical device per GPU, per-device timestamps, calibration-weighted
    scheduling, host-cached readback, CPU composition and JSON reports;
  - CLI: `--list-gpus`, `--benchmark`, `--json`, `--gpus`, `--quick`,
    `--validation`, `--compute-passes`, `--render-passes` (and the legacy
    `--passes` alias) plus workload sizing options.
- Scheduler partition planner with minimum tile rows, deterministic remainder
  assignment, validation and unit tests.
- Win32 + Direct2D launcher with Dashboard, Benchmark, Game library, Settings and
  About pages; GPU cards, latest-report summary, activity log and child-process
  benchmark execution. Explicitly labeled EXPERIMENTAL.
- Manual game library: file picker adds an executable profile; launch is
  unmodified, with no injection, hooking or translation.
- Per-user JSON configuration and profile storage under `%LOCALAPPDATA%\Vultra`.
- Unit tests for JSON, checksum, scheduler, config/profiles, platform helpers,
  report shape, version metadata, bridge capability JSON, bridge transfer JSON
  host-staged bridge JSON, shared-host-memory JSON, D3D12 peer JSON,
  peer-VRAM JSON, translation-probe JSON, pass-through JSON, windowed present
  JSON, shader sample JSON, real-game shader inventory/manifest JSON,
  translated-render presentation JSON, DXGI adapter JSON, feature-level JSON,
  presentation JSON, presentation loop JSON, real-game shader translation JSON
  and staging JSON (62 cases).
- Shader-driven D3D11 pass-through sample (`--translation-sample`): runtime HLSL
  compilation via `D3DCompile`, vertex/pixel pipeline, fullscreen triangle draw,
  backbuffer readback within one UNORM step and one present, executed through System32
  `d3d11.dll` and the staged proxy with matching checksums. Opt-in, interactive
  and still pass-through; no game or translation layer is involved.
- T-064 accepted the shader sample as an experimental probe after fixing strict
  `S_OK` present handling, driver-type equality, map/attempted reporting and the
  “exact readback” wording. The report adds `expected_bgra`, `tolerance`,
  `max_delta`, `map_hresult` and `present_occluded`.
- D3D11 swapchain interception (`--translation-swapchain`): the staged proxy
  wraps the `IDXGISwapChain` from `D3D11CreateDeviceAndSwapChain` and exposes
  atomic present/resize counters. The probe presents five frames across a
  320x240 resize, reads back the first and resized frames within one UNORM step,
  and requires matching direct/proxy checksums. Only the D3D11 creation path is
  wrapped; the wrapper implements `IDXGISwapChain` and `IDXGISwapChain1`, so
  `Present` and `Present1` are counted. Newer interfaces
  (`IDXGISwapChain2`/3/4) and `dxgi.dll` factory swapchains bypass the wrapper
  entirely, including all methods and COM identity.
- T-066 accepted the swapchain wrapper as an experimental probe after fixing
  wrap-failure cleanup, stats size negotiation, window-resize verification,
  attempt flags, present-count checks, row-pitch validation and the proxy's
  self-module reference. The full QueryInterface bypass scope is documented.
- Present1 interception (`--translation-present1`): the wrapper implements
  `IDXGISwapChain1` and counts `Present1` separately from `Present`. The probe
  runs the same five-frame/one-resize readback sequence through `Present1`;
  newer interfaces and `dxgi.dll` factory swapchains still bypass the wrapper.
- T-068 accepted Present1 interception as an experimental probe after fixing
  the HLSL-failure cleanup, separate counter documentation, stale evidence,
  sync-interval semantics and Present1 failure text.
- DXGI factory interception (`--translation-dxgi-factory`): a staged
  `dxgi.dll` proxy forwards `CreateDXGIFactory*` and wraps
  `IDXGIFactory2::CreateSwapChainForHwnd`, so the created swapchain counts
  `Present1`/`ResizeBuffers`. The probe uses a D3D11 device without a
  swapchain, five frames across one resize, and matching readbacks. Factory3+
  and system-wide replacement are not attempted.
- T-070 accepted DXGI factory interception as an experimental probe after
  fixing legacy `CreateDXGIFactory` inherited-method delegation, QI nulling,
  docs and the legacy-factory probe check.
- Standalone app capture (`--translation-app-capture`): `vultra_d3d11_app.exe`
  is a separate D3D11 executable with no Vultra code. The harness runs it with
  and without the staged `d3d11.dll`/`dxgi.dll` proxies; the proxy captures
  each Present1's backbuffer checksum to a file. Five 256x256 BGRA frames with
  checksum `0x3e909f32e8ba2325` and clean exit codes are required. Synthetic
  app only; no game process is involved.
- T-072 accepted the standalone app capture as an experimental probe after
  fixing Present1-failure exit propagation, non-ASCII paths, temp-dir
  hardening and documentation.
- Real-game capture (`--translation-game-capture`): stages the proxies beside
  an unmodified game executable, launches it with caller arguments, captures Present
  frames, terminates it, removes the proxies and validates count, consistent
  extent/format, distinct checksums and no capture errors. R.E.P.O. produced
  39 distinct 1280x720 frames with `-force-d3d11`. Structural validation only;
  no DRM/anti-cheat bypass and no game compatibility claim.
- Shader extraction / SPIR-V prototype (`--translation-shader`): a staged
  `d3dcompiler_47.dll` proxy captures the standalone app's HLSL source and DXBC
  blobs; the captured HLSL is compiled to SPIR-V with dxc, validated with
  required spirv-val (Vulkan 1.0 target) and rendered offscreen on Vulkan with
  optional validation layers. The translated Vulkan render is compared
  pixel-by-pixel against the raw D3D11 reference frame and matches exactly
  (`max_delta=0`). Prototype for that synthetic scene only; no game shader was
  translated by that probe. The separate T-086 path later translated one real
  game PS.
- Real-game shader extraction (`--translation-game-shaders`): the staged
  `d3d11.dll` proxy now wraps the game's base `ID3D11Device` and records
  successful `Create*Shader` DXBC when `VULTRA_DXBC_CAPTURE_DIR` is set. Eight
  games across Unity, GameMaker and Source 2 produced validated hash-checked
  inventories scoped to the capture window; R.E.P.O. produced 110 creation calls (55 VS, 55 PS), 77 distinct
  blobs, 164108 call-summed / 135496 unique bytes and inventory
  `0x8ac3bf566e8afe07`. Every manifest entry is checked against the file size
  and recomputed hash; shader mode reports `frame_capture_ok` separately so a
  static/absent presentation does not hide a valid inventory. Four direct-launch
  refusals/crashes are archived as blocked. Inventory only: no game DXBC was
  translated or rendered.
- Translated render presentation (`--translation-render-present`): the
  synthetic scene's SPIR-V frame is presented through Vultra's Vulkan
  presenter after the exact D3D11 comparison. The swapchain readback is
  validated; with a BGRA swapchain its checksum equals the D3D11 reference
  (`present_reference_checksum_match=true`). The presenter window is titled
  "Vultra translated frame" and reports readback/validation diagnostics. Still
  one synthetic scene, not a game path.
- T-081/T-082 review follow-up: inventory completeness/provenance checks,
  manifest parser tests, capture write markers, shader-mode success independent
  of frame animation, DXBC capture only in shader mode, same-directory relaunch
  cleanup, and Low documentation/UX/diagnostic fixes. 61 tests.
- Real-game pixel-shader translation (`--translation-game-shader`): the D3D11
  reference app loads a captured DXBC PS and draws a fullscreen triangle with a
  harness VS; Vulkan uses a hand-written GLSL/SPIR-V translation. 20 Minutes
  Till Dawn `shader_3_ps.dxbc` (244 bytes, `0x391092b7a0b9817f`) matches exactly
  (`max_delta=0`, reference `0x7e74e026bf3a2325`, rendered
  `0xca838611e1922325`). One PS only; no game draw,
  vertex shader, resources or pipeline state translated; DXBC not embedded.
- T-087 review accepted the real-game pixel-shader translation as experimental
  after proxy cleanup, absolute-path handling, RAII temp-file cleanup,
  setup-failure exit codes, SPIR-V/adapter identity fields, a red-PS negative
  control (`max_delta=230`) and documentation-scope fixes. 61 tests.
- Real-game VS+PS translation (T-088): `--game-vs-dxbc` loads the captured
  20 Minutes Till Dawn VS `shader_2_vs.dxbc` (636 bytes,
  `0x9a2a922d7dd90590`) with POSITION/COLOR and identity CB0/CB1; Vulkan uses
  `game_matrix.vert` + the translated PS with a 400-byte matrix UBO. The pair
  matches exactly (`max_delta=0`, reference `0x7e74e026bf3a2325`, rendered
  `0xca838611e1922325`); a halved-triangle VS control yields
  `max_delta=76`. Still a harness draw with no resources/pipeline state. 62 tests.
- T-089 accepted the real-game VS/PS translation as experimental after
  evidence-label, current-state documentation, negative-control-source and
  400-byte UBO layout test fixes.
- T-090 adds opt-in draw interception. `VULTRA_DRAW_CAPTURE` logs
  `Draw`/`DrawIndexed`/instanced/indirect VS/PS hashes, layout, buffer
  pointers, stride, format, topology and viewport. The runtime restores draw
  vtable slots, so the proxy re-patches them at state-binding calls; after this,
  20MTD's menu produces 1,000 immediate draws. Metadata only.
- T-091 captures one real 20MTD menu `DrawIndexed` with VB/IB, input layout,
  VS CB0-2, RGBA8 texture, sampler, blend state and 1920x1080 RTV before/after.
  `--translation-draw-replay` runs hand-written `unity_sprite.vert/frag` through
  Vulkan from RTV-before and matches RTV-after byte-for-byte (`max_delta=0`,
  checksum `0xd3bee66eb0f86325`); the magenta-PS control mismatches all
  2,073,600 pixels (`max_delta=223`), a texture-perturbation control with the
  main PS also mismatches all pixels (`max_delta=31`), and a UBO-perturbation
  control with the main shaders mismatches exactly half the frame
  (`max_delta=255`). Validation clean. This is offline replay, not in-process
  replacement or D3D11 writeback. 65 tests.
- T-091 review: accepted as experimental for the immediate-context 20MTD
  replay, no Critical. H1 fixed by removing deferred/device hook installation
  (global originals unsafe across vtables); M1 cleanup script and fresh capture
  verification; M2 deferred path demoted to an uninstalled prototype; parser
  rejections, control semantics, readback barrier and parser test added. Deferred
  capture remains unaccepted (T-095).
- T-092 adds precomputed-output in-process replacement:
  `VULTRA_DRAW_REPLACE_DIR/INDEX` uploads the validated `rtv_after.bin` to the
  bound D3D11 RTV and skips one immediate `DrawIndexed` after verifying draw
  args, VS/PS hashes and a single full-target mip-0/slice-0 RTV. The normal
  Present comparison is non-diagnostic (identical fade + spinner phase);
  diagnostic evidence is the magenta control (6,220,800 bytes/max 223) and a
  distinct-image normal-file probe (cyan top/magenta bottom, 99.55% Present
  match, 9,373 spinner pixels). This is not live in-game Vulkan and covers one
  single-sample full-target draw. T-097 accepted as experimental; Low items
  T-099.
- T-097 reviewed T-092: accepted the one-draw precomputed substitution as
  experimental, no Critical. Normal Present comparison declared
  non-diagnostic; distinct-image normal-file probe added as proof. RTV
  mip/array/view, MRT and full-target viewport checks added; cleanup scans
  Vultra-owned BGRA paths and stale Vultra proxies; `run-with-proxies` requires
  explicit `-KeepRawCapture`. Low items T-099.
- T-098 adds live in-process Vulkan replacement. `vultra_live_render.dll` is
  loaded into the game process with `VULTRA_LIVE_RENDER=1`; it renders the
  captured snapshot (not current game state) on a Vulkan device, returns pixels,
  and the proxy gates the checksum against the captured RTV before uploading via
  D3D11 staging + CopyResource and skipping. Normal live checksum
  `0xd3bee66eb0f86325` matches offline; magenta-texture live control
  (`VULTRA_LIVE_RENDER_CONTROL=1`) `0x7da76a5755f46b25` matches offline and
  changes Present samples from (35,31,32) to (35,0,32), 2,074,176 channel bytes
  differ/max 31 (run-specific spinner phase). CPU readback + upload, not shared
  texture or state translation; one draw; review T-100 accepted experimental.
- T-101 adds `vultra_bench --bridge-d3d11-texture`: a D3D11 `Texture2D`
  with an NT shared handle and keyed mutex is imported into Vulkan as
  `D3D11_TEXTURE`, cleared on Vulkan and read back through D3D11 staging. All
  three GPUs match byte-exactly (`mismatched_pixels=0`) with
  `VK_KHR_win32_keyed_mutex` and dedicated allocation. Probe only; the live
  renderer still uses CPU readback until T-103. Review
  `docs/reviews/2026-12-07-agent-10-shared-texture.md` accepted it as an
  experimental same-adapter probe, no Critical/High; L1/L2/L4/L5/L8/L9 and the
  keyed-mutex retry/`keyed_mutex_used` part of L3 fixed, remaining Low items
  T-104.
- T-103 adds the shared-texture live upload. Helper ABI 2
  (`VultraLiveRenderShared`) imports a proxy-owned keyed-mutex D3D11 shared
  texture on the matching adapter LUID and renders the captured draw into it;
  the proxy gates the returned checksum, GPU-copies the texture to the game RTV
  and skips (`replace-shared-upload`/`replace-skip`). Normal checksum matches
  offline `0xd3bee66eb0f86325`; the magenta control `0x7da76a5755f46b25`
  reaches Present (samples `(35,31,32)`→`(35,0,32)`, 2,074,042 channel
  bytes/max 32); magenta without control falls back without uploading. The
  helper still reads the frame back for the checksum, so this removes the CPU
  upload but is not yet zero-readback (T-105). One same-adapter 1920x1080 RGBA8
  draw.
- T-103 review (`docs/reviews/2026-12-07-agent-10-game-live-shared.md`)
  conditionally accepted the partial, no Critical/High. Fixed M1 (release the
  keyed mutex only after a successful acquire), M2 (create the completion query
  before `CopyResource`; an issued-but-unconfirmed copy is a safe skip), M3
  (emit the final shared status after the copy; `replace-shared-upload` +
  `replace-skip` are the mandatory success markers), M5 (K-050/PROJECT_STATE
  ABI-2 wording) and M6 (typeless-27 import exact on all three GPUs via
  `--bridge-d3d11-texture-typeless`). M4 (automated valid-handle harness)
  remains T-106.
- T-105 adds helper ABI 3 `VultraLiveRenderSharedGpu` and
  `shaders/image_checksum.comp`. The helper copies the rendered image to a
  device-local buffer, runs a four-sum 32-bit GPU reduction, and reads back only
  16 bytes; the proxy computes the same reduction over `rtv_after.bin`. Normal
  GPU checksum `253801eb904e01153e44ac6396e10102` matches the CPU reference
  exactly; the magenta control reaches Present; mismatch falls back. No
  full-frame CPU readback remains in the ABI-3 path; the ABI-2 fallback still
  reads back, and the 16-byte gate readback and captured-resource host uploads
  remain, so literal zero-readback is T-107.
- T-106 adds `vultra_bench --translation-live-shared --draw-capture-dir <dir>
  --gpus <dxgi-index>`. It creates a typeless keyed-mutex D3D11 texture, calls
  ABI 3, reads the shared allocation back and compares it with `rtv_after.bin`,
  checks the GPU/CPU checksums, and rejects invalid capture/format/extent/handle/
  LUID inputs plus a real keyed-mutex timeout and a valid cross-adapter LUID.
  It records the Vulkan GPU/validation state and propagates `--validation`.
  Exact on RTX 5060, RTX 3050 and AMD iGPU; magenta mismatch detected;
  query-timeout/device-loss injection remains out of scope.
- T-102 hardens the live helper: the shared Vulkan replay releases every
  post-allocation resource through one cleanup path, including shader-module,
  image/buffer-creation, comparison-sampler and sampler-failure returns. The
  proxy accepts only an absolute path named `vultra_live_render.dll`, keeps the
  module loaded for process lifetime and treats initialization failure as
  sticky (ADR-054). The harness records `helper_duration_ms`; the RTX 5060
  one-draw helper call measured 161.1 ms with validation enabled, exact
  `253801eb...` checksums, 0 mismatched bytes and 9/9 negative/fault cases,
  including an unsupported-vertex-format early-return cleanup case. Adds
  a malformed-manifest DLL test and a bad-ABI sticky-failure regression test; 122 tests.
  Evidence `docs/benchmarks/2026-12-09-live-shared-t102.{json,txt}`.
- T-035 completes a validation-enabled three-GPU 4K full-suite run: compute
  `0xcd5e7c0efa291896` and render `0x0828a6346c80eeca` match exactly (0
  mismatches); multi-GPU is slower at 4K (0.24x/0.44x). Discrete AMD/Intel GPUs
  remain untested. Evidence
  `docs/benchmarks/2026-12-09-t035-4k-three-gpu.json`.
- T-104 hardens the D3D11/Vulkan shared-texture probe: the keyed-mutex device
  extension is an explicit `Device::Create` opt-in, the probe poisons the shared
  allocation with a magenta clear before Vulkan writes, requests the D3D11 debug
  layer when validation is enabled (with fallback and reported status), records
  D3D11 info-queue message/error/warning counts and the first error, releases
  the poison key through a scope guard, keeps the final layout at
  `TRANSFER_DST_OPTIMAL`, and moves LUID formatting and row comparison into
  tested helpers. Fresh validation-enabled runs on RTX 5060,
  RTX 3050 and AMD iGPU report `poisoned=true, poison_verified=true`, debug enabled, `mismatched_pixels=0`
  and exact content; 124 tests. Evidence
  `docs/benchmarks/2026-12-09-d3d11-texture-share-t104-gpu*.json`.
- T-099 hardens in-process draw replacement: automated manifest/loader
  tests cover valid load, truncated RTV, malformed index/numeric token, instanced
  type, viewport/format rejection, legacy manifests without scissor metadata,
  full-target scissor acceptance and partial-scissor rejection; the signature now
  checks topology and scissor state/rect; captures record `scissor_rect`. Raw
  Present captures now write a `<path>.json` sidecar with format/dimensions and
  `compare-raw.ps1` rejects cross-format pairs. Shader hashes are stored on
  shader objects via private data (map fallback only). Preload is available
  synchronously (`1`) or asynchronously (`async`/`2`) at device creation; the
  first draw waits. 126 tests.
- T-020 adds a GitHub Actions workflow: a hosted Windows build/test job with Vulkan SDK installation and an opt-in self-hosted `vultra-gpu` job that runs a validation-enabled quick benchmark and uploads the report. The workflow is configuration only until runners are attached. `docs/CI.md` records the limits.\n- T-019 adds CMake install rules and `scripts/package.ps1`. The verified portable
  zip is 2,402,272 bytes with 12 payload files plus manifest and a `package-manifest.json` carrying the
  git commit, sizes and SHA-256 hashes. It contains the launcher, benchmark,
  DXBC wrapper, live helper, three opt-in proxies, test app, README, licenses and
  packaging doc. All packaged targets use the static MSVC runtime (no MSVCP/VCRUNTIME imports); no MSI, signing, auto-update or uninstaller yet.
- T-027 adds split graphics/compute queue-family support: `Device::Create`
  creates a second queue and command pool when the compute family is distinct
  and timestamp-valid; compute workers use `compute_queue()` and compute-family
  timestamp bits, with a graphics-queue fallback. The selector prefers a
  dedicated compute-only family; unit tests cover selection, split usability and
  graphics-only rejection. NVIDIA GPUs use compute family 2 and the AMD iGPU
  family 1; a validation-enabled quick compute run is byte-exact
  (`0x81c061fa84190959`). The timestamp-less split fallback remains
  code-inspected. 126 tests. Evidence
  `docs/benchmarks/2026-12-09-t027-compute-queue-quick.json`.
- T-094 (partial) captures a second real-game draw: an Aperture Desk Job
  POSITION/COLOR `DrawIndexed` targeting a 1280x720 4x MSAA
  `R8G8B8A8_UNORM_SRGB` RTV resolved by the proxy. The captured `vs_4_0`/`ps_4_0`
  pair is hand-translated instruction-for-instruction as
  `shaders/game_color.vert/frag`; the replay matches the resolved RTV exactly
  (`max_delta=0`, 0/921,600 mismatched, reference/rendered
  `0xd395e456e4e72325`, validation enabled), and the magenta control mismatches
  all 921,600 pixels. The captured draw is a transparent fullscreen quad
  (`rtv_changed=false`), so this is not a visible MSAA scene draw by itself.
- T-110 adds the visible Aperture sprite replay: BC1_UNORM_SRGB sampling from
  the full captured 9-mip chain, PS CB0, source-alpha/inv-source-alpha RGB
  blending and the captured `vs_4_0`/`ps_4_0` translation. The 1280x720 resolved
  4x MSAA RTV matches exactly (`0x3f6f41105ca8d063`, `max_delta=0`,
  `rtv_changed=true`, validation enabled). Controls: magenta PS mismatches all
  921,600 pixels; zeroed texture chain 11,607; altered PS CB0 32,123; top-mip-only
  chain 6,430; missing chain rejected. The proxy now writes
  `texture_chain.bin` alongside top-mip `texture.bin`. 79 tests.
- T-112 adds depth-stencil and multi-stream vertex capture. The proxy writes
  `depth_before.bin`/`depth_after.bin`/`depth_probe.txt` and
  `vb_slots.txt`/`vb0..N.bin`. A 20MTD draw 2 replay uploads the depth aspect of
  the 1920x1080 D32_FLOAT_S8X24 target, BC3 12-mip chain and four VS CBs, runs
  GREATER_EQUAL depth with no writes and ONE/INV_SRC_ALPHA blending, and matches
  the captured RTV exactly (`0xf2c6d30f04050f96`, 0/2,073,600,
  `rtv_changed=true`, validation enabled, `validation_error_count=0`). A
  forced-depth-fail capture changes 9,901 pixels after the depth-plane repack; a
  stencil/padding-byte control remains exact; a magenta PS control changes 91,592.
  VGIR emits `depth0` and records the no-write depth state. 80 tests. The
  depth-tested background also has a direct `--translation-depth-replay` mode
  with a magenta control. The sprite and depth paths are exact on RTX 5060 and
  RTX 3050; the AMD iGPU differs
  by 2,568 pixels/max 4 and 5,731 pixels/max 1 (T-113).
- T-114 validates every VGIR `vb_slots.txt` entry: slot/stride/declared bytes/
  safe file name, exact file size, and emits `vb0..N`. Missing/truncated
  `vb1`/`vb2` makes the graph invalid.
- T-115 adds `vultra_bench --translation-depth-replay-gate`: validation is
  forced on, `validation_error_count` is recorded, exact RTV match and zero
  validation errors are required for exit 0, mismatch exits 3 and unsupported
  capture exits 2. The gate policy and per-slot VGIR validation are unit-tested.
  79 tests.
- T-117 adds the first **more-than-four constant-buffer** real-game replay: an
  ATLYSS character preview whose VS consumes six constant buffers (CB0-CB5:
  UV, fog scale, SH ambient, world, view-projection, fog density). The replay
  uploads all six VS CBs, three PS CBs, both vertex streams, a 4x4 RGBA8
  texture and a D16 depth target, and runs with GREATER_EQUAL depth writes,
  back-face culling and no blending. Exact `0xcdcefe6aae8ae64e`, 0/160,000,
  `rtv_changed=true`, `validation_error_count=0` on RTX 5060/3050; AMD differs
  8 pixels/max 1. Magenta control 1,086 pixels/max 248; zeroing CB5 changes 777
  pixels/max 1 and fails the gate. The captured D16 depth plane has 307 distinct
  values and depth writes change 2,171 bytes; forcing it to 1.0 rejects all
  1,086 shard pixels. Adds `--translation-atlyss-preview` and
  `--translation-atlyss-preview-gate`; 81 tests.
- T-116 adds the first additional-SRV real-game replay. The proxy captures every
  PS texture slot into `texture_slots.txt` (t0 1024x1024 A8, t1 4x4 RGBA8 for
  the captured 20MTD UI text draw), records stencil comparison/op state, and
  supports hash/SRV/stencil/trigger capture filters. `ui_atlas.vert/frag`
  translates the two-texture UI shaders; `--translation-atlas-replay` and
  `--translation-atlas-replay-gate` replay it with four VS CBs, D32S8 depth,
  GREATER_EQUAL/ALWAYS depth, ALWAYS/KEEP stencil and source-alpha blending.
  Exact `0x3a89b85613395525`, 0/1,440,000 pixels, `rtv_changed=true`,
  `validation_error_count=0` on RTX 5060, RTX 3050 and the AMD iGPU; magenta
  control 2,008 pixels/max 216; zeroing the second SRV changes 656 pixels/max
  253, proving t1 is consumed. The captured D32S8 depth is repacked to a tight
  4-byte plane: stencil/padding bytes no longer leak into depth (setting them to
  0xFF remains exact), while forcing the depth plane to 1.0 changes 656 pixels.
  The gate now rejects an `rtv_changed=false` no-op; an altered reference fails
  with 1 pixel. The loader has fail-closed texture-slot/truncation tests; 80
  tests.
- T-013 MVP adds `vultra_bench --translation-vgir --draw-capture-dir <dir>`,
  parsing a captured draw into a single-pass dependency graph: `pass0` state
  (including blend factors/ops), typed resources (`vb0..N`, `ib0`, `cb_*`,
  `srv0`, `depth0`, `rtv0`), conservative read/write edges and JSON output,
  including `samples`, `resolved_on_capture` and `changed`. Frame ordering,
  queues, barriers, aliasing and multi-pass dependencies are not modelled.
  79 tests.
- Secondary-display placement: presenter and standalone-app windows start on the
  largest non-primary display; game top-level windows are moved there best-effort
  without resizing (preserving frame extent); reports record the rectangle and
  distinguish confirmed placement. Verified on the 1280x800 secondary at
  (0,1080).
- Manual validation-layer smoke run (layer enabled, no validation errors,
  exact outputs) archived in `docs/benchmarks/`.
- Launcher Dashboard button exercised end-to-end: spawned the benchmark child,
  reloaded its report without restart and displayed validated results; evidence
  captured in `docs/evidence/`.
- Archived raw benchmark reports under `docs/benchmarks/`.

### Review follow-up (same experimental milestone)
- Independent Agent 10 review recorded in
  `docs/reviews/2026-12-06-agent-10-initial-milestone.md`; conditional approval
  for an experimental commit. A fresh independent pass is still pending.
- Requested multi-GPU runs that do not execute the distributed path now report
  `distributed-skipped` / `success=false` and exit 3 instead of claiming
  validation. Explicit single-GPU runs remain `single-gpu-only` and valid.
- Render validation now requires exactly zero mismatched pixels; the 0.01%
  tolerance was removed to match the documented policy.
- Separate `--compute-passes` and `--render-passes`; the launcher full suite no
  longer sends the compute pass count to the render workload.
- Reports now record build, workload (resolution, iterations, passes, layers,
  seed) and distributed-validation state. Malformed `--gpus` input is rejected.
- Conservative queue-family usability check; kill-on-close job for benchmark
  children; profile filename sanitization; JSON integer range checks; DPI-scaled
  minimum window size; pipe/error-handle fixes; unit-level report/profile
  regression tests. CLI and launcher parser tests remain backlog (T-028).
- Verified the corrected launcher quick path end-to-end: the UI-spawned run
  recorded 32 compute / 16 render passes, loaded the new report without restart
  and displayed exact validation
  (`docs/evidence/launcher-post-review-2026-12-06.png`).

### Second review follow-up (same experimental milestone)
- Follow-up Agent 10 review recorded in
  `docs/reviews/2026-12-06-agent-10-follow-up.md`; conditional experimental
  acceptance with one High and seven Medium findings.
- High fix: a requested distributed run with fewer image rows than calibrated
  GPUs can no longer claim distributed validation. It reports
  `distributed-skipped`, `success=false`, `distributed_validated=false` and
  exits 3.
- Report schema 2 records `usable` / `selected` / `participated` GPU state,
  participating GPU indices, the loaded workload, a configure-time build ID and
  per-result distributed validation. Schema-1 reports are labelled `unverified`
  by the launcher instead of green validated.
- The launcher now consumes `summary.all_valid`, `multi_gpu_requested`,
  `distributed_validated`, workload and build fields; it does not overwrite live
  GPU state with report selection flags.
- Report-write failure exits 2; unexpected child exit codes are shown as not
  trusted; benchmark children are created suspended and attached to the
  kill-on-close job before resuming.
- Profile files use collision-resistant sanitized names and reject Windows
  device names; tests use an injected temporary profiles directory.
- Degenerate zero-pass/zero-layer workloads and oversized dimensions are
  rejected; `--quick` override behavior is documented.
- Verified the launcher full-suite argument path with a temporary 320x64,
  3-compute/5-render-pass, 2-layer run; the archived report matches the sent
  values and both workloads validated.

### Third review follow-up (same experimental milestone)
- Participation reporting now reflects actual accepted tiles: the H-1 report
  no longer claims a GPU participated when it received no tile.
- `--list-gpus --json` exits 2 on write failure; CLI report filenames avoid
  same-second collisions.
- Selected GPUs are sorted by PCI address so enumeration-order changes do not
  move the single-GPU reference or scheduler weights.
- Profile filenames avoid NTFS case-only collisions; config dimensions are
  capped at the same 8192 limit as the CLI.
- Legacy reports without a `usable` field show UNKNOWN instead of UNAVAILABLE;
  live GPU scans receive only participation flags from loaded reports.
- Job-creation failure is logged; the kill-on-close warning is recorded even
  when no report is produced.
- Added tests for PCI ordering, case-colliding profiles and config clamping.

### Fourth review follow-up (same experimental milestone)
- Launcher participation is merged after every scan/Detect-again and matched by
  UUID, then PCI, with index only for report entries lacking both.
- `--single-only` selects only the PCI-first reference GPU.
- Participation means work submitted, not validated; reference and active
  distributed GPUs are unioned. Allocation failure clears tiles and weights;
  weights are recorded only after coverage succeeds.
- Participation text fits the GPU card; legacy no-scan cards show UNKNOWN.
- Second enumeration errors exit 2; report-write failure takes exit-code
  priority; config/CLI minimum dimensions agree at 1.
- Added H-1 participation and legacy-UNKNOWN screenshots.

### Fifth review follow-up (same experimental milestone)
- Restricted the index fallback so a stale report with a different UUID/PCI
  cannot mark the wrong GPU.
- Allocation failure clears `weights` as well as `tiles`.
- The header reports unknown GPUs separately from usable GPUs.
- Corrected stale review counts, full-suite dimensions, process-isolation
  wording and launcher TOCTOU documentation.
- Fifth review: no Critical/High/Medium findings; conditional experimental
  acceptance.

### Vultra Bridge capability probe
- Added `vultra_bench --bridge-capabilities`, a read-only query of
  `VK_KHR_external_memory_win32` / `VK_KHR_external_semaphore_win32` support for
  buffers and semaphores, with JSON output.
- Archived the capability report. All three GPUs expose exportable/importable
  `OPAQUE_WIN32` buffers and semaphores. The NVIDIA GPUs expose D3D12
  heap/resource buffers as importable only; the AMD integrated GPU exposes
  D3D12 resource/D3D11 texture as dedicated-only + importable and no D3D12 heap
  feature.
- The capability probe does **not** export/import a handle or measure
  GPU-to-GPU transfer; that is covered by the transfer probe below.

### Vultra Bridge transfer probe
- Added `vultra_bench --bridge-transfer --bridge-same-device`. `OPAQUE_WIN32`
  handles are same-physical-device only, so the probe creates two logical
  devices on one GPU, exports a 4 MiB Win32 NT handle, re-imports it using the
  source allocation size/memory type, verifies contents, and compares with a
  CPU-staged baseline.
- Same-device import validated on all three GPUs with validation enabled and no
  VUID errors: AMD integrated 3,565 MiB/s vs 3,552 CPU; RTX 5060 6,232 vs 5,228;
  RTX 3050 2,280 vs 2,886.
- Cross-physical-device `OPAQUE_WIN32` import is invalid per Vulkan and is not
  attempted. True peer VRAM/vendor P2P is T-045; T-037 later adds host staging
  and T-040 adds shared host memory.
- Independent review: T-036 rejected the initial invalid opaque-handle usage and
  cross-device attempts; T-038 conditionally accepted the corrected same-device
  probe after VUID-clean runs.
### Three-GPU cross-vendor quick validation
- The machine now exposes an AMD Radeon integrated GPU as a third independent
  device alongside the RTX 5060 and RTX 3050.
- The existing quick compute and render workloads validated exactly across all
  three GPUs (0 mismatched bytes/pixels). The AMD integrated GPU received about
  5% of the rows by measured throughput.
- This is a quick correctness sample, not a 4K/full-suite or performance claim.
  Cross-vendor 4K and discrete AMD/Intel remain untested (T-035).

### Measured result (RTX 5060 + RTX 3050, 4K, 5 iterations)
- Compute and render distributed outputs validate exactly (0 mismatches).
- Distributed GPU phase is ~1.43x/1.40x faster than single-GPU (2.31 vs 3.30 ms;
  17.36 vs 24.33 ms).
- End-to-end is slower (0.24x compute, 0.61x render) because the secondary GPU's
  current PCIe link makes readback dominant (12.39/22.10 ms vs 1.42/1.23 ms).
  This is recorded as a hardware/link limitation, not presented as a win.
- The final schema-2 4K rerun recorded 0.21x/0.52x; the GPU phase was only
  modestly faster (1.19x/1.06x). Earlier post-review samples include 0.14x/0.72x
  and 0.21x/0.73x; they came from earlier builds and were overwritten during
  evidence refresh, so only the final sample is archived here. None is
  extrapolated into a performance claim.

### Host-staged cross-device transfer (T-037)
- Added `vultra_bench --bridge-host`: source GPU readback -> host copy ->
  destination GPU upload, with exact content verification, one uncounted
  warm-up and per-component medians.
- Added a launcher "Run host bridge" action and report parser.
- Four directions validate with validation enabled: RTX 5060 <-> RTX 3050 and
  RTX 5060 <-> AMD integrated. Median effective rates were 2,435-2,718 MiB/s;
  one RTX 3050 run fell to 315 MiB/s across three runs.
- This is the validated cross-device fallback, not a peer-to-peer transfer.
  `OPAQUE_WIN32` remains same-physical-device only; shared host memory is T-040
  and true P2P is T-045.
- Reports are archived in `docs/benchmarks/2026-12-06-host-bridge-*.json`.

### Shared-host-memory cross-device transfer (T-040)
- Added `vultra_bench --bridge-host-memory`: one aligned host allocation is
  imported into two distinct physical devices with
  `VK_EXT_external_memory_host`; the source GPU writes it and the destination
  GPU reads it, with no CPU copy in the measured path.
- Added a launcher "Run shared mem" action, report parser and result card.
- Four directions validate with validation enabled and exact shared-host and
  destination content. Median effective rates were 4,012-4,164 MiB/s; observed
  runs ranged from 2,680 to 6,391 MiB/s, showing link and cache variability.
- This is a direct shared-host-memory path, not peer-to-peer. Both GPUs still
  traverse PCIe to host memory.
- Reports are archived in `docs/benchmarks/2026-12-06-shared-host-memory-*.json`.
- Independent review accepted the baseline as experimental after the T-043
  follow-up; prefix discovery, sentinel reset and report identity were fixed.

### D3D12 cross-adapter feasibility probe (T-042)
- Added `vultra_bench --bridge-peer-d3d12`: a D3D12 cross-adapter shared
  row-major Texture2D is created on the source adapter, opened on the
  destination adapter, and used for buffer -> texture -> buffer copies with
  exact readback verification and post-warm-up poisoning.
- All six GPU directions validate, including cross-vendor, with D3D12 debug
  layer errors zero. Median effective rates were 1,544-4,068 MiB/s; one
  RTX 3050 run fell to 300 MiB/s.
- Microsoft documents cross-adapter resources as system-memory-backed; this is
  not peer VRAM and not a Vulkan transfer path.
  `CrossAdapterRowMajorTextureSupported=false` means copy-only support; the
  probe uses copies only and does not test SRV/UAV/RTV views.
- Reports are archived in `docs/benchmarks/2026-12-06-d3d12-peer-*.json`.
- Independent review accepted the probe as experimental after the T-044
  follow-up; distinct per-iteration patterns, tri-state debug status and
  LUID cross-checks were added.
- The probe is CLI-only; launcher integration is future work.

### Peer-VRAM feasibility probe (T-045)
- Added `vultra_bench --bridge-peer-vram`: loads `nvcuda.dll`, matches CUDA
  devices to Vulkan UUIDs, and queries `cuDeviceCanAccessPeer` in both
  directions. A `cuMemcpyPeer` exact-readback transfer path is included for
  hardware with peer access.
- On this machine the RTX 5060 and RTX 3050 are connected through a PCIe Host
  Bridge with no NVLink, and CUDA reports no peer access in either direction.
  The AMD integrated GPU has no CUDA device. The archived report is
  `outcome=unsupported`, `attempted=false`; no peer-VRAM bandwidth/latency or
  content validation is possible.
- The `cuMemcpyPeer` transfer path is untested on this machine; no peer-VRAM
  path is claimed. It now uses distinct per-iteration patterns, destination
  poisoning and per-iteration readback verification for future hardware.
- Independent review accepted the negative capability result; true peer VRAM
  requires different hardware.
- Report: `docs/benchmarks/2026-12-06-peer-vram.json`.

### Translation capability probe (T-047)
- Added `vultra_bench --translation-probe`: resolves the system D3D11, DXGI,
  D3D12 and OpenGL DLLs, their file versions and creation entry points, and
  writes a JSON report. It performs no hooking, injection, DLL replacement or
  device creation.
- On this machine all four DLLs are available (FileVersion 10.0.26100.9818, fixed 6.2.26100.9818) and all
  probed entry points resolve.
- This is a read-only capability probe, not a translation layer; no game has
  been run through Vultra.
- Report: `docs/benchmarks/2026-12-06-translation-probe.json`.

### Translation probe review fixes (T-047/T-053)
- Translation modes now run before Vulkan initialization, so a broken Vulkan
  loader or zero Vulkan GPUs cannot block the read-only probe. Verified with a
  deliberately broken ICD: the probe exits 0 while the benchmark fails.
- Report schema 2 records both the string `FileVersion` and the fixed
  `VS_FIXEDFILEINFO` version, plus `all_available` and `success_note`.
- Probe loads use `LOAD_LIBRARY_SEARCH_SYSTEM32`; fixed-info signature/size and
  UTF-8 conversion length are checked.
- Added multi-API/unavailable, failure-shape and direct-probe tests (32 tests).
- The milestone plan now explicitly defers DXGI adapter enumeration (T-051) and
  feature-level probing (T-052) from the read-only probe.
- Review: `docs/reviews/2026-12-06-agent-10-translation-probe.md`.

### D3D11 pass-through proxy skeleton (T-048)
- Added `vultra_d3d11_proxy.dll`, an original proxy that exports
  `D3D11CreateDevice`, `D3D11CreateDeviceAndSwapChain` and
  `D3D11On12CreateDevice` and forwards each call to `System32\d3d11.dll` loaded
  by absolute path. It is exported through a `.def` file and performs no
  hooking.
- Added `vultra_bench --translation-passthrough`: copies the proxy to a unique
  temporary directory as `d3d11.dll`, loads it explicitly, and compares direct
  and proxied D3D11 device creation. The probe checks HRESULT, driver type,
  feature level, device/context creation, distinct export addresses and the
  System32 forwarding path. The temporary copy is deleted afterwards.
- Result on this machine: both paths create a hardware device at feature level
  11_1; the proxy forwards to `C:\Windows\System32\d3d11.dll`; no mismatch.
- This validates the opt-in substitution mechanism only. There is no DXGI
  proxy, swapchain, rendering, shader translation or game integration, and
  System32 is never modified.
- Report: `docs/benchmarks/2026-12-06-translation-passthrough.json`.

### Windowed D3D11 pass-through probe (T-050)
- Added `vultra_bench --translation-present`: creates a 256x256 window and a
  D3D11 swapchain, clears the backbuffer to a known color, reads it back and
  presents once, first through System32 and then through the staged proxy.
- Both paths create a hardware device and swapchain at feature level 11_1, the
  clear/readback succeeds, `Present` succeeds, and the readback checksums match
  exactly.
- This is still pass-through, not translation: there is no shader, scene,
  command interception, DXGI proxy or game. The probe requires an interactive
  desktop and briefly shows a small window.
- Report: `docs/benchmarks/2026-12-06-translation-present.json`.

### Read-only DXGI adapter probe (T-051)
- Added `vultra_bench --translation-adapters`: creates a DXGI factory and
  enumerates adapters with description, vendor/device/subsystem IDs, revision,
  LUID, dedicated/shared memory and software/remote flags.
- On this machine it reports four adapters: RTX 3050, RTX 5060, AMD Radeon
  integrated and the Microsoft Basic Render Driver. No D3D device, swapchain,
  rendering context, hook or injection is created.
- Report: `docs/benchmarks/2026-12-06-translation-adapters.json`.

### Pass-through review fixes (T-049/T-055)
- Proxy initialization is thread-safe via `InitOnceExecuteOnce`; the
  diagnostic export returns the actual loaded System32 path.
- Added a shared `StagedProxy` helper: unique exclusive temp directory,
  reparse-point rejection, explicit load flags, and checked
  `FreeLibrary`/`DeleteFileW`/`RemoveDirectoryW` cleanup. Both probes report
  `cleanup_ok`/`cleanup_error`.
- The proxy is statically linked (KERNEL32 only) and remains a three-export
  forwarding skeleton, not a drop-in `d3d11.dll`.
- Windowed probe: `Present` requires `S_OK` (occluded status fails the claim),
  reports format/effect/buffer count/clear color/readback HRESULT, checks
  `mapped.pData`, uses actual staging dimensions, a unique window class and a
  fixed-size window.
- Added staging success/failure tests (38 total). Staging-failure cleanup errors
  are now propagated instead of discarded. The windowed report records
  `window_class` and `fixed_size`.
- T-055 follow-up verified the fixes; no Critical/High/Medium findings remain.
  Low residuals: the proxy caches the real System32 module for its process
  lifetime, and stage-failure cleanup is reported but not exhaustively tested.

### DXGI adapter review fixes (T-054)
- LUIDs use the project-wide 16-hex format; failure-shape and full-field tests
  were added; the live enumeration test no longer requires a non-empty adapter
  list; help text and HRESULT detail were corrected.

### Opt-in feature-level probe (T-052)
- Added `vultra_bench --translation-features`: deliberately creates a D3D11
  device (hardware, WARP fallback), a D3D12 device and an OpenGL context, then
  reports the chosen D3D11 feature level, the D3D12 maximum feature level and
  the OpenGL version/renderer/vendor. Devices/contexts are released and module
  cleanup is checked.
- On this machine: D3D11 hardware 11_1; D3D12 maximum 12_2; OpenGL 4.6.0
  NVIDIA 621.47 on the RTX 5060.
- This is an opt-in capability probe, not rendering or translation. It does not
  create a swapchain, render a frame or touch a game process.
- Report: `docs/benchmarks/2026-12-06-translation-features.json`.

### Feature-level review fixes (T-056/T-057)
- `success` now requires the D3D12 feature-level query to succeed
  (`feature_levels_reported`), not just device creation. Nested API errors and
  `cleanup_error` aggregate into the top-level error.
- OpenGL unbind, context delete, DC release, window destroy, class unregister
  and module free all feed `cleanup_ok`; `cleanup_error` is populated.
- Failure paths set meaningful HRESULTs and leave feature levels at 0/unknown;
  D3D11 records `hardware_hresult` and `warp_fallback` separately.
- Shared `FeatureLevelName` includes 12_2/12_1/12_0; the OpenGL window class is
  unregistered.
- Added a failure/cleanup/unknown serialization test and a 12_2 mapping check
  (40 tests).
- T-057 verified the fixes. Early OpenGL window/DC failure paths now unregister
  the class and include it in `cleanup_ok`; K-035 now states that D3D12 has no
  WARP fallback. Accepted as an opt-in capability probe.

### Distributed presentation (T-011)
- Added `vultra_bench --present-distributed`: runs a distributed render,
  composes the frame on the host, uploads it, blits it into a Win32 Vulkan
  swapchain on the reference GPU, reads the swapchain image back for an exact
  comparison, and presents once.
- `vk::Instance` can enable `VK_KHR_surface`/`VK_KHR_win32_surface`;
  `vk::Device` can enable `VK_KHR_swapchain`.
- The render benchmark can expose its composed frame through an optional output
  buffer.
- On this machine the distributed frame presented through a
  B8G8R8A8_UNORM mailbox swapchain on the RTX 5060; the readback matched the
  uploaded frame exactly and `vkQueuePresentKHR` returned success. A
  single-GPU fallback run also presented successfully.
- This is one synchronous probe frame, not a continuous game presentation loop;
  it has no frame pacing and uses a probe window.
- Validation-layer run passes with no errors after removing unused swapchain
  image views and giving the upload image a view-compatible usage bit.
- Report: `docs/benchmarks/2026-12-06-present-distributed.json`.

### Distributed presentation review fixes (T-058/T-059)
- Readback is validated against the composed RGBA frame, not just the swizzled
  upload buffer; the report records `composed_checksum`, `upload_checksum`,
  `readback_checksum` and `composed_checksum_match`.
- Added `validation_attempted`/`validated`; skipped readback now yields
  `presented-unvalidated` with `success=false` instead of a false validation.
- Fallback reports preserve the distributed status/message/mismatch count and
  add explicit fallback/presented-render fields.
- Added swapchain capability guards (composite alpha, zero extent, undefined
  format, TRANSFER_DST), a window cleanup guard, optional image views and
  surface/device function-pointer checks.
- `--quick` dimensions are honored; GPU indices are validated with exit 2;
  `composed_output` is cleared on entry; help text documents the one-frame mode.
- Added an unvalidated JSON test (42 tests).
- T-059 verified the fixes and closed three Low residuals: device swapchain
  function pointers are checked, the class registration failure path
  unregisters, and the fallback message no longer says multi-GPU was disabled.

### Continuous presentation loop (T-060)
- Added `vultra_bench --present-loop`: a persistent Win32 Vulkan window and
  swapchain present a deterministically animated base frame for N frames at a
  target FPS, with explicit and out-of-date swapchain recreation, frame pacing,
  and per-frame readback validation.
- The base frame comes from the distributed render (or the single-GPU fallback
  when distributed validation fails); the loop reports presented/validated
  frames, mismatches, recreations, resized frames, target/actual FPS and p95
  frame time.
- On this machine a 60-frame 1280x720 run at 30 fps with a recreation every 20
  frames presents and validates every frame with no mismatches and no
  validation errors.
- This is a synthetic presentation probe, not a game presentation loop; the
  average work is small while pacing/scheduling and occasional readback spikes
  dominate throughput; reports are single samples.
- Report: `docs/benchmarks/2026-12-06-present-loop.json`.

### Presentation loop review fixes (T-061/T-062)
- Resize events are counted independently of swapchain recreation; recreation
  reasons are split into explicit/out-of-date/suboptimal/resize. Deterministic
  `--resize-at`/`--resize-back-at` diagnostics exercise the path.
- The loop report records width/height, swapchain extent, format, present mode,
  readback support, recreate interval, unvalidated/paused frames and recreation
  reasons.
- Work time (upload/blit/readback/submit) and paced period are reported
  separately; precise sleep uses a short spin window. A 60 fps 640x360 sample is
  archived.
- The dead loop validation option was removed; `--validation` is documented as
  Vulkan API-layer validation, while readback validation is always attempted
  when supported.
- Fence resets are checked, blit format features are guarded, unused
  color-attachment usage is removed, upload scratch is reused, and minimized
  windows pause instead of aborting.
- Archived fallback and resize loop reports; 44 tests.
- T-062 accepted the loop as an experimental probe with no
  Critical/High/Medium findings. Documentation now reports the observed
  52-60 fps / 0.9-6.3 ms work range, single-sample variance, and
  `paused_frames` semantics.

### Test hardening
- Added a unit test that loads `vultra_d3d11_proxy.dll` and checks all four
  exports (`D3D11CreateDevice`, `D3D11CreateDeviceAndSwapChain`,
  `D3D11On12CreateDevice`, `VultraProxyGetRealDllPath`) and the System32
  forwarding path. 30 tests.

### Seeded stencil-state replay (T-118)
- Added `--translation-stencil-replay` and `--translation-stencil-replay-gate`
  for the captured Lethal Company stencil-only fullscreen draw.
- The capture has no color RTV or vertex buffer, 1920x1200
  `D32_FLOAT_S8X24`, read/write mask `0x12`, reference 16, EQUAL/ZERO/KEEP and
  identical all-zero stencil planes; the exact loader rejects a static capture.
- `--stencil-replay-seed` runs the captured state on a synthetic fullscreen
  triangle at the captured full-target viewport against 16/17/1 bands, expects
  0/1/1 (read mask, ZERO pass and write mask), and runs an internal NEVER
  control that must preserve the seed. Exact on RTX 5060, RTX 3050 and the AMD
  iGPU with zero validation errors; the gate exits 0.
- The loader pins triangle-list topology, no scissor, the full-target viewport,
  the captured Lethal Company VS/PS pair and read/write mask 0x12/reference 16;
  mutated manifests are rejected with specific reasons. The JSON records the
  captured stencil state and viewport.
- The gate fails closed on an altered stencil-after byte and on the unseeded
  static capture; a synthetic changing capture exercises the forced-fail
  control. New tests `stencil_replay_gate_policy`, `seeded_stencil_bands` and
  `stencil_replay_rejects_unsupported_capture`; 84 tests.
- This validates stencil state translation with seeded contents, not a
  game-authored stencil change or color output.
- A 2026-12-08 scan of ten pending Lethal Company captures found zero changed
  stencil bytes in every original capture; only a disposable mutation differs.
  Added `scripts/scan-stencil-capture.ps1` and `docs/STENCIL_CAPTURE.md` to
  screen a new capture. A gameplay draw that writes stencil is still required.

### D3D11 stencil readback self-test (T-119)
- Added `--stencil-readback-probe`: clear a synthetic `D32_FLOAT_S8X24` texture
  to depth 1.0 and a chosen stencil value, run the proxy's
  `CaptureDepthStencil` copy/staging helper, and verify the stencil byte at
  texel offset 4 and the 1.0 depth word.
- Uniform clears 0x5A/0xA5 on the RTX 5060, 0x3C on WARP and 0x7E at 640x360
  report zero mismatched texels and exit 0. This closes the uniform-clear
  readback doubt; a game-authored partial stencil change remains unobserved.

### DSV read-only-stencil and sample-mask capture (T-120)
- The full-draw manifest and `depth_probe.txt` now record
  `D3D11_DSV_READ_ONLY_STENCIL` and the OM sample mask obtained from
  `OMGetBlendState`.
- The stencil loader requires `stencil_read_only=0` and
  `sample_mask=0xFFFFFFFF`; the JSON reports both. A fresh Lethal Company
  capture (draw 926) records `read_only_stencil=0 sample_mask=4294967295` and
  the seeded replay/gate is unchanged.
- Mutating either field is rejected by
  `stencil_replay_rejects_unsupported_capture`; 84 tests.

### Synthetic MRT capture/replay (T-121)
- Added slot-aware RTV capture: `rtv_count`, per-slot format/extent/sample
  metadata, `rtvN_before/after.bin`, per-slot probes, per-slot blend state and
  the `VULTRA_DRAW_FULL_MRT` filter. The default write mask is now 15 when no
  blend state is bound.
- Added a `vultra_d3d11_app --mrt` mode that draws red target0 and blue target1
  into two 640x360 RGBA8 targets. The proxy capture matches the app's own
  staging readbacks byte-for-byte.
- Added `--translation-mrt-replay[-gate]`, `mrt_probe.vert/frag`, a control
  shader and a two-attachment Vulkan render pass that compares each target
  independently.
- Exact on RTX 5060, RTX 3050 and the AMD iGPU
  (`0x9d121f29b37f2b25`/`0x459a5e98ca69cb25`, 0/230,400 each, both changed,
  zero validation errors); the control changes all pixels and a one-byte
  alteration fails the gate. New tests `mrt_replay_gate_policy` and
  `mrt_replay_rejects_unsupported_capture`; 86 tests.
- Synthetic only: no depth, MSAA, per-slot blending, encoded outputs or real
  G-buffer shaders. Design and next steps: `docs/MRT_REPLAY.md`.
- Multi-target follow-up: `vultra_d3d11_app --mrt --mrt-count 3/4`, per-slot
  `rtv2_*`/`rtv3_*` capture manifests, `VULTRA_DRAW_FULL_MRT=3/4` exact-count
  filtering, `mrt_probe_multi.frag`, an N-attachment Vulkan render pass, a
  per-slot `mrt_slots` report and an all-target gate. Exact on RTX 5060, RTX
  3050 and the AMD iGPU for 2/3/4 targets (`0x9d121f29b37f2b25`/
  `0x459a5e98ca69cb25`/`0x24ec3681a1754325`/`0xb3f01229fd7df325`, 0/230,400
  each, every target changed, zero validation errors); every-target controls,
  one-byte target2 gate failure, filter mismatch rejection. 111 tests.
- Review fixes: before-image color-attachment read access, exact-two-target
  capture filter, `IndependentBlendEnable` inheritance, pinned
  scissor/sample-mask/rasterizer state, distinct-target rejection, viewport
  JSON and a capture-vs-app SHA-256 check. Review:
  `docs/reviews/2026-12-08-agent-10-mrt-replay.md`; follow-up
  `...-mrt-replay-followup.md` closed both Mediums.
- Expanded `mrt_replay_rejects_unsupported_capture` with scissor, sample-mask,
  fill, cull, independent-blend and identical-target mutations. Archived the
  three-target no-capture report and the synthetic DXBC pair (our own HLSL).

### Deterministic AFR presentation probe (T-122)
- Added `--present-afr` and `RenderAfrFrames`: unique frames are rendered on
  alternating GPUs with frame-specific seeds, compared byte-for-byte with the
  same seed on the primary GPU, and replaced by the primary frame on
  mismatch/failure.
- `PresentLoop` now accepts a precomputed frame sequence; the primary swapchain
  uploads, presents and readback-validates every frame at a paced FPS.
- RTX 5060 + RTX 3050: 60/60 presented/validated, 0 mismatches, 0 fallbacks,
  frames on GPU 0,1,0,1, 30.00 fps, p95 33.084 ms. RTX 5060 + AMD and RTX 3050
  + AMD: 30/30 each, 0 mismatches/fallbacks. Single RTX 5060: 30/30 with
  `single_gpu_fallback=true` and outcome `afr-loop-validated-single-gpu`. New
  test `afr_frame_assignment`; 87 tests.
- `--afr-force-fallback` corrupts one secondary pixel and archives the fallback
  path: 15/15 validated, 1 fallback, assigned GPUs 0,1,0, effective GPUs
  0,0,0. The report distinguishes assigned and effective frames and uses
  `afr-loop-validated-with-fallback`. The forced control requires at least two
  GPUs and two unique frames; `afr_frame_gpu` stays assigned for schema-1
  compatibility and `afr_frame_effective_gpu` records post-fallback GPUs.
- Precomputed and host-staged only: no live game AFR, temporal compatibility,
  concurrent GPU submission or zero-copy presentation. SFR remains the
  synthetic distributed-render benchmark.

### Instanced draw capture and replay (T-124)
- Immediate `DrawInstanced`/`DrawIndexedInstanced` and indirect hooks now capture
  full draws; manifests record `instances`, `start_instance`, the instanced draw
  type, and for indirect calls `indirect=1`/`indirect_bytes` plus
  `indirect_args.bin`. `VULTRA_DRAW_FULL_MIN_INSTANCES` filters captures using the
  argument-buffer instance count for indirect draws.
- Added `vultra_d3d11_app --instanced` (six vertices, three instances,
  `SV_InstanceID`), `--instanced-indexed` (six R16 indices),
  `--instanced-indirect` (20-byte args) and `--instanced-indirect-vertices`
  (16-byte args), plus `vultra_bench --translation-instanced-replay` using a
  zero-based `gl_InstanceIndex` and `vkCmdDraw(6,3,0,0)` /
  `vkCmdDrawIndexed(6,3,0,0,0)` / `vkCmdDrawIndexedIndirect(...,20)` /
  `vkCmdDrawIndirect(...,16)`.
- Exact `0xb4475d7c25a9e625`, 0/230,400 pixels in all four modes on RTX 5060,
  RTX 3050 and AMD iGPU; instance-count 2 control mismatches in all modes,
  index-count 3 and non-indexed vertex-count 3 each mismatch 64,800 pixels for
  the corresponding indirect path, and
  start-instance 1 is an equivalence control because the probe has no
  per-instance inputs. 109 tests.
- Design `docs/INSTANCED_REPLAY.md`. Synthetic instanced probes only;
  arbitrary/per-instance index buffers, multiple argument records,
  depth/blend/MSAA, real-game capture and deferred contexts remain open
  (T-094/T-095).

### DXBC-to-SPIR-V backend interface (T-012)
- Added `vultra::translate::TranslateDxbcToSpirv` and the
  `vultra_dxbc_spirv` CLI. The wrapper selects
  `VULTRA_DXBC_SPIRV_BACKEND` or PATH `vkd3d-compiler`/`dxbc_compiler`/
  `dxbc-spirv`, expands
  `{input}`/`{output}`/`{profile}` as separate process arguments, uses a
  configurable timeout (30 s default), and validates the SPIR-V magic/
  alignment/version/bound/schema before returning bytes.
- Built-in defaults match upstream tools: `vkd3d-compiler -b spirv-binary -o
  <output> <input>` and `dxbc_compiler <input> --spv <output>`; PATH discovery
  includes `vkd3d-compiler.exe`, `dxbc_compiler.exe` and `dxbc-spirv.exe`.
- Missing configured backends fail closed with `unsupported-backend`; malformed
  or empty output and nonzero backend exits are reported distinctly.
- CLI output/report writes still emit the JSON report on failure; `--output`
  and `--json` colliding, or an output equal to the input, are rejected with
  exit 2 before anything is overwritten.
- No backend is installed on this machine. The archived captured synthetic
  DXBC reports `unsupported-backend`; the mock backend tests exact default
  argument shapes, isolated PATH discovery, timeout, bad headers, CLI and
  process/argument/output plumbing only and is not shader-translation evidence.
  No real-game DXBC, semantic validation, pipeline creation, cache or replay
  integration. 120 tests. Fixed `RunProcess` to resume a suspended child even
  when job assignment fails (surfaced by the timeout test). Docs
  `docs/DXBC_SPIRV.md`; evidence `docs/benchmarks/2026-12-09-dxbc-spirv-*`.

### Steam library discovery (T-014)
- Added `DiscoverSteamLibrary`/`DiscoverSteamLibraryFromRegistry`: Steam root via
  HKCU/HKLM, `libraryfolders.vdf` and `appmanifest_*.acf` parsing, installed-state
  filtering, four-level executable resolution and warning collection.
- Added idempotent `ImportDiscoveredGames` profile creation and a launcher
  "Scan Steam library" action.
- Added `vultra_bench --scan-steam` for headless validation. Real scan: 3
  libraries, 66 manifests, 61 apps with executables, 56 unique executable candidates, 5 shared, 10 warnings; 20MTD, ATLYSS and
  Aperture resolved. Synthetic VDF/ACF tests cover malformed input and repeated
  import; 105 tests.
- Steam only; GOG/Epic, launch URIs and UI automation remain T-014a.

### Scheduler cost model and hysteresis (T-016)
- Added `vultra::sched` transfer-aware planning: measured per-GPU throughput and
  link rate produce partition weights, per-GPU compute/transfer/sync estimates,
  and an explicit single-GPU vs distributed decision.
- Added five targets (`balanced`, `max-fps`, `lowest-latency`, `low-power`,
  `max-utilization`) with policy-specific transfer weighting and minimum gains.
- Added confirmation/cooldown hysteresis; a strategy switch requires three
  consecutive evaluations above an 8% margin and then holds for exactly the
  configured number of evaluations.
- Added an explicit primary device (`--scheduler-primary`) and labelled
  `assignments` so partition slots cannot be confused with GPU indices.
- Fixed link latency out of the per-row weight and disabled both transfer and
  latency when the link rate is unknown.
- Added `vultra_bench --scheduler-plan` with measured calibration flags, a
  deterministic simulated-work trace and a JSON decision report.
- Measured calibration evidence: 1080p selects single GPU (-1.9%, the same
  direction as the measured 0.88x distributed render result); 4K-scale
  (synthetic scaling) selects distributed (+19.4%); low-power rejects a 19.1%
  gain; the AMD iGPU at an inferred 27.4 rows/ms selects single (-20.6%): its
  93-row tile takes 7.340 ms, already slower than the 6.361 ms single plan;
  a 120-frame trace makes four confirmed switches with 25-evaluation cooldowns.
- Design `docs/SCHEDULER_COST_MODEL.md`; fifteen new tests (104 total). The model
  executes no GPU work and is not yet wired into the benchmark planner or
  runtime (T-016a). The report schema is 2 after removing the redundant
  `initial_strategy` field and adding primary/assignment fields.
- T-016a adds opt-in `--benchmark render --scheduler-cost-model` integration:
  full-depth compute calibration, per-run GPU-to-host-visible link calibration,
  optional link/latency overrides, a `scheduler` report object, and
  `--scheduler-enforce` single-GPU skip (`distributed-skipped-scheduler`, exit
  0). The archived run selected distribution for both cases but both measured
  runs were slower (1080p +17.5% predicted vs 0.89x measured; 4K +26.0% vs
  0.93x), so it remains off by default; composition/serialization calibration,
  compute integration and runtime enforcement remain T-016b.

### Captured-frame AFR with a temporal guard (T-123)
- The DXGI swapchain proxy can write a bounded consecutive-frame sequence at
  Present (`VULTRA_PROXY_CAPTURE_DIR`, `VULTRA_PROXY_CAPTURE_FRAMES`) while
  keeping the existing per-Present checksum log. Raw game frames stay external.
- Added an RGBA/BGRA frame-sequence loader, conservative inter-frame
  changed-pixel/delta temporal analysis, and `--present-captured-afr`.
- Each captured frame is executed through an upload/copy/readback round-trip on
  its assigned GPU; incompatible or forced sequences use the primary GPU only.
  The paced presentation loop readback-validates every frame.
- Evidence from 16 real 20MTD 1920x1080 frames (max 0.68% pixels changed, max
  delta 178): 16/16 validated, alternating RTX 5060/3050, 0 mismatches, 30.00
  fps, p95 32.793 ms; 16/16 on RTX 5060+AMD. Forced and max-delta-100 controls
  select the primary-only fallback with 16/16 validated. New tests
  `captured_frame_temporal_metrics` and `captured_frame_sequence_load`; 89
  tests.
- Offline captured-frame AFR only: the temporal guard is a pixel-change
  heuristic, not TAA/motion-vector detection; GPU execution is a copy
  round-trip, and there is no live in-game AFR, concurrent submit or zero-copy.
- The cleanup guard now explicitly allows the two synthetic MRT DXBC files,
  which are compiled from in-repo HLSL and contain no game data, and scans
  `vultra-frames-*` directories for leftover raw frame captures.
- Review fixes: manifests must have contiguous indices from zero,
  `frame_NNNN.bin` names matching the index and nonzero checksums matching the
  stored bytes; malformed lines and partial loads are rejected; the capture
  truncates its manifest at the start of a new sequence; a one-frame sequence
  selects primary-only presentation; `--captured-afr-force-gpu-fallback`
  exercises per-frame secondary round-trip fallback (8/16 substituted, 16/16
  validated) and refuses single-GPU/one-frame/incompatible runs; GPUs are sorted
  deterministically; threshold flags require the mode; success/failure reports
  include capture dir, thresholds and force flags; allowed synthetic DXBC files
  are hash-pinned.

### Deferred-context draw capture (T-095)
- Replaced the process-wide D3D11 original draw table with one
  `ContextHookOriginals` table per patched vtable; hooks resolve the table from
  the calling context's live vtable, so immediate and deferred contexts cannot
  consume each other's original pointers (T-091 review H1).
- Installed the draw/state/indirect/`ExecuteCommandList`/`FinishCommandList`
  hooks on deferred contexts from `VultraDevice::CreateDeferredContext`, and
  kept the state-binding re-patch for restored vtable entries.
- Deferred `Draw`/`DrawIndexed` capture now stages vertex buffer 0, the index
  buffer, VS/PS constant buffers 0-7, the PS texture and the RTV before/after
  into the game's command list; it captures full blend state (including the
  second target and sample mask), depth/stencil state and rasterizer state.
- `FinishCommandList` attaches the produced command list without writing a
  manifest. `ExecuteCommandList` completes the capture only when the executed
  list matches; an unrelated decoy list does not publish or complete it.
  Manifests and `deferred_status.txt` are written only after execution, and
  failed staging reads zero their manifest byte counts.
- Added `vultra_d3d11_app --deferred` and
  `scripts/verify-deferred-capture.ps1`, which stage the proxies, record a
  64x64 indexed draw with blend-factor state, execute a decoy list first, and
  assert the capture association, constant-buffer bytes, full blend fields and
  centre pixels. Evidence:
  `docs/benchmarks/2026-12-09-t095-deferred-capture/`; design
  `docs/DEFERRED_CAPTURE.md`.
- Experimental and synthetic-only: no real-game deferred capture or Vulkan
  replay, single vertex-buffer slot, no deferred instanced/indirect capture, no
  depth/stencil readback, one capture slot at a time, and only base-device
  `CreateDeferredContext` is wrapped (K-062).
- Independent review accepted the scope as experimental
  (`docs/reviews/2026-12-09-agent-10-deferred-context-t095.md`). Follow-up fixes:
  vtable patching is serialized with a syscall-free fast path, the capture
  `AddRef`s the recording context (the probe releases it before execution),
  status counts successful CB readbacks, missing originals are logged, and the
  install path checks/logs completeness. The probe now also gates
  depth/stencil/raster state; 65/65 assertions. Remaining Low follow-ups are
  immediate/deferred directory collision, record-vs-execute staging timing and
  broader failure-path tests.

### Launcher report history (T-025)
- The Benchmark page now lists the ten newest `benchmark-*.json` reports,
  newest first, with timestamp, filename, host, workload and
  validated/legacy/review/unreadable status.
- Selecting a row loads that report through the existing
  `ParseBenchmarkReport` path, merges GPU participation by UUID/PCI, updates the
  "Last report" panel, status bar and activity log, and marks the row selected.
  A Refresh button re-enumerates the directory.
- Added `src/launcher/report_history.cpp` with bounded discovery, filename
  timestamp formatting, workload descriptions and selected-path marking, plus
  `report_history_discovery_and_selection` (ordering, limit, prefix rejection,
  timestamp formatting and selection). 127 tests.
- UI evidence: `docs/evidence/launcher-report-history-2026-12-09.png` shows the
  second-newest report selected and loaded, with the Last report panel and
  status bar updated.

### Automated launcher UI smoke test (T-024)
- Added `VULTRA_DATA_DIR` as an isolated data-root override for test/portable
  launcher runs; the normal `%LOCALAPPDATA%\Vultra` path is unchanged when unset.
- Added `Vultra.exe --ui-smoke <report.json> [--ui-smoke-select N]`. The real
  window uses `Ui::FindHit` to locate the Benchmark navigation and a specific
  report-history row, posts real `WM_LBUTTONDOWN`/`WM_LBUTTONUP` clicks at their
  logical centers, then verifies the active page, selected row, Last report
  path/timestamp, status bar, visible window and exactly-one-selection state.
  It writes `vultra_ui_smoke` JSON and posts `WM_CLOSE`; pass exits 0, failure 2.
- Added `scripts/smoke-launcher-ui.ps1`, which copies two archived reports into
  a temporary data root, runs the smoke mode, checks every JSON field and the
  process exit code, archives the result, and skips non-interactive sessions.
- Added CTest `vultra_launcher_smoke` (label `ui`). Locally CTest is 2/2
  (4.2 s unit + 2.4 s UI smoke); 127 unit tests remain. Evidence
  `docs/benchmarks/2026-12-09-t024-ui-smoke/`; design `docs/UI_SMOKE.md`.

### Performance overlay (T-017)
- Added an opt-in Settings toggle (`overlay_enabled`) and a separate topmost,
  no-activate tool-window overlay owned by the launcher. It does not inject into
  games, hook swapchains or read another process.
- The overlay shows the last parsed benchmark's average FPS/frame time, 1% and
  0.1% lows and frame-time graph from the new iteration-sample parser, result
  kind/mode/validation/legacy/mismatches, GPU/transfer/compose medians, speedup,
  participating GPUs with measured busy fraction, total VRAM and workload
  weight, plus live CPU and system RAM from standard Windows counters.
- Temperature, power, live game FPS, live VRAM usage and cross-GPU sync overhead
  are explicitly marked unavailable; no vendor telemetry SDK is bundled.
- Added `overlay_frame_stats_and_metrics` (lows, CPU delta math, GPU busy
  fractions, weights, single/distributed selection, empty report) and
  `overlay_enabled` config coverage. 128 tests; CTest 2/2.
- Evidence: `docs/evidence/launcher-overlay-settings-2026-12-09.png` and
  `docs/evidence/launcher-perf-overlay-2026-12-09.png`; design
  `docs/OVERLAY.md`.

### Addon manifest schema and validated loader (T-125)
- Added `vultra/addon/manifest.hpp` and `src/addon/manifest.cpp` with schema
  version 1 and SDK API version 1. Manifests declare an addon ID, name, dotted
  numeric version, kind, optional host-version range, optional entry-point
  metadata, capabilities, description, compatibility and permissions.
- Permissions are fail-closed: the host must explicitly grant each declared
  permission. Unknown, ungranted and duplicate permissions are handled
  explicitly; risky grants add warnings.
- The loader rejects schema/API mismatches, malformed versions, inverted host
  ranges, unsafe IDs, absolute or `..` entry points, oversized/non-regular
  manifests and malformed JSON. Directory scanning reads only
  `<addon>/addon.json`, skips symlinks/reparse points, ignores non-addon
  directories and rejects duplicate IDs.
- The loader never loads a DLL, creates a process, writes files, injects into a
  game or reads game state. Native addon code is untrusted; no sandbox is
  claimed.
- Tests: valid/no-permission/ungranted/unknown/risky/duplicate permissions,
  schema/API and host-version mismatches, malformed versions/kinds/IDs and
  traversal entry points, the reference manifest, plus directory scanning.
  133 tests; CTest 2/2.
- Reference manifest `examples/addons/example-telemetry/addon.json`; schema and
  security notes `docs/ADDONS.md`.

### Launcher Addons page and permission grants (T-126)
- Added an Addons navigation page that scans `%LOCALAPPDATA%\Vultra\addons`
  through `ScanAddonDirectory` with permission enforcement disabled for
  metadata inspection.
- Cards show valid/invalid manifests, ID/kind/version, capabilities, warnings,
  requested permissions, risky badges and a Grant/Revoke button. Invalid
  manifests cannot be granted.
- Grants update and persist `addon_permissions` in config immediately through
  `ConfigStore::Save`; ungranted manifests remain visible without being treated
  as malformed. The page never executes addon code.
- Added `addon_view` helpers and tests for grant toggling, view construction,
  risky flags, action encoding and invalid entries; config roundtrip covers
  permission persistence. 133 tests; CTest 2/2.
- UI evidence: `docs/evidence/launcher-addons-2026-12-09.png` (broken manifest,
  valid example, risky permissions, telemetry grant persisted and shown as
  Revoke).

### Versioned addon ABI and process-isolated host (T-127)
- Added `vultra/addon/abi.h` ABI v1: sized `VultraAddonInfo`/`VultraHostApiV1`
  structs, four DLL exports (`Query`, `Initialize`, `Run`, `Shutdown`) and
  capability-gated `has_permission`, `read_telemetry` and `log` callbacks.
- Added `vultra_addon_host.exe`, the only process that loads addon DLLs. It
  validates the manifest with fail-closed permissions, rejects traversal,
  reparse points, non-regular entry points, missing exports, ABI/ID/version
  mismatches, then runs/shuts down/unloads. Addon code is never loaded by the
  launcher or a game process.
- Added the minimal `example-telemetry` addon and a bad-ABI v2 test fixture. The
  example proves only `telemetry.read` is available when granted; `process.spawn`
  remains false.
- Added CTest `vultra_addon_host_smoke` covering granted execution in a
  separate PID, pre-load permission refusal, bad-ABI rejection and `..`
  traversal rejection. 133 unit tests; CTest 3/3.
- Evidence `docs/benchmarks/2026-12-09-t127-addon-host/`; design
  `docs/ADDON_ABI.md`.
- Process isolation contains crashes and keeps code out of the launcher, but it
  is not an OS sandbox. Permissions are API-level declarations; native code can
  still use user-level Win32/filesystem/network access. No launcher "Run addon"
  integration yet.

### Launcher-driven isolated addon execution (T-128)
- The Addons page now enables **Run isolated** only when a valid manifest declares
  an entry point, `vultra_addon_host.exe` is present and every requested
  permission is granted. The button stays disabled with the gate reason
  otherwise.
- Runs execute on a background future through `platform::RunProcess` with a 10 s
  timeout and a kill-on-close job. The launcher never loads the addon DLL.
- On completion the page shows the host pass/loaded/exit/duration/job status and
  the pretty-printed addon JSON response; host stderr is only treated as an
  error on failure. The activity log records pass, timeout and failure.
- Added `all_permissions_granted`/`runnable` coverage to the addon view tests.
  133 unit tests; CTest 3/3.
- Evidence: `docs/evidence/launcher-addon-isolated-gate-2026-12-09.png` (disabled
  before grant) and `docs/evidence/launcher-addon-isolated-run-2026-12-09.png`
  (granted example, job attached, JSON result, `process_granted=false`).

### Launcher-driven isolated addon execution (T-128)
- Addons page **Run isolated** is enabled only for a valid entry point, an
  available `vultra_addon_host.exe`, and every requested permission granted.
  Otherwise the page states why the run is disabled.
- Runs use a background future and `platform::RunProcess` with a 10 s timeout and
  a kill-on-close job; the launcher never loads the addon DLL.
- The result panel shows pass/loaded/exit/duration/job status and the
  pretty-printed addon JSON response; host stderr is only treated as an error on
  failure. Activity/status record pass, timeout and failure.
- Unit coverage adds `all_permissions_granted`/`runnable`. 133 tests; CTest 3/3.
- Evidence: `docs/evidence/launcher-addon-isolated-gate-2026-12-09.png` and
  `docs/evidence/launcher-addon-isolated-run-2026-12-09.png`.

### DXBC backend decision (T-129)
- Recorded ADR-059 and `docs/DXBC_BACKEND.md`: keep the checked external-process
  translator; `vkd3d-compiler` is the primary reference backend, with
  `dxbc-spirv`/`dxbc_compiler` secondary. Backends are user-supplied, discovered
  by explicit path/PATH, and validated with timeout/SPIR-V checks.
- vkd3d-shader is LGPL-2.1 and is not bundled or linked without a
  licensing/distribution review; ADR-009 remains in force. No `vkd3d-compiler`
  is installed; T-130 later exercised the secondary `dxbc-spirv` backend.

### Real external DXBC backend exercise (T-130)
- Built `doitsujin/dxbc-spirv` commit `2ecf5bc` (MIT) in a temporary tree with
  MSVC 19.52 and meson 1.12.1; the binary is not committed.
- Ran the real captured 20MTD VS/PS pair through `vultra_dxbc_spirv` with
  `VULTRA_DXBC_SPIRV_BACKEND` pointing at `dxbc_compiler.exe`. Both reports are
  `translated`, producing 4,388/852-byte SPIR-V 1.6 modules; `spirv-val
  --target-env vulkan1.3` passes both with no diagnostics, and a VS rerun
  reproduced the same output checksum.
- `vkd3d-compiler` remains unavailable and untested. The generated modules
  declare memory-model/buffer-device-address/float-control capabilities that
  Vultra's current device creation does not enable, so no pixel replay or
  runtime translation claim is made.
- Evidence: `docs/benchmarks/2026-12-09-t130-real-dxbc-backend/`.

### External-backend game-shader replay (T-131)
- Added `--game-shader-backend` to `--translation-game-shader`: captured DXBC
  is translated through `VULTRA_DXBC_SPIRV_BACKEND` and rendered with cb0/cb1
  bindings instead of the embedded hand-written GLSL. The D3D11 reference
  still loads the captured DXBC unchanged.
- Added an opt-in Vulkan 1.3 instance/device path for the backend's SPIR-V 1.6,
  enabling `bufferDeviceAddress`/`vulkanMemoryModel` and requiring
  `RoundingModeRTE`; existing probes remain on the 1.2 default.
- Added `StripDenormFlushToZero32` for devices that do not advertise
  `DenormFlushToZero`. NVIDIA exposes neither denorm mode, so the 32-bit
  execution mode/capability is removed and `denorm_flush_fallback=true` is
  reported. This is a compatibility path, not exact float-control semantics;
  it is unit-tested and the harness scene has no denormal inputs.
- Real 20MTD VS/PS replay: `game-shader-translated`, `max_delta=0`,
  `validation_error_count=0`, D3D11 reference `0x7e74e026bf3a2325`, Vulkan
  `0xca838611e1922325`. 134 tests; CTest 3/3.
- Evidence: `docs/benchmarks/2026-12-09-t131-external-dxbc-replay/`.
- Independent review (`docs/reviews/2026-12-09-agent-10-t131-external-replay.md`)
  accepted the scope: validation is now a success gate via `validation_clean`,
  the error count is refreshed on every `RenderSpirv` return, and the
  dxbc-spirv entry-point/binding assumptions are documented.

### External-backend full-draw replay (T-132)
- Added `--draw-replay-external-backend` and `--draw-replay-shader-dir` to the
  captured-draw replay. The captured draw's VS/PS hashes select the exact DXBC
  pair from the shader inventory; both are translated through the external
  wrapper.
- Added `RemapDescriptorSet` and moved the dxbc-spirv PS sampler/image
  decorations from set 0 to set 1, avoiding the VS cb0/cb1/cb2 UBO collision.
  Set 0 binds the declared 48/64/336-byte VS views (the captured files are
  48/176/368 bytes); set 1 binds separate sampler and
  sampled-image descriptors.
- The external draw path opts into Vulkan 1.3, applies the reported 32-bit
  denorm fix-up, and gates success on `validation_clean`.
- The captured 20MTD draw 1 (`DrawIndexed`, 6 indices, 1920x1080 RGBA8)
  replays exactly: `game-draw-replayed`, `max_delta=0`,
  `mismatched_pixels=0`, `rtv_changed=true`, `validation_error_count=0`, both
  checksums `0xd3bee66eb0f86325`, `denorm_flush_fallback=true`. 136 tests;
  CTest 3/3.
- Evidence: `docs/benchmarks/2026-12-09-t132-external-draw-replay/`.

### Live in-process external-shader replacement (T-133)
- `VULTRA_LIVE_RENDER_EXTERNAL=1` and
  `VULTRA_LIVE_RENDER_SHADER_DIR=<dir>` make `vultra_live_render.dll` load the
  captured draw's VS/PS from the shader inventory, translate both through
  `VULTRA_DXBC_SPIRV_BACKEND`, and use the external SPIR-V in the in-game
  shared-texture path.
- Reused the external draw layout: PS sampler/image at set 1, cb0/cb1/cb2 at
  set 0, and the reported 32-bit denorm fix-up.
- Enabled `vulkanMemoryModelDeviceScope` because the generated GPU-checksum
  compute SPIR-V contains Device-scope `OpAtomicIAdd` on the result storage
  buffer (VUID-RuntimeSpirv-vulkanMemoryModel-06265).
- Added DLL exports for validation count, translator, backend path and denorm
  fallback; the proxy logs them. External mode requires ABI 3 plus the
  translator/validation exports at load, verifies `external-backend` and a clean
  validation count after the shared or pixel render, and refuses the
  hand-written CPU/pixel fallbacks.
- In-game 20MTD draw 1: `live-render-shared-status=ok`, GPU checksum
  `253801eb904e01153e44ac6396e10102`, `validation-errors=0`,
  `translator=external-backend`, `external=verified`, `denorm-fallback=1`,
  `replace-shared-upload`/`replace-skip`.
- Missing-shader-dir, stale ABI 3 mock-DLL and non-shared pixel controls:
  external runs reject unverified helpers with zero `replace-skip`, while the
  real pixel path logs `live-render-external=verified` before `replace-upload`.
- ABI-3 shared-texture harness full readback: `reference_match=true`,
  `mismatched_bytes=0`, `max_delta=0`, checksum match, validation clean,
  `external_verified=true`, translator external. 140 tests; CTest 3/3.
- Validation-count capture no longer relies on a destructor mutating the return
  copy (Debug NRVO), and the live-shared harness restores its environment on
  every exit.
- Evidence: `docs/benchmarks/2026-12-09-t133-live-external-draw/`.

## Zero-readback architecture decision (ADR-060)

T-107a is approved for implementation: always run the real D3D11 draw, have
Vulkan write shared color plus a 1x1 pass/fail flag, and conditionally overwrite
the game RTV in a post-draw D3D11 pass. This removes the 16-byte GPU-to-CPU
checksum readback while preserving an exact real-draw fallback. It requires a
new helper ABI and is **not implemented**; the current pre-draw checksum gate
remains the experimental fallback. T-107b (live GPU resource residency) remains
dependent on live capture/shared resources. See `docs/T107_ZERO_READBACK.md` and
ADR-060.

## GPU flag and post-draw conditional overwrite (T-108 / T-107a)

- Live-render ABI 4 adds `VultraLiveRenderSharedFlagged`. It renders shared
  color, compares the GPU checksum sums with push-constant expected values in
  `image_flag.comp`, and writes 1 (match) or 0 (mismatch) to a shared 1x1
  `R8_UINT` texture without a checksum readback.
- The live-shared harness `--translation-live-shared-flag` reads the shared
  flag: correct checksum -> 1, wrong checksum -> 0, full color readback exact
  (`mismatched_bytes=0`, `max_delta=0`), validation clean.
- Opt-in `VULTRA_LIVE_RENDER_POSTDRAW=1` prepares shared color/flag textures,
  runs the real `DrawIndexed`, then a fullscreen D3D11 pass that samples the
  flag and overwrites the RTV or discards. D3D11 pipeline state changed by the
  pass is saved/restored.
- In-game post-draw evidence: `postdraw-prepared`, `postdraw-applied`, no
  `replace-skip`; a test-only RTV capture after the pass matched
  `rtv_after.bin` exactly (same SHA-256, 0 mismatched bytes). Poison controls
  prove both branches: correct -> `postdraw-flag=1` and exact snapshot; wrong
  -> `postdraw-flag=0` and all 2,073,600 pixels remain the poison color. The
  production path does not read the flag or checksum back.
- Review fixes: post-draw RTV format validation, sRGB shared-color support
  (helper/harness exact; real sRGB proxy target untested), render-target
  bind flags on the shared color texture, D3D adapter LUID enforcement, and
  restoration of VS/PS class instances, GS/HS/DS, predication, viewport count
  and scissor rects. Flagged-export negative cases were added.
- The pre-draw checksum gate under ABI 4 remains the default and still passes
  (`live-render-shared-status=ok`, `replace-shared-upload`/`replace-skip`).
  Only `DrawIndexed` is wired; independent review is requested.

## GPU-shared pre-draw RTV (T-109 / T-107b)

- ABI 5 adds `VultraLiveRenderSharedFlaggedLiveBefore`.
- Opt-in `VULTRA_LIVE_RENDER_LIVE_BEFORE=1` creates a shared NT-handle D3D11
  copy of the game RTV before the real draw, copies the target on the GPU,
  waits for the D3D11 queue, and passes the handle to the helper.
- The helper imports the shared RTV as `rt_format` (UNORM/SRGB) with
  `initialLayout = UNDEFINED` and a `GENERAL` first old layout (review fix),
  copies it
  into its internal color image with `vkCmdCopyImage`, and skips creation and
  upload of the 8 MB `rtv_before.bin` host-visible buffer.
- In-game 20MTD draw 1 logged `postdraw-live-before=applied`,
  `postdraw-prepared`, `postdraw-flag=1`, `postdraw-captured` and
  `postdraw-applied`; the target matched `rtv_after.bin` exactly.
- ABI 4 host-upload fallback remains only when ABI 5 is unavailable; an ABI 5
  call failure fails closed. Captured texture/VB/IB/CB uploads,
  the disk read/host vector and a persistent residency cache are still
  outstanding on the ABI 5 path.

## GPU-shared live VB/IB/CB bundle (T-109 / T-107b second increment)

- ABI 6 adds `VultraLiveRenderSharedFlaggedLiveResources`.
- Opt-in `VULTRA_LIVE_RENDER_LIVE_RESOURCES=1` (with post-draw and live-before)
  reads the live IA VB/IB and VS CB0-2, buffer-to-buffer copies them into a
  temporary raw-view D3D11 buffer, and compute-packs the bytes into a
  keyed-mutex shared `R8_UINT` texture.
- The helper imports the texture, acquires/releases the keyed mutex, copies it
  into one device-local buffer with `vkCmdCopyImageToBuffer`, and binds VB/IB/CB
  at the packed byte offsets. The captured VB/IB/CB host uploads are skipped.
- The packing compute shader is required because D3D11
  `CopySubresourceRegion` only copies between same-type resources; a direct
  buffer-to-texture copy produced an all-zero texture. A single shared-buffer
  bundle had already failed at `CreateBuffer` with `E_INVALIDARG`
  (`0x80070057`).
- In-game 20MTD draw 1 logged `postdraw-live-resources=prepared`,
  `postdraw-live-before=applied`, `postdraw-live-resources=applied`,
  `postdraw-prepared`, `postdraw-flag=1`, `postdraw-captured` and
  `postdraw-applied`; the target matched `rtv_after.bin` exactly and the helper
  validation log had no ERROR/VUID lines. The ABI 5 regression with
  `LIVE_RESOURCES=0` also passed.
- An ABI 6 call failure fails closed; ABI 5 live-before is used when the bundle
  or ABI 6 export is unavailable. The 64-byte texture upload, disk read/host
  vectors, host-visible upload buffers, per-frame bundle resources and
  persistent cache remain; only one game, draw, UNORM target and the RTX 5060
  are tested.
- Review fixes: the imported source images use `GENERAL` as the first old
  layout (D3D11 implied layout) while creation keeps `UNDEFINED`; the 64-bit
  pack layout rejects over-limit bundles with a boundary unit test; CS class
  instances and predication are restored; packing is gated on ABI 6; live IA
  stride/offset/index format must match the capture. A test-only poison control
  flips the first used index and produces `postdraw-flag=0` with the target
  intact. 142 tests.

## Persistent pack resource cache (T-109 / T-107b third increment)

- The ABI 6 pack keeps its compiled compute shader, 16-byte parameter buffer,
  raw-view staging buffer/SRV, shared texture/UAV/keyed mutex/resource and NT
  handle in a process-persistent cache. Size-dependent objects are reused while
  the layout's width/height/packed size match; a layout change recreates them.
- The per-call work that remains is the keyed-mutex acquire/release, live
  buffer-to-buffer copies, compute dispatch, D3D11 queue wait, compute
  state/predication save and restore, and the helper Vulkan call.
- Test-only `VULTRA_LIVE_RENDER_LIVE_RESOURCES_CACHE_SELFTEST=1` packs the same
  live state twice in one prepare, with a fake consumer performing the helper's
  acquire-1/release-0 handshake. Draw 1 logged `cache-miss`,
  `selftest-key-handoff`, `cache-hit`, `hits=1 misses=1`, `selftest`,
  `prepared`, flag=1 and an exact target with no validation errors. A
  poison-second control (`...CACHE_SELFTEST_POISON_SECOND=1`) yields
  `selftest-poison-second`, `postdraw-flag=0` with the target intact, proving
  the hit path refreshes texture contents. The normal cache path logs only the
  miss and also matches. Draw 4 (same shader pair, different start/base;
  unchanged RTV) passes as argument/ordinal coverage.
- Review fixes: packing is gated on live-before and a valid before handle;
  acquire/release/queue and failed ABI 8 helper calls invalidate the
  size-dependent cache objects; the returned bundle owns AddRef'd
  texture/resource and a duplicated NT handle; the cache is process-lifetime
  retained. A missing-shader helper run logs `failed`/`invalidated`, and a
  live-before-disabled run logs `live-before-unavailable` without packing.
- A second game remains blocked: the live wrapper only accepts the pinned 20MTD
  pair; Aperture needs a specialized live wrapper and MSAA resolve; Lethal
  Company fails the pinned pair before BC3/mips. The helper still creates a
  Vulkan instance/device/pipeline per call, and cross-frame cache hits are not
  exercised because the replacement fires once per process. 142 tests, CTest
  3/3.

## Per-frame replacement matching (T-109 / T-107b fourth increment)

- Added a separate frame draw ordinal used only by replacement matching. It is
  reset by a named auto-reset event signalled in both the D3D11 and DXGI
  swapchain Present/Present1 wrappers; draw hooks consume the event before
  matching. The global draw ordinal still drives logging/full-draw capture.
- Added `VULTRA_LIVE_RENDER_FRAME_LOG=1` to log frame resets and candidate
  count/start/base/VS/PS, and the
  `live_frame_ordinal_resets_on_present_signal` unit test.
- The 20MTD draw log has 12 frame segments, 11 consumed resets and 12 frame-1
  candidates. The exact captured Unity tuple occurs once and the single prepare
  is first-segment-only (`postdraw-frame=1 global=1`, flag=1, exact target). The
  Unity pair recurs at frame ordinal 0 in later segments with advancing
  `start/base`; the later frame-1 candidates are the invariant depth-background
  draw (`start=0/base=0`), which the ABI 6 wrapper does not support. The bench
  `frames_captured=11` is a swapchain backbuffer count, not a draw-segment
  count. Cross-frame cache hits and repeated handle imports remain unexercised;
  a specialized live depth-background wrapper (the only recurring draw with
  invariant arguments) or Aperture/MSAA support is next. Review corrections
  distinguish the one-time exact tuple from the recurring shader pair and
  document process-global/multi-context/Present2/event-failure limits. 143
  tests, CTest 3/3.

## Live depth-target preflight (T-109 fifth increment)

- Direct D3D11 `CreateTexture2D` for the D32_FLOAT_S8X24 depth target with
  `SHARED_NTHANDLE` (typed/typeless, with/without keyed mutex, zero/depth/SRV
  bind flags) returns `E_INVALIDARG` (0x80070057) on the RTX 5060.
- Legacy `D3D11_RESOURCE_MISC_SHARED` + `IDXGIResource::GetSharedHandle` (KMT)
  succeeds on the tested RTX 5060/NVIDIA run (not strictly runtime-validated;
  no AMD/Intel/WARP coverage). Added a test-only
  `VultraLiveRenderProbeDepthKmt` helper export that imports/binds the KMT
  handle as `VK_FORMAT_D32_SFLOAT_S8_UINT` with `D3D11_TEXTURE_KMT_BIT` and
  `TRANSFER_SRC` on a fresh validation-disabled device; it proves import/bind
  only (no transition/copy/content/stencil/render check).
- The recurring depth pair matched per frame: the import-only run has 10
  prepares, 9 observed KMT imports, 9 error lines, 0 observed failures (the
  10th probe outcome is unknown). The later transition/copy run has 2 prepares
  and 2 observed `kmt-copy-ok` lines with validation enabled and 0 failures.
  The probe now transitions the imported depth from `GENERAL` and copies both
  aspects into an internal attachment image; content/stencil correctness is
  still not checked. The preflight returned false (`live depth renderer not
  wired`), so the real draw ran (code-inspected). Added the 3-VB/IB/4-CB depth
  bundle layout and `live_depth_bundle_layout` test, including
  null/zero/overflow/dispatch boundaries. 144 tests, CTest 3/3. Review fixes:
  the KMT handle is treated as borrowed (no `CloseHandle`), preflight/helper/
  probe errors are distinct, and claims are scoped to the tested adapter. The
  ABI 7 depth renderer followed in the sixth increment; handle lifetime/reverse
  sync and actual cross-frame depth replacement remain outstanding.

## Live depth-background wrapper (T-109 sixth increment)

- ABI 7 `VultraLiveRenderSharedFlaggedLiveDepth` plus
  `VULTRA_LIVE_RENDER_LIVE_DEPTH_PREFLIGHT=1`: imports shared color/before/flag
  and the legacy KMT depth, transitions/copies both depth aspects, renders the
  20MTD depth draw with the captured invariant BC3/3VB/IB/4CB data, and writes
  the GPU checksum/flag. On flag=1 the existing post-draw fullscreen pass
  overwrites the RTV; the real D3D11 draw still runs.
- Clean-build in-game: 11 frames, 8 depth draws reached, 8
  `postdraw-live-depth=applied flag=1`, 8 `postdraw-applied`, 0 helper/depth
  failures, 0 Vulkan validation errors. A wrong-checksum control reached 7
  draws with 7 `flag=0`/`postdraw-flag=0` and 0 `flag=1`, so the shader
  discarded the overwrite. `flag=1` proves the four 32-bit GPU checksum sums of
  the rendered helper color match the captured `rtv_after`; it does not prove
  byte-exact pixels, the final presented RTV, a visual/frame capture, all
  frames, the live 3VB/4CB bundle, depth content/stencil, reverse sync or
  cross-vendor behavior.
- The probe requires an active validation messenger when validation is
  requested and checks submit/wait before releasing imported memory; the live
  path requires `VK_KHR_win32_keyed_mutex` and waits for device idle before
  reclaiming a failed submit. ABI 7 bumps the proxy cap and stale/bad-ABI
  fixtures; the live-shared harness accepts ABI 7. 144 tests, CTest 3/3.
- The live 3VB/4CB bundle, cross-frame depth cache, reverse synchronization,
  positive automated ABI 7 harness test and visual/reference comparison remain.

## Live depth bundle and cross-frame cache (T-109 seventh increment)

- ABI 8 `VultraLiveRenderSharedFlaggedLiveDepthResourcesStrided` plus opt-in
  `VULTRA_LIVE_RENDER_LIVE_DEPTH_RESOURCES=1` packs live IA VB0-2/IB/VS CB0-3
  into one shared `R8_UINT` bundle and binds them at the depth layout offsets.
  The legacy shared depth texture/KMT handle is cached across frames.
- Default ABI 7 path: 8/8 flag=1, depth cache 7 hits/1 miss, 0 validation
  errors. Live-bundle opt-in: 8/8 resources prepared, pack cache 7 hits/1 miss,
  8/8 flag=0. Live VB0-2/IB/CB1/CB3 match the capture; CB0/CB2 differ, so the
  captured `rtv_after` checksum is stale and rejection is correct.
- The default remains the accepted ABI 7 captured replay until a live reference
  gate exists. No positive ABI 8 flag=1 run, second game, cross-vendor coverage
  or GPU handle-leak measurement. 144 tests, CTest 3/3.

## Live depth reference gate (T-109 eighth increment)

- ABI 9 `VultraLiveRenderSharedFlaggedLiveDepthReference` plus
  `VULTRA_LIVE_RENDER_DEPTH_REFERENCE=1`: the depth helper runs after the real
  draw, imports a shared copy of the real RTV, and compares the helper and
  reference four-word GPU sums in `image_flag_compare.comp` (no CPU image
  readback).
- Clean-build: 12 frames, 9 gate runs, 9 applied, 9 `flag=0`, 0 copy/helper
  failures, 9 validation enabled+messenger lines, 0 errors. The gate is
  fail-closed; the live-bundle render is not yet identical to the real RTV.
- Likely mismatch: the still-captured PS SRV/BC3 texture or uncovered pipeline
  state; the live VB/IB/CB bundle is validated. Next: log both sum sets and add
  a test-only pixel diff, then a positive `flag=1` run.
- ABI 9 bumps the proxy cap/tests; the ABI 7 captured and ABI 8 strided exports
  remain. 144 tests, CTest 3/3.

## Positive ABI 9 live depth replacement (T-109 ninth increment)

- The earlier ABI 9 `flag=0` was a stale proxy read after the keyed-mutex
  release; the helper flag/sums were already matching. The flag log now reads
  while the mutex is held, and a test-only 16-byte readback logs both four-word
  sums and the helper flag.
- Clean-build: 11 frames, 8 gate runs, 8 helper `flag_result=1`, 8 reference
  `flag=1`, 8 `postdraw-flag=1`, 0 failures, 8 validation lines, 0 errors;
  helper/reference sums identical. First positive ABI 9 live-depth replacement
  for the tested draw/adapter.
- Still opt-in: always-on four-sum equality; test-only pixel diff is byte-exact, but no positive control
  pixel proof; no second game, AMD/Intel/WARP coverage or GPU handle-leak
  measurement. 144 tests, CTest 3/3.

## GPU selection for launcher runs (2026-12-10)

- The Dashboard GPU cards and Settings page now expose a per-device selection.
  Unselected devices never receive benchmark or bridge work, so an integrated
  GPU can be excluded without editing JSON or the command line.
- Added **Use all** and **Discrete only** actions. The latter excludes
  integrated/virtual devices in one click and leaves the previous selection
  intact when no usable discrete GPU exists.
- Selection changes save immediately to `rendering.selected_gpus` in
  `config.json` (Settings also saves the rest of the preferences). An empty
  list keeps the backward-compatible "all usable GPUs" behavior.
- `StartBenchmark` passes the selected list explicitly as `--gpus` whenever a
  selection is known, and automatically requests `--single-only` when only one
  GPU is selected. Host/shared-memory bridge runs require two selected live
  devices and fail closed on an empty selection instead of auto-selecting
  excluded GPUs.
- A saved list that matches no current usable device selects nothing rather
  than silently routing work to excluded devices; the user must select again.
  Legacy report data cannot overwrite the persisted selection, and the
  selection buttons stay disabled for legacy reports.
- The selection applies to Vultra child processes only. Games still launch
  unmodified; the live game renderer remains unimplemented, so per-profile GPU
  routing is not claimed.
- Real-hardware check: RTX 5060 + RTX 3050 selected, AMD Radeon iGPU excluded;
  `--gpus 0,1 --quick` produced `all_valid=true`, `distributed=true`, zero
  mismatched pixels and `selected=false` for GPU 2. A single selected GPU
  (`--gpus 1 --single-only`) produced `single-gpu-only` with only GPU 1
  participating. A seeded stale list (`selected_gpus=[99]`) selected nothing,
  showed "No GPU selected", and the bridge action refused without launching a
  child. A seeded launcher UI smoke reported
  `3 Vulkan device(s), 3 usable for benchmarking, 2 selected` with
  `gpu_selected=[0,1]`.
- 145 unit tests, CTest 3/3. Independent review accepted the feature after two
  fix rounds (`docs/reviews/2026-12-10-agent-10-t134-gpu-selection.md`).
  Evidence: `docs/benchmarks/2026-12-10-gpu-selection/`.

## Aperture 4x MSAA sRGB capture/preflight (T-135, 2026-12-10)

- Swapchain capture now resolves a multisampled backbuffer before staging. The
  old path created a multisampled staging texture and failed with
  `E_INVALIDARG` on Aperture's 4x `R8G8B8A8_UNORM_SRGB` swapchain.
- Capture diagnostics now report stage, format, extent, sample count and buffer
  index on failure.
- Opt-in `VULTRA_LIVE_RENDER_APERTURE_PREFLIGHT=1` calls `ResolveSubresource`
  on the live 4x sRGB RTV into a shared texture; resolved pixel contents are not
  read back or validated. The game's D3D11 device rejects NT-handle + keyed-mutex texture creation at create-texture, so
  the legacy KMT handle path is used after the fallback. The test-only path
  matches global draw ordinal 10; normal per-frame replacement is unchanged.
- Real Desk Job run: 12 frames captured, format 29, 0 capture errors, checksums
  `0xd395e456e4e72325` / `0x3f6f41105ca8d063`; full draw-10 manifest has
  `rtv_samples=4` and full-target scissor; preflight logs
  `resolved-legacy width=1280 height=720 format=29 samples=4` on the RTX 5060
  (LUID `00000000:000104dd`).
- Synthetic non-MSAA app capture still validates. No Vulkan import, sprite
  replacement, cross-vendor coverage or synthetic MSAA regression test yet.
  145 tests, CTest 3/3. Evidence:
  `docs/benchmarks/2026-12-10-aperture-msaa-preflight/`.

## Aperture KMT color import (T-135 increment 2, 2026-12-10)

- `vultra_live_render.dll` ABI 10 adds `VultraLiveRenderProbeColorKmt`. It
  imports the legacy D3D11 KMT color texture, copies it to a host-visible
  Vulkan buffer and computes the same four-word checksum as the proxy.
- The Aperture preflight reads the resolved D3D11 texture back, calls the
  helper and logs expected/actual sums. Clean-build run: `match=1`,
  expected/actual `56bf7d97,36a2a9e2,166ed019,983f19f9`, 0 Vulkan validation
  errors.
- The Aperture sprite is not yet rendered into the imported image, written back
  to the real RTV or compared against the live post-draw target. One adapter,
  one draw. Build `2026-12-10T14:13:47Z acc052391138`; the helper was staged
  next to the game because Smart App Control blocks loading the new unsigned
  helper from the repository path. The clean test binary is blocked by the same
  policy; 146 tests pass. CTest is 2/3 because Smart App Control blocks the unsigned bad-ABI addon test DLL; the live-shared harness validates helper ABI 10 with validation enabled (`outcome=validated`, checksum/reference match, 0 validation errors).
  Evidence: `docs/benchmarks/2026-12-10-aperture-color-import/`.

## Aperture live sprite replacement (T-135 increment 3, 2026-12-10)

- ABI 10 adds `VultraLiveRenderApertureSpriteToKmt`: the helper replays the
  captured sprite, uploads the rendered sRGB pixels into a legacy KMT color
  texture through Vulkan, and returns the checksum.
- The proxy creates a shared KMT sprite target, resolves the real post-draw 4x
  MSAA RTV as a live reference, reads both back through D3D11, and only blits the
  sprite into the real MSAA RTV when the four-word checksums match.
- Real Desk Job run: `prepared`, `match=1` (reference=sprite=
  `56bf7d97,36a2a9e2,166ed019,983f19f9`), `replaced`, 0 Vulkan validation errors.
  Fail-closed on mismatch, helper/readback failure or blit failure.
- Limits: the final RTV is not read back after the blit; the sprite uses the
  captured before-image/BC1/CB0 rather than general live Aperture state; one
  draw/title/adapter. Evidence build `e05c0d8f2880-dirty` (source `cb04161`);
  later fresh binaries were blocked by Smart App Control. 146 tests passed
  before the post-blit diagnostic experiment.
  Evidence: `docs/benchmarks/2026-12-10-aperture-sprite-replace/`.

## Aperture sprite overwrite verification and review fixes (T-135 increment 3b, 2026-12-10)

- Fixed the independent review findings on the sprite blit: all RTVs/DSV,
  VS/PS/GS/HS/DS shader class instances, predication, IA/OM/RS state, PS SRV
  slot 0 and all 16 viewports/scissors are saved and restored; OM UAVs,
  including slots above the D3D11.0 limit, are preserved with
  `D3D11_KEEP_UNORDERED_ACCESS_VIEWS` (`NumUAVs=0` would unbind them); round-2
  review later found KEEP does not preserve UAV slots below `NumRTVs`, so this
  mechanism is superseded by the no-rebind fix below; the
  blit calls the proxy's original `Draw` so it no longer consumes a game draw
  ordinal.
- The post-blit target is resolved and read back. With the target cleared to
  magenta, the poison readback verifies the clear changed the checksum
  (`poison=1 changed=1`), and `post-blit-match=1` with post=sprite=
  `56bf7d97,36a2a9e2,166ed019,983f19f9`; `replaced` is logged only on that
  match. A forced wrong-sprite run logs `match=0` and `discarded-mismatch`.
  The verification resolve targets a pre-cleared verification texture (reused,
  not freshly allocated) and
  device removal is checked after each resolve.
- Replay validation is required and logged before the KMT import
  (`messenger=1 validation_errors=0`); non-coherent upload memory is flushed;
  replay and import select the same adapter LUID and fail closed without one;
  the unused shared reference texture is removed; the first KMT barrier now
  uses `VK_IMAGE_LAYOUT_UNDEFINED` because the transfer overwrites the image.
- Added a WARP D3D11 test that verifies the blit restores PS SRV/RTV/DSV/UAV/
  predicate/VS/PS/blend/stencil/rasterizer/viewport/scissor state and writes
  the source color to the resolved target.
- Clean build `403bec4a53d4` at commit `403bec4`: 149 tests, 0 failures; both
  Aperture runs had 0 Vulkan validation errors. The H1/M1/L1/L2 follow-up is
  commit `4d24f50`; its evidence build (`2026-12-10T16:55:10Z
  273459ebb2fd-dirty`) is source-identical because Smart App Control
  enforcement blocked executing the clean rebuild. 149 tests pass on that
  same-source build; both controls reproduced the same checksums with 0
  validation errors. No clean-`4d24f50` execution is claimed.
- Limits: one title/draw/adapter; captured-state replay, not general
  translation; the poison flag is diagnostic and clears the real target.
  Evidence: `docs/benchmarks/2026-12-10-aperture-sprite-verify/`.

## Aperture sprite blit round-2 fixes (T-135 increment 3c, 2026-12-10)

- Removed both `OMSetRenderTargetsAndUnorderedAccessViews` calls from
  `BlitColorTextureToRtv`. The helper now requires the requested target to be
  the sole bound RTV and fails closed otherwise; it draws with the existing OM
  state and disables depth with a temporary depth-stencil state. This preserves
  every OM UAV binding structurally, including a slot-0 UAV in a 0-RTV state
  that `D3D11_KEEP_UNORDERED_ACCESS_VIEWS` cannot restore.
- The post-blit sentinel is selected from eight solid colors and must have a
  different CPU checksum from the sprite; `post_match` also requires
  `post_checksum != verify_checksum`, and a collision logs
  `discarded-verify-sentinel-ambiguous`.
- WARP coverage: pinned `D3D_FEATURE_LEVEL_11_0`, added the 0-RTV + UAV-slot-0
  fail-closed case and the zero-viewport/scissor restore check. Final suite:
  151 tests, 0 failures on the live-run build. An earlier run failed only
  `cli_rejects_out_of_range_scheduler_gpu`, whose child `vultra_bench.exe` was
  blocked by Smart App Control (CodeIntegrity event 3077); the final rerun
  passed.
- Round-3 review follow-up adds
  `aperture_sprite_blit_rejects_non_slot_zero_states`: two bound RTVs fail
  closed with both preserved, a sole non-null RTV in slot 1 fails closed, and a
  UAV in slot 3 survives a successful blit. The suite then registered 152 tests;
  on that build every Aperture test passed but 150/152 ran because Smart App
  Control blocked loading the freshly linked `vultra_live_render.dll` for
  `live_renderer_abi_errors` and `live_renderer_rejects_malformed_capture`
  (event 3077). This is an environment block, not an assertion failure.
- The no-rebind/sentinel path was executed live on the same source (build
  `2026-12-10T18:08:07Z 23acff5e58cc-dirty`; the working-tree changes were
  committed unchanged as `4743784` immediately after link). Normal and poison
  runs both `replaced` with `post-blit-match=1`; the poison clear changed the
  target (`poison=1 changed=1 checksum=58cb8c61,f8316c25,aa753065,1b69edd2`)
  and the post resolve returned `56bf7d97,36a2a9e2,166ed019,983f19f9`; a forced
  wrong-sprite run logged `match=0`/`discarded-mismatch`. All helper logs report
  `control=0/1 validation_enabled=1 messenger=1 validation_errors=0`. The
  captured sprite draw reports one non-null RTV (`rtv=1`); the successful
  `replaced` outcome confirms the slot-0 sole-RTV check passed, and the next
  draw is index 11 (the blit adds no draw ordinal). This is one
  title/draw/adapter; no live UAV-bound case was exercised, so UAV preservation
  is structural plus the WARP 0-RTV/UAV-slot-0 test.
- Evidence and review:
  `docs/benchmarks/2026-12-10-aperture-sprite-verify/` (historical `4d24f50`
  contract), `docs/benchmarks/2026-12-10-aperture-sprite-norebind/` (current
  contract), `docs/reviews/2026-12-10-agent-10-t135-sprite-blit-r2.md`,
  `docs/reviews/2026-12-10-agent-10-t135-sprite-blit-r3.md` (round-3 review:
  accepted; L1/L2/L4 corrected, L3 documented).

## Aperture per-frame sprite replacement (T-135 increment 3d, 2026-12-10)

- Added opt-in `VULTRA_LIVE_RENDER_APERTURE_SPRITE_PERFRAME=1`: the Aperture
  sprite match uses the within-frame draw ordinal instead of the process-global
  ordinal, so the post-draw replacement can run once per frame. The default
  sprite path and the preflight keep the global ordinal, and every match still
  requires the captured arguments, viewport, topology, scissor and VS/PS hashes.
- Investigation: a 12-second manual run with frame logging and DXBC capture
  logged 8,859 draw-log lines, 80 `postdraw-frame-reset` lines, 8,775 draws and
  48 hits of the sprite shader pair, one in each of the 48 frames where the pair
appeared, at within-frame ordinal 0 (80 resets total).
  Present/Present1 frame resets work; the earlier 12-draw log was short because
  the 10-frame capture threshold stopped the game early.
- Live run (build `2026-12-10T19:08:57Z ef111cb27d01-dirty`,
  `VULTRA_DRAW_REPLACE_INDEX=0`): 11 frames, 0 capture errors, 6 sprite matches
  prepared, 4 `match=1`/`replaced` with `post-blit-match=1`, and 2
  `match=0`/`discarded-mismatch` on a different live reference
  (`522d282b,eab9d591,8d65f21c,b15a7d11`); all six helper replays report 0
  validation errors. The helper still creates a Vulkan device per replacement.
- Tests: 153 registered; the new `aperture_per_frame_match_truth_table` passes.
  The truth-table build runs 149/153 because Smart App Control blocks four
  freshly linked binaries (`vultra_dxbc_spirv.exe` for two CLI tests,
  `vultra_d3d11_proxy.dll`/staged copy for two proxy tests); the pre-truth-table
  binary passed 152/0 on a rerun. These are environment blocks, not assertion
  failures.
- Evidence: `docs/benchmarks/2026-12-10-aperture-sprite-perframe/`.

## Frame-range D3D11 draw capture (T-136, 2026-12-10)

- Added `VULTRA_DRAW_FULL_RANGE=start-end`: each draw in the inclusive range is
  captured into `base\draw_<ordinal>` and appended to `frame.txt` in draw order.
  The one-shot capture guard and the `VULTRA_DRAW_FULL_MATCH_SKIP` filter are
  bypassed only in range mode.
- Added `vultra_bench --translation-frame-validate --draw-capture-dir <dir>
  [--json <path>]`: parses each draw manifest, groups draws by render-target
  format/extent/samples and verifies `rtv_after[N] == rtv_before[N+1]` for
  consecutive draws on the same target. A mismatch reports `draw chain
  mismatch` and exits 2.
- Unit test `frame_capture_validation_checks_rtv_chain` covers a valid
  two-draw chain and a mutated-before negative.
- Live 20 Minutes Till Dawn run (build
  `2026-12-10T20:10:46Z 75e7b15040df-dirty`, source `6f6f1b4`): range 0-2,
  3 draws, 1920x1080 RGBA8, one target group, 2 chained pairs, 0 mismatches,
  `valid=true`. A wider 0-4 range captured 5 draws but failed at the 2-3 pair;
  the cause may be an intervening clear/copy or a same-format resource switch
  that the draw-only capture cannot distinguish.
- This is capture coverage and chain validation, not a Vulkan replay or
  composition of the frame. The 162 MB binary capture is not committed; it is
  reproducible with the recorded environment. 154 tests; the final full rerun passed 154/0, the latest rebuild blocked four freshly linked proxy/CLI binaries under Smart App Control, and the frame test passes.
- Evidence: `docs/benchmarks/2026-12-10-frame-range-capture/`.

## Two-draw Vulkan frame-sequence replay (T-137, 2026-12-10)

- Added `vultra_bench --translation-frame-sequence --draw-capture-dir <dir>` and
  `RunCapturedFrameSequence`: the frame validator runs first, then each draw is
  replayed through the existing per-draw Vulkan paths with the previous rendered
  image written as the next draw's `rtv_before`; the final image is compared
  with the last captured `rtv_after`.
- The replay result exposes `rendered_pixels` for the color, sprite, depth and
  other paths.
- Opt-in test `frame_sequence_replays_opt_in_chain` replayed an existing 20MTD
  draw-1 Unity sprite and draw-2 depth-background chain: draw 1
  `game-draw-replayed` match=1/delta=0, draw 2 `game-depth-background-replayed`
  match=1/delta=0, final `frame-sequence-replayed`, zero mismatched pixels. The
  chain is byte-identical (`17705F08...`).
- The sequence CLI executed with `--validation` (exit 0,
  `validation_clean=true`, 0 errors); the proxy DLL remains Smart App
  Control-blocked for new game capture. 156
  tests, 2 failures, both SAC proxy-DLL blocks; both sequence tests pass,
  including the perturbed-feed control (inverting the first replay's RGB makes
  draw 2 fail on all 2,073,600 pixels).
- This is a two-draw host-memory composite, not a general full-frame replay;
  clears, copies, resolves and a stable target identity are not captured;
  T-138 later added clear/copy/resolve capture and stable IDs, and T-139
  applies clears.
- Evidence: `docs/benchmarks/2026-12-10-frame-sequence-replay/`.

## Frame event capture and stable IDs (T-138/T-139, 2026-12-10)

- Hooked `ClearRenderTargetView`, `CopyResource`, `CopySubresourceRegion` and
  `ResolveSubresource` (vtable slots 50, 47, 46 and 57). Events append to
  `VULTRA_FRAME_EVENTS` or `<VULTRA_DRAW_FULL_DIR>\frame_events.txt` with
  `at_draw`, stable RTV/resource IDs, clear colors and copy/resolve
  subresource fields.
- Full-draw manifests now carry `rtv_id` and `rtv_resource_id`. The WARP test
  `frame_events_record_clear_copy_resolve_ids` covers clear, copy,
  copy-subresource, resolve and RTV ID stability.
- Live 20MTD range 0-2: 3,216 process-wide events, 33 in range (one clear at
  `at_draw=0`, copies at 0-2), all three manifests `rtv_id=1
  rtv_resource_id=14 rtv_format=28`; the frame validator reports `valid=true`
  with 2 chained pairs. 158 tests, 0 failures on the executed build. The
  162.9 MB binary capture and full event log are not committed.
- `RunCapturedFrameSequence` applies between-draw `clear` events to the
  intermediate image before the matching draw, requires `rtv_id` on every draw
  manifest and matches the event's `rtv_id`. The opt-in test inserts a magenta
  clear at `at_draw=2`; it executed with `applied=1` and a final mismatch of
  2,073,600 pixels. The captured 0-2 clear is before the first draw, so its
  sequence is unchanged.
- Evidence: `docs/benchmarks/2026-12-10-frame-events-capture/`.

## Frame-sequence event guards (T-140, 2026-12-10)

- `RunCapturedFrameSequence` now classifies every event in the replay window.
  Pre-first and wrong-`rtv_id` clears are skipped and counted in
  `skipped_clears`; matching clears require single-sample `R8G8B8A8_UNORM` (28)
  or fail `unsupported-format`; copies/resolves that write the replayed
  resource fail `unsupported-event` and increment `unhandled_events`;
  read-only copies/resolves are left to the per-draw capture; missing
  `rtv_resource_id`, malformed event lines, unknown event types and disagreeing
  stable resource IDs fail closed. The result JSON carries the new counters.
- Executed on the synthetic two-draw fixture: matching clear `applied=1` with a
  2,073,600-pixel mismatch; non-matching and pre-first clears `applied=0`,
  `skipped=1`, exact match; read-only copy `unhandled=0`, match; writing copy
  and resolve `unsupported-event`, `unhandled=1`; format 87
  `unsupported-format`; missing resource ID `unsupported-capture`. The
  review-fix build executed 163 tests, 0 failures; an earlier build was
  intermittently Smart App Control-blocked, and the malformed/mixed-ID/MSAA
  cases also ran through the `vultra_bench` CLI. Test-only evidence; no live
  replay.
- Evidence: `docs/benchmarks/2026-12-10-frame-sequence-guards/`.

## Live 806-810 capture assessment (T-141, 2026-12-10)

- Targeted `VULTRA_DRAW_FULL_RANGE=806-810` to place the earlier `at_draw=808`
  clear between draws. The run captured 5 draws, 17 shaders and 3,207 events
  (48 in range) but no in-window clear; draw ordinals shift between runs.
- The frame validator originally accepted the capture as one target group with
  4 chained pairs, but the manifests alternate resources 29 and 32. T-142's
  resource-aware grouping now reports two groups, and the sequence rejects it
  at the one-group preflight.
- Two draws use the supported Unity sprite pair; three use an unsupported pair.
  The ~260 MB draw binaries and DXBC files are not committed. No replay was
  attempted. Evidence: `docs/benchmarks/2026-12-10-live-806-810-assessment/`.

## Resource-aware frame validation (T-142, 2026-12-10)

- `ValidateCapturedFrame` groups draws by stable `rtv_resource_id` when present,
  falling back to format/extent/samples only when IDs are absent; malformed IDs
  fail closed. The live 806-810 capture now reports
  `target_groups=2`/`chained_pairs=3`; the sequence rejects it at the one-group
  preflight.
- `frame_capture_groups_by_resource_id`: three same-shape draws on resources
  32/29/32 produce two groups and one intra-resource chain; perturbing the
  second 32 draw produces a chain mismatch. Mixed ID coverage and malformed IDs
  are also covered. `frame_sequence_rejects_multi_group_capture` uses distinct
  RTV IDs (10/11/12) and asserts the one-group rejection. 164 tests, 0 failures.
- Evidence: `docs/benchmarks/2026-12-10-live-806-810-assessment/`.

## Frame-sequence image export (T-143, 2026-12-10)

- Added `WriteBmp32` and `--frame-sequence-image <bmp>`; the final replay image
  exports as a 32-bit bottom-up BGRA BMP. The JSON carries `image_exported`,
  `image_path`, `image_width`, `image_height`, `image_checksum` and
  `image_error`.
- The 1920x1080 synthetic two-draw image is 8,294,454 bytes, SHA-256
  `B7AAD88A...`; `image_checksum=0xf2c6d30f04050f96` matches the final rendered
  checksum. 165 tests, 0 failures. The 8.3 MB image and fixture binaries are
  not committed. `WriteBmp32` flushes/closes before success and removes partial
  files; a failed final draw exports its own attempted image, never an earlier
  draw's (corrupt-reference control); an early copy/setup failure exports no
  image and sets `image_error` (locked-file control). Evidence:
  `docs/benchmarks/2026-12-10-frame-image-export/`.

## Draw-log stable IDs (T-144, 2026-12-10)

- `LogDraw` records the first non-null bound RTV's stable `rtv_id` and
  `rtv_resource_id`, so a cheap metadata-only run can find consecutive
  same-resource draw ranges. The draw-log path cache is resettable for tests.
- The WARP draw-log test sets the path before `InstallDrawHooks` and checks ID
  stability across repeated draws, a distinct second target and a slot-0-hole
  draw. Executed: 165 tests, 0 failures; the logged IDs are 1,1,2,2. A live
  metadata scan produced no log under the Device Guard block.
- Documented the frame-range capture/validation/replay pipeline in
  `ARCHITECTURE.md` and ADR-062, including the fail-closed event rules and the
  explicit non-goals (general translation, full-frame replay, presentation).

## External-backend frame-sequence replay (T-145, 2026-12-10)

- `RunCapturedFrameSequence` accepts `shader_dir`/`external_backend` and passes
  them to each per-draw replay. The sequence CLI reuses
  `--draw-replay-external-backend --draw-replay-shader-dir`; JSON carries
  `external_backend`, `shader_dir` and per-draw `translator`.
- The opt-in sequence test covers the missing-shader-dir failure and either an
  unavailable-backend failure or the textured-Unity-only rejection. Executed:
  165 tests, 0 failures; CLI missing-shader-dir exits 2, and the 806-810
  inventory attempt exits 3 with `unsupported-backend` at draw 1 without a
  configured backend; with `VULTRA_DXBC_SPIRV_BACKEND` pointing at a built
  `dxbc_compiler.exe`, draw 1 translates and draw 2 is rejected by the
  textured-Unity-only limit. No full-chain external replay yet; the 2593-2602
  capture succeeded (T-146) but replay fails at depth-testing.

## Live 2593-2602 single-resource chain (T-146, 2026-12-10)

- Captured 10 draws on resource 25 (`rtv_id=2`, 1600x900 RGBA8). The validator
  reports `target_groups=1`, `chained_pairs=9`, 0 mismatches.
- The only clear is at `at_draw=2593`, the first draw, and is skipped. The
  sequence fails at draw 2593 with `depth-testing captures are not supported`.
- A 2592-2602 attempt shifted the draw pattern to three target groups and no
  2593 clear; it is not sequence evidence. A temporary depth relaxation exposed
  the generic path's fixed Unity CB layout (`vs_cb2.bin` 176 bytes vs 336), so
  arbitrary external draws need a generic CB/depth path. The ~347.5 MB binaries
  are not committed. Evidence: `docs/benchmarks/2026-12-10-live-2593-chain/`.

### Known limitations
See `KNOWN_ISSUES.md`. This is a development milestone, not a production runtime.
Translation layers, VGIR, true peer-to-peer Bridge transfers, distributed
presentation and the overlay are not implemented. Same-device Win32
external-memory import, host staging and shared host memory exist; `OPAQUE_WIN32`
is not a cross-device path. Game support remains experimental: opt-in
captured-state paths exist for 20 Minutes Till Dawn and Aperture Desk Job; there
is no general game translation layer.
