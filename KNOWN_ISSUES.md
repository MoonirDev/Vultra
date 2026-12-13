# Vultra — Known Issues and Limitations

## Environment / Vulkan bootstrap
- **K-001** The development machine has no Vulkan loader in `System32` and no
  `HKLM\SOFTWARE\Khronos\Vulkan\Drivers` registration. Vultra's dynamic loader
  locates `vulkan-1-x64.dll` and `nv-vk64.json` inside the NVIDIA DriverStore.
  This is verified working for this machine but is not a general solution; on
  normal systems the standard loader/ICD search path is used. No system files
  are modified.
- **K-002** The NVIDIA driver's loader emits a warning about a differing
  `nvoglv64.dll` path case; it is benign on this machine and logged only.

## Benchmark / validation
- **K-003** Render and compute distribution read each GPU tile back to host
  memory and compose on the CPU. GPU busy time excludes readback; wall time
  includes submission, readback and composition (compose was 3.05 ms in the
  original 4K run and 3.25-3.28 ms in the post-review 4K run). The per-GPU
  readback critical path is reported separately.
- **K-004** A three-GPU cross-vendor quick run (2 NVIDIA + AMD integrated) now
  validates compute and render exactly. Discrete AMD/Intel GPUs, 4K cross-vendor
  and other vendor combinations remain untested. Render validation reports exact
  checksums and pixel mismatches rather than claiming universal bit-exactness.
- **K-005** Power, temperature, clocks and fan measurements are not collected.
  The UI must not display fabricated values.
- **K-006** The compute workload is intentionally synthetic. Its scaling is not a
  prediction of game performance.
- **K-013** On this machine, multi-GPU end-to-end time is slower than single-GPU
  despite exact validation; the GPU phase is only modestly faster in the final
  4K run (1.19x compute, 1.06x render). Recorded wall-clock speedups include
  0.24x/0.61x (original 4K run), 0.21x/0.52x (final schema-2 4K rerun),
  0.04x/0.80x (pre-review launcher quick run) and 0.46x/0.88x (post-review
  launcher quick run). The RTX 3050 was
  observed at PCIe 1.0 x4 at idle (max 4.0 x16), and per-GPU readback varied
  substantially between runs. The machine owner has identified this as an
  external link/hardware issue with a fix pending. The benchmark planner still
  models compute throughput only; the T-016 transfer-aware model is not wired in
  yet (T-016a).
- **K-016** Validation-layer runs are not automated in CI. A manual
  `--validation` smoke run completed with the layer enabled, zero validation
  errors and exact output
  (`docs/benchmarks/2026-12-06-post-review-validation-quick.json`), but CI does
  not yet require this on every change.
- **K-017** Compute benchmarks use a dedicated compute family and queue when the
  GPU exposes a distinct timestamp-valid family, and fall back to the graphics
  queue otherwise. The timestamp-less split-family fallback is not
  hardware-tested on this machine; devices with no compute-capable family are
  rejected.
- **K-018** Schema-1 reports do not contain the `workload`,
  `multi_gpu_requested` or `distributed_validated` fields. Their configuration
  is recorded in `BENCHMARKS.md`; the launcher labels them `unverified` and does
  not claim suite-level validation. New schema-2 reports are self-describing.
- **K-019** Launcher benchmark children are created suspended, attached to a
  kill-on-close job, then resumed. If job creation or attachment fails, the
  process is resumed without the job and the launcher logs a warning; the child
  can outlive the launcher in that environment. The pre-attachment suspended
  window is very small but not eliminated.
- **K-020** The initial window size is now DPI-scaled, but high-DPI layouts have
  not been rechecked at 125%/150%. The earlier status-line clipping has not been
  reproduced on the 96-DPI post-review screenshot.
- **K-021** The build ID is generated when CMake configures the project, not
  when the linker produces the executable. `scripts/build.ps1` reconfigures on
  every build; a direct `ninja` build without reconfiguring can carry the
  previous build ID.
- **K-022** Game profile `environment` entries are stored but not applied when
  launching an executable. Only the executable path and launch arguments are
  currently used.
- **K-023** Automated tests still do not cover the launcher's report parser,
  legacy-report presentation, full-suite argument construction or job-attach
  failure. Those paths were exercised manually; T-028 tracks the gap.
- **K-024** Windows GPU enumeration order can change between runs. Benchmarks
  sort selected GPUs by PCI bus/device/function before choosing the reference
  and assigning weights. The launcher matches report participation by UUID/PCI;
  index is used only for report entries that have neither. Compare reports by
  GPU name/UUID, not index alone.
- **K-025** CLI default report filenames use a timestamp plus a numeric suffix
  when the path exists. The launcher uses the same check-then-launch approach.
  Sequential same-second collisions are avoided, but two processes racing
  between the existence check and file creation can still select the same name.
  Use explicit `--json` paths for concurrent CLI automation; avoid starting two
  launcher benchmarks in the same second.
- **K-026** The AMD integrated GPU exposes no PCI address or device UUID. Report
  participation matching therefore falls back to its enumeration index; an
  enumeration-order change could misattribute its participation badge. The
  NVIDIA GPUs are matched by UUID/PCI.

## Launcher
- **K-007** Game library discovery is manual only: the user picks an `.exe` with
  a file dialog. Steam/GOG/Epic/Xbox/Ubisoft/EA/Battle.net/itch.io scanners are
  not implemented (T-014).
- **K-008** The launcher has five pages (Dashboard, Benchmark, Game library,
  Settings, About). Unimplemented subsystems (translation, VGIR, compiler,
  overlay, Bridge) are deliberately not presented as working pages; the UI is
  labeled EXPERIMENTAL.
- **K-009** Game launching does not apply any translation layer or multi-GPU
  interception; it launches the executable unmodified with its normal arguments.
- **K-010** The launcher is per-user and uses `%LOCALAPPDATA%\Vultra`; no
  installer/uninstaller exists yet.
- **K-014** There is no automated UI test. Verification is manual: window
  creation, GPU scan, report load, screenshot and clean exit. T-024 tracks this.
- **K-015** The launcher auto-loads only the newest `benchmark-*.json` by file
  modification time. Older runs are on disk but not browsable in the UI (T-025).

## Security
- **K-011** No injection, hooking or anti-cheat bypass is implemented. Any future
  overlay/translation feature must not evict or modify protected processes; the
  design requires per-game opt-in and safe-mode fallback.
- **K-012** Addon loading is not implemented; when implemented, native addons must
  be treated as untrusted code with an explicit permission model.

## Bridge transfer
- **K-027** `OPAQUE_WIN32` handles are same-physical-device only per Vulkan
  (`VUID-VkImportMemoryWin32HandleInfoKHR-handle-00659`,
  `VUID-VkMemoryAllocateInfo-None-00644`). The probe therefore uses two logical
  devices on one physical GPU and reuses the source allocation size/type. All
  three GPUs validate same-device import; cross-device transfer is not a valid
  `OPAQUE_WIN32` path. Host staging (T-037) and shared host memory (T-040) are
  the measured cross-device baselines; T-045 evaluated CUDA peer VRAM and found
  no peer access on this hardware.
- **K-028** The host-staged cross-device baseline is exact but not
  peer-to-peer. It uses 4 MiB synchronous copies and a host `memcpy`; it does
  not exercise external-memory capabilities or dedicated-only allocations.
  The RTX 3050 directions vary widely (315-2,678 MiB/s across runs), consistent
  with the known link issue. The hardware path is manual; report selection and
  JSON shape are unit-tested. Do not treat these numbers as stable throughput
  or as a production Bridge implementation.
- **K-029** The shared-host-memory baseline is exact but not peer-to-peer. It
  uses a fixed 4 MiB transfer, requires `VK_EXT_external_memory_host`,
  importable host-allocation buffers, and a host-visible coherent memory type,
  and imports the same allocation into two distinct physical devices. It does
  not test multiple imports into one physical device, dedicated-allocation
  requirements, non-coherent memory, or 4+ GPUs. Observed runs ranged from
  2,680 to 6,391 MiB/s; the low RTX 3050 run is the known link issue and the
  4 MiB working set is cache/latency-influenced. AMD reports no UUID, so AMD
  pair identity is not UUID-verifiable. The hardware path is manual; JSON shape
  is unit-tested. The rates are not stable link bandwidth.
- **K-030** The D3D12 cross-adapter probe is exact and debug-clean but is not
  peer VRAM. Microsoft documents cross-adapter resources as system-memory-backed.
  `CrossAdapterRowMajorTextureSupported=false` means copy-only support; `true`
  adds SRV/UAV/RTV support. The bit is false on all three adapters, and the
  probe uses copies only. It is D3D12-only and does not provide Vulkan
  interoperability; it uses a fixed 4 MiB row-major texture and a 1024x1024
  RGBA8 copy path. Each measured iteration uses a distinct pattern and verifies
  the shared texture and destination buffer after the timed copies. One RTX
  3050 run showed the known 300 MiB/s link outlier. The probe uses
  CPU-serialized fences, not `D3D12_FENCE_FLAG_SHARED_CROSS_ADAPTER`.
  Debug messages are collected on the success path; failure paths may report
  zero debug messages. CLI exit 3, forced copy/poison failures, tri-state debug
  status, LUID-mismatch and verification-error edge paths are not automated.
  Launcher integration and a Vulkan interop path are not implemented.
- **K-031** True peer VRAM is unavailable on this machine. CUDA reports
  `cuDeviceCanAccessPeer=0` in both directions between the RTX 5060 and RTX
  3050; `nvidia-smi topo -m` shows a PCIe Host Bridge (`PHB`) with no NVLink.
  The AMD integrated GPU has no CUDA device. The `--bridge-peer-vram` probe
  therefore returns `unsupported` and performs no transfer. Its `cuMemcpyPeer`
  exact-readback path is implemented but untested on this hardware.
- **K-032** The D3D11 pass-through proxy is a forwarding skeleton, not a
  translation layer and not a drop-in `d3d11.dll`. It exports only
  `D3D11CreateDevice`, `D3D11CreateDeviceAndSwapChain` and
  `D3D11On12CreateDevice`; `D3D11CreateDeviceForD3D12` is omitted and
  `D3D11On12CreateDevice` is not exercised. There is no DXGI proxy, shader
  extraction, command interception or launcher activation. The proxy is
  statically linked and uses `InitOnceExecuteOnce` for thread-safe System32
  loading. The probe stages it in an exclusively created temporary directory
  and checks cleanup, but a process crash can still leave a stale temp
  directory. It creates a D3D11 device in the probe process and releases it.
  The proxy export set and staging helper are unit-tested; the end-to-end
  device/swapchain probes are manual CLI runs. The proxy caches the real
  System32 module handle for its process lifetime and does not release it;
  benign for the one-shot probe process. It must not be installed over System32
  or injected into a game.
- **K-033** The windowed pass-through probe is not a rendering sample. It uses
  a fixed-size 256x256 window and swapchain, a fixed clear color, one present,
  and a readback comparison; there is no vertex/index buffer, shader, scene
  texture, depth buffer or scene. A staging texture is created for readback.
  Device/swapchain creation is forwarded through the proxy; clear/readback/
  present run on the real D3D11 objects. `Present` must return `S_OK`, but frame
  pacing and presentation latency are not measured. It requires an interactive
  desktop and briefly shows a window. The checksum match proves the clear path
  is identical, not that arbitrary D3D11 content renders correctly.
- **K-034** The translation capability probe is intentionally read-only. It
  reports DLL availability, string/fixed file versions and entry-point
  resolution; `--translation-adapters` separately enumerates DXGI adapters
  without device creation. Neither creates a D3D/OpenGL device. Feature-level
  probing is the separate opt-in `--translation-features` mode (T-052), which
  creates devices/contexts and reports levels. `success=true` on the capability
  probe means the probe completed, not that all APIs are available;
  inspect `all_available` and each `apis[].available`. `all_available` covers
  DLL load availability only; inspect each `entry_points[].available` for export
  resolution. The string `FileVersion` can include a Windows build suffix; the
  report also stores the fixed numeric version. DXGI adapter VRAM is the
  adapter's dedicated/shared report, not a Vulkan heap total. The archived
  T-047 report is pinned to build `e7067c440f01`; later commits do not change
  the probe.

- **K-035** The feature-level probe is opt-in and deliberately creates a D3D11
  device, a D3D12 device and an OpenGL context. It reports the default adapter's
  feature levels and OpenGL strings, not per-GPU levels, and it does not render,
  create a swapchain or measure performance. The OpenGL context uses a hidden
  window and the default pixel format; it is not a rendering context test. It
  must not be run against a game process. Device creation can fail on headless
  or driver-less systems; the report records per-API HRESULTs/errors. D3D11
  falls back to WARP, but D3D12 has no WARP fallback in this probe.

- **K-036** Distributed presentation is a one-shot, synchronous probe, not a
  game presentation loop. It presents one composed frame through a fixed-size
  Win32 Vulkan swapchain, with no frame pacing, resize/out-of-date recreation or
  continuous acquire/present cycle. It requires the graphics queue family to
  support presentation; otherwise presentation fails (the CLI may retry another
  GPU with the same frame). The single-GPU fallback is triggered by a failed
  distributed render validation, not by a presentation failure. Readback is
  skipped when the surface extent differs from the composed size or when
  `VK_IMAGE_USAGE_TRANSFER_SRC_BIT` is unsupported; the outcome is then
  `presented-unvalidated` and success is false. The host round-trip is not a
  production zero-copy path.

- **K-037** The continuous presentation loop is a synthetic probe, not a game
  loop. It animates a validated base frame with a moving bar rather than
  rendering new game content. Work time and paced period are reported
  separately; average work is ~0.9-6.3 ms while the paced period and occasional
  scheduling/readback spikes dominate, so a 60 fps target at 640x360 measured
  52.5 fps in the archived sample (about 52-60 fps across runs). The swapchain
  is recreated on
  explicit intervals, out-of-date/suboptimal results and window resize;
  resize/recreation reasons are counted separately. Resized frames are not
  readback-validated because the extent differs from the base frame, so a
  resize run reports unvalidated frames and exits 3. `--validation` controls
  Vulkan API layers, not readback validation, which is always attempted when
  supported. `paused_frames` counts 16 ms pause iterations, not presentation
  frames; `average_fps` includes pause and recreation time. The window is a
  probe window, not a game window. It does not process a game's swapchain or
  present game frames.
- **K-038** The shader-driven D3D11 sample is still pass-through, not
  translation. HLSL is compiled at runtime by the system `D3DCompile`; the
  sample draws one fullscreen triangle with a constant color, verifies the
  backbuffer and presents once. It exercises a real vertex/pixel pipeline
  through the proxy but does not translate game shaders, intercept DXGI or
  swapchain calls, process a game's command stream or measure presentation
  latency. It requires an interactive desktop and briefly shows a window. The
  checksum match proves the two paths execute the same sample, not that
  arbitrary D3D11 content renders correctly.
- **K-039** Swapchain interception is partial and probe-only. The staged proxy
  wraps only the `IDXGISwapChain` returned by `D3D11CreateDeviceAndSwapChain`;
  `Present`, `Present1` and `ResizeBuffers` are counted and forwarded. The
  wrapper implements `IDXGISwapChain` and `IDXGISwapChain1`; `QueryInterface`
  forwards newer interfaces (`IDXGISwapChain2`/3/4) to the real object. Calls
  made through those interfaces — including `ResizeBuffers` and
  `GetLastPresentCount` — bypass the counters, and the returned interface has a
  different COM identity from the wrapper. Swapchains created through
  `dxgi.dll` factory methods are not intercepted, and no game swapchain has
  been tested. The proxy module must stay loaded while a wrapper object is
  alive; the probes release the swapchain before unloading. The exported stats
  are independent relaxed atomics, not a coherent multi-field snapshot, and the
  getter requires a caller-provided buffer size. The probes use
  `IDXGISwapChain::Present` or `IDXGISwapChain1::Present1` plus one
  `ResizeBuffers`; they do not measure frame pacing, latency or present
  statistics.

- **K-040** The staged DXGI proxy is probe-only and partial. It exports
  `CreateDXGIFactory`/1/2, `DXGIDeclareAdapterRemovalSupport` and
  `DXGIGetDebugInterface1`, forwards them to System32, and wraps the returned
  `IDXGIFactory`/1/2. `IDXGIFactory3`+ are forwarded to the real object and
  bypass the wrapper. It is not a drop-in `dxgi.dll`, is never installed
  system-wide, and only affects a process that explicitly loads the staged
  copy. The proxy module must stay loaded while a factory or swapchain wrapper
  is alive. Factories obtained through `IDXGIAdapter::GetParent` or
  `IDXGISwapChain::GetParent` are the real, unwrapped objects. The probe
  creates the D3D11 device before loading the proxy and uses
  `CreateSwapChainForHwnd`; other swapchain creation paths are wrapped but not
  separately validated. No game process has been tested.

- **K-041** The standalone app capture is a synthetic probe. The app is a
  Vultra test executable with no Vultra code, not a game. Capture is enabled
  only when `VULTRA_PROXY_CAPTURE` is set; the proxy then copies the current
  backbuffer to a staging texture and appends a checksum line per `Present1`.
  This adds GPU synchronization and file I/O, so the capture run is not a
  performance measurement. Only one swapchain is exercised, at 256x256 with
  `DXGI_FORMAT_B8G8R8A8_UNORM`; other formats and multiple swapchains are not
  covered. `IDXGISwapChain3` is used only to query the current backbuffer
  index; other newer-interface methods are not covered. The app is launched from a
  temporary directory with the proxies named `d3d11.dll`/`dxgi.dll`; nothing is
  installed system-wide. No game process has been tested.

- **K-042** Real-game capture is a structural probe, not a compatibility
  result. The harness copies the two proxies into the game directory and
  removes them afterwards; it does not modify the game binary and does not
  bypass DRM or anti-cheat. Validation requires at least ten captured frames,
  a consistent extent/format, at least two distinct checksums and no capture
  errors; it does not compare against a reference image or verify rendering
  correctness. Only R.E.P.O. has been captured, with `-force-d3d11` at
  1280x720. Games that use D3D12, `IDXGISwapChain2`+ presentation paths, or
  refuse to launch with app-local proxies are not covered. The game is
  force-terminated by the harness after capture (unsaved progress can be lost).
  The child is assigned to a kill-on-close Job Object so a harness crash also
  terminates it; stale proxies from an interrupted run are removed on the next
  run only when they byte-match the current proxy binaries.

- **K-043** Shader extraction/SPIR-V is a prototype. It captures the HLSL and
  DXBC passed to `D3DCompile` by the standalone test app; it does not
  decompile arbitrary DXBC or intercept a game's shader manager. The probe
  compiles the captured HLSL source with `dxc` for one VS/PS pair, validates
  SPIR-V, and renders a constant-color triangle on Vulkan; it does not
  translate a game's shaders or replace its render path. The staged
  `d3dcompiler_47.dll` proxy exports only `D3DCompile` and is never installed
  system-wide. It captures only the standalone app's by-name load; an absolute
  System32 load or `D3DCompileFromFile` would bypass it. Captured DXBC is
  recorded by size/hash but not validated or translated, and macros/includes
  are not captured. The translated Vulkan/SPIR-V render is compared to the raw
  D3D11 reference for one 256x256 scene; it does not replace the D3D11 draw
  in-process and does not cover a game or distributed rendering. Presentation
  of this one frame is available only through the separate opt-in
  `--translation-render-present` probe. `--translation-shader` opens no
  presenter window, but the captured standalone app still shows its own
  window, so the probe is not fully headless. Shader model 6 features, resource
  binding translation, root signatures and pipeline-state translation are not
  covered.

- **K-044** Real-game shader extraction is inventory-only. The staged
  `d3d11.dll` proxy wraps the base `ID3D11Device` and records successful
  `Create*Shader` bytecode when `VULTRA_DXBC_CAPTURE_DIR` is set. It counts
  creation calls, not unique shaders (R.E.P.O.: 110 calls, 77 distinct blobs,
  164108 call-summed / 135496 unique bytes), and records only DXBC passed
  directly to the device; it does not decompile, reflect, translate, recompile
  or execute the bytecode. Eight titles across Unity, GameMaker and Source 2
  produced validated inventories scoped to the capture window; every manifest entry is checked against the
  file size and recomputed hash. Shader mode can succeed with
  `frame_capture_ok=false` when the game shows a static loading screen or does
  not present through the wrapped swapchain. A game that queries
  `ID3D11Device1`+ and uses that interface bypasses the wrapper, as do
  `IDXGISwapChain::GetDevice` and the real immediate context's `GetDevice`;
  `D3D11On12CreateDevice` is wrapped but untested; D3D12/OpenGL games produce
  no DXBC. Fallout 4 and Dying Light exited 53, Generation Zero ran without
  capture and was force-terminated after timeout, and Turbo Overkill crashed
  with the staged proxies; none produced an inventory. This is a launch-path
  limitation, not a compatibility result. `shader_inventory_complete` means
  every captured entry was validated; `capture_end_reason` records whether the
  capture ended at the frame threshold, timeout, process exit or a capture
  error, so the inventory is scoped to that window and not exhaustive. The proxy
  is app-local and removed after the capture; a post-run sweep terminates
  same-directory processes created by the run, and
  `relaunched_processes_terminated` records how many were stopped. The sweep
  cannot inspect every protected process and could stop a user-launched process
  in the same game directory if one starts during the short capture window. No
  game compatibility, translation or performance claim is made.

- **K-045** Translated-frame presentation is a one-scene synthetic probe.
  `--translation-render-present` presents the standalone app's translated
  256x256 frame through a visible Win32 Vulkan window titled "Vultra translated
  frame" and validates the swapchain readback. The window prefers the largest
  non-primary display and falls back to the primary only when there is no
  secondary; the report records its rectangle. Game/app window placement is
  best-effort: games that render through hidden/owned windows cannot be visibly
  moved, and the report distinguishes confirmed placement from a matched but
  unconfirmed window. The BGRA readback checksum equals
  the D3D11 reference checksum only when the chosen swapchain format is
  `B8G8R8A8_UNORM`; `present_reference_checksum_match` records this and it is
  not a success gate for RGBA swapchains. It is not a continuous loop, not
  distributed and not an in-process replacement of the D3D11 draw. It does not
  present a game frame or use a game shader; the scene is a hardcoded
  fullscreen triangle/constant color. The presenter's swapchain format is
  selected from the surface's R8G8B8A8/B8G8R8A8 UNORM formats; other formats
  and cross-adapter presentation are not covered.

- **K-046** Real-game shader translation is a one-VS/PS-pair prototype.
  `--translation-game-shader` loads captured game DXBC shaders and compares
  hand-written GLSL/SPIR-V equivalents against a D3D11 reference that uses the
  original DXBC. The archived pair is 20 Minutes Till Dawn
  `shader_2_vs.dxbc` (636 bytes, `0x9a2a922d7dd90590`, POSITION/COLOR,
  CB0[4]/CB1[21]) + `shader_3_ps.dxbc` (244 bytes,
  `0x391092b7a0b9817f`). The matrices are identity, the vertex data and draw
  are harness-controlled, and the vertex/pixel shaders are the only game code
  translated. It does not translate arbitrary input layouts, non-identity
  matrix usage, resource bindings, textures, samplers, pipeline state, or draw
  calls; it is not an automatic DXBC decompiler and does not replace a game
  draw in-process. The captured DXBC is supplied externally and is not
  embedded; no game frame is rendered. Shader model 4/5 resources, system
  values, flow control and multi-shader pipelines remain untested.

- **K-047** Real-game draw interception needs active vtable re-patching. The
  D3D11 runtime or an overlay restores the `Draw`/`DrawIndexed` entries after
  installation; the proxy re-patches them on `VSSetShader`, `IASetVertexBuffers`
  and `OMSetRenderTargets` calls and chains to the restored entry. Before this
  was handled, 20 Minutes Till Dawn logged zero draws; after it, the menu
  produced 1,000 immediate-context draws. Aperture Desk Job still exposes only
  two immediate draws (its visible scene is not reaching these hooks). T-095
  adds per-vtable original tables, so immediate and deferred contexts no longer
  share a single global pointer set; deferred hooks are installed from
  `VultraDevice::CreateDeferredContext` and the deferred full-capture path is
  opt-in. That path is synthetic-validated only and remains limited (K-062).
  Indirect/auto draw entry points are logged. `VULTRA_DRAW_CAPTURE` remains
  metadata-only and contains process-local pointers. No game frame is rendered
  through Vultra and no draw is replaced in-process.

- **K-048** The T-091 replay is a one-draw offline prototype, not in-process
  replacement or D3D11 writeback. It captures one immediate `DrawIndexed`, its
  VB/IB, input layout, VS CB0-2, SRV0 texture/sampler, blend/raster state and
  the RTV before/after. The replay supports one RGBA8/BGRA8 single-sample or
  resolved-MSAA RTV, BC1/BC3 mip chains, one sampler, up to four VS constant
  buffers, one SRV and a D32_FLOAT_S8X24 depth attachment; T-110 adds a visible
  Aperture sprite and T-112 a depth-tested 20MTD background. Per-sample MSAA,
  stencil tests, multiple render targets, additional SRVs, instancing and
  indirect draws remain out of scope. The captured DXBC is external and not
  embedded. The exact result is evidence for the captured draws,
  not general game compatibility. The 20MTD draw 1 capture is a full-screen
  fade whose captured RTV-after is uniform (35,31,32,255); it validates the
  VS/UBO path, texture sampling, fragment output and full-screen coverage, not
  complex scene content. The Aperture sprite and depth-tested background add
  visible BC1/BC3 and depth evidence but remain one draw each. Texture- and
  UBO-perturbation controls keep the main shaders and
  change one captured resource, proving those resources are used. Because the
  texture is uniform and the effective alpha is 1.0, sampler filtering, address
  modes, LOD selection, the blend equation and Y orientation are bound but not
  independently observable. Scissor is assumed to be the full target. Shader
  hashes are captured only through the base `ID3D11Device` `Create*Shader`
  methods; games that create shaders through `ID3D11Device1/2/3` record hash 0
  and are rejected. T-095 adds deferred hooks with per-vtable originals and
  captures deferred constant buffers and full blend state, but deferred
  captures are synthetic-only and are not yet replayed through Vulkan (K-062).
  The game draw is still executed normally; no Vulkan output is substituted or
  presented.

- **K-049** In-process draw replacement is precomputed-output substitution, not
  live in-game Vulkan. `VULTRA_DRAW_REPLACE_DIR/INDEX` loads the validated
  `rtv_after.bin`, verifies the draw signature (args, VS/PS hashes, topology and
  scissor state/rect; requires
  `VULTRA_DXBC_CAPTURE_DIR`), requires one Texture2D mip-0/slice-0 RTV with one
  mip/one array slice, a single bound RTV and a full-target viewport, uploads it
  through a staging texture and skips that immediate-context draw. T-099 adds
  automated manifest/loader rejection tests and scissor-rect capture; legacy
  manifests without `scissor` are treated as full-target, and scissor-enabled
  captures with a partial rect are rejected because the upload writes the full
  target. If the load/signature/target/upload fails, the real draw runs. Raw
  Present captures write a `<path>.json` sidecar with format, dimensions and byte
  count; `scripts/compare-raw.ps1` rejects cross-format pairs. `VULTRA_DRAW_REPLACE_PRELOAD=1` preloads synchronously at device creation; `async`/`2` starts a worker and the first draw waits for it. Shader hashes are stored on the shader objects, with the pointer map as a fallback for shaders without private data. The normal
  next-Present comparison is **non-diagnostic**: the game's own draw produces
  the same uniform `(35,31,32)` fade, and run-to-run differences are confined to
  a centered post-draw spinner. Diagnostic evidence is the magenta
  wrong-output control (6,220,800 channel bytes differ, max delta 223) and a
  distinct-image probe that changed the capture file to cyan top/magenta bottom:
  the Present sampled those colors at all four corners and matched 99.55% of
  pixels, with 9,373 spinner pixels. Only one game/draw is covered.
  Depth/MSAA/BC/mips, multiple render targets, instancing, indirect draws,
  non-full-target scissors, multi-frame replacement, live Vulkan submission,
  D3D11 state translation and a Vultra-presented game frame remain
  unimplemented. The game's own draw still runs in the non-replacement path.

- **K-050** Live in-process Vulkan replacement loads `vultra_live_render.dll`
  into the game process (`VULTRA_LIVE_RENDER=1`, `VULTRA_LIVE_RENDERER=<path>`),
  renders the captured **snapshot** (the captured VB/IB/UBOs/texture/sampler and
  RTV-before from the capture directory) on a Vulkan device created inside that
  process, and returns pixels for a CPU-write staging upload to the D3D11 RTV.
  With `VULTRA_LIVE_RENDER_SHARED=1` the helper instead renders into a
  proxy-owned keyed-mutex D3D11 shared texture (ABI 3; ABI 2 is the CPU-readback
  fallback) and the proxy GPU-copies it to the game RTV. ABI 2 still reads the
  frame back for the checksum; ABI 3 uses the GPU reduction (K-052).
  It does not read the game's current bound buffers/state at draw time; it is
  live Vulkan rendering of a captured snapshot, not live D3D11 state
  translation. The normal live checksum exactly matches the offline Vulkan
  replay; a magenta-texture live control matches the offline modified render and
  changes the next Present. For the CPU path, `live-render-checksum` plus
  `live-render-status=ok` are the mandatory live-success markers; for the shared
  path, `replace-shared-upload` plus `replace-skip` are mandatory and
  `live-render-shared-status` is emitted after the GPU copy. A missing
  checksum or a fallback status means the run is not a confirmed replacement. On
  gate mismatch or failure the proxy may fall back to a successful CPU live
  upload; the real draw runs only if the shared and CPU paths both fail. A
  magenta capture without `VULTRA_LIVE_RENDER_CONTROL` logs
  mismatch/fallback and does not skip. The helper exports ABI version 3 and the
  proxy accepts versions 1-3 (versions 1-2 provide the CPU path) and
  rejects missing/unsupported ABI.
  It is live Vulkan, not zero-copy, not multi-frame and not a Vultra-presented
  frame. The CPU path is not shared-texture interop; the shared path is
  same-adapter GPU upload but not zero-readback. The live path still requires the
  full capture directory including `rtv_after.bin` for the correctness gate. The
  helper and proxy both use the static CRT; they exchange a caller-owned byte
  buffer and/or a shared NT handle. The helper path
  must be absolute and name `vultra_live_render.dll`; this is a filename
  allowlist, not a signature check. An overlong configured value fails closed
  rather than falling back to the default path. The module is loaded once and
  retained for the process lifetime; initialization failure is sticky and the
  module is not freed because later draws may still call its state. The loader sets `ready`
  only after the ABI and export checks, so a rejected helper is not called on a
  later draw through a partially resolved function table. A machine without the
  VC++ runtime falls back to the real draw. A replacement creates a Vulkan
  device and blocks the render thread with file I/O, GPU work and readback
  (about 161-201 ms in the out-of-game harness, 323 ms first call in the reviewer
  test), so it is a diagnostic one-draw path, not a frame-loop design. The
  shared Vulkan replay releases resources through one cleanup path on every
  post-allocation failure (T-102).
  Depth/MSAA/BC/mips, MRT, instancing, indirect draws, other games and
  zero-readback live interop remain unimplemented (T-105). The shared-texture
  upload is K-052; the standalone probe is K-051.

- **K-051** The `--bridge-d3d11-texture` probe validates same-adapter D3D11 and
  Vulkan access to one `Texture2D` allocation. It uses a D3D11 NT shared handle
  with a keyed mutex and a Vulkan dedicated import; the game's own RTV is not
  shared, so the live path performs a GPU-side `CopyResource` from the shared
  texture to the game target. Cross-GPU sharing, presentation, mip/array/depth/
  MSAA formats and hardware without
  `VK_KHR_external_memory_win32`/`VK_KHR_win32_keyed_mutex` are not covered. The
  keyed-mutex device extension is now an explicit `Device::Create` opt-in
  instead of being enabled for every external-memory device. The probe poisons
  the allocation before the Vulkan clear and verifies the magenta bytes through
  a D3D11 staging readback; the first transition uses `UNDEFINED`, so this is a
  pre-Vulkan control rather than a guaranteed stale-content detector. It keeps
  the final image layout at `TRANSFER_DST_OPTIMAL` and requests the D3D11 debug
  layer when the Vulkan instance reports validation enabled (normally
  `--validation`), with a normal-device fallback; the JSON records
  requested/enabled/error. The probe is same-driver/same-adapter interop, not a
  Bridge transfer or a zero-copy game frame.

- **K-052** `VULTRA_LIVE_RENDER_SHARED=1` uses helper ABI 2/3 to render into a
  keyed-mutex D3D11 shared texture and GPU-copy it to the game RTV. ABI 3
  (`VultraLiveRenderSharedGpu`) replaces the full-frame CPU checksum readback
  with an `image_checksum.comp` GPU reduction and reads back only 16 bytes; ABI 2
  is the CPU-readback fallback. There is still a 16-byte host readback, so this
  is not literal zero-readback (T-107). It is same-adapter/same-driver, supports
  one 1920x1080 RGBA8 draw with a typeless game target, and requires
  `VK_KHR_external_memory_win32` and `VK_KHR_win32_keyed_mutex`. The typeless-27
  -> Vulkan-28 import is validated by the probe on all three GPUs; the in-game
  live path is validated on the RTX 5060 only. Mismatch or a pre-copy failure may
  fall back to a successful CPU live upload; the real draw runs only if both
  paths fail. A copy that was issued but cannot be confirmed is a safe skip
  (`replace-shared-unverified`), not a successful upload. A confirmed copy is
  not invalidated by a release failure; that case logs
  `live-render-shared-release-failed`. Not a frame loop, multi-GPU path or
  general game compatibility. `VULTRA_LIVE_RENDER_VALIDATION=1` enables the
  Vulkan validation layer for the shared helper; `VULTRA_LIVE_RENDER_LOG=<path>`
  captures the helper's own log, including validation messages.

- **K-052a** T-108 adds helper ABI 4
  `VultraLiveRenderSharedFlagged` and an opt-in
  `VULTRA_LIVE_RENDER_POSTDRAW=1` path. The GPU writes a 1x1 R8_UINT flag
  (1 = expected checksum, 0 = mismatch) and a post-draw D3D11 pass conditionally
  overwrites the RTV or discards. This removes the checksum readback in that
  mode, but the pre-draw ABI 3 checksum gate remains the default and still reads
  back 16 bytes; do not claim literal zero-readback as the default. Only the
  captured `DrawIndexed` path is wired, the real draw is always executed
  (doubling work), and `VULTRA_LIVE_RENDER_POSTDRAW_CAPTURE` is a test-only
  readback. Independent re-review accepted the one-draw postdraw fix set as
  experimental; the opt-in post-draw path validates the RTV format against the
  captured format (UNORM/SRGB helper target; a real sRGB proxy target is
  untested), requires the D3D adapter LUID, and restores
  shader/class-instance/predication/viewport state; poison controls prove both
  flag branches. The injected fullscreen draw bypasses the hook and the
  poison/capture controls disable predication. Other draw types and non-NVIDIA
  postdraw are untested.

- **K-052b** T-109 adds ABI 5 `VultraLiveRenderSharedFlaggedLiveBefore` and
  opt-in `VULTRA_LIVE_RENDER_LIVE_BEFORE=1`. The pre-draw RTV is copied into a
  shared NT-handle D3D11 texture with keyed-mutex acquire/release on both sides,
  imported by Vulkan and copied GPU-to-GPU; the 8 MB `rtv_before` host upload is
  skipped when this succeeds. Texture, VB, IB and constant-buffer uploads remain,
  as do the disk read/host vector and the ABI 4 host-upload fallback when ABI 5
  is unavailable. An ABI 5 call failure fails closed. The shared-before path is
  one 20MTD UNORM draw with no positive automated ABI 5 harness test or
  imported-before negative control; sRGB and cross-vendor live-before are
  untested. The imported source uses `initialLayout = UNDEFINED` at creation and
  `VK_IMAGE_LAYOUT_GENERAL` as the first old layout (the D3D11 external implied
  layout); cross-vendor preservation is untested. Independent review accepted
  experimental retention for the ABI 5 increment.

- **K-052c** T-109 second increment adds ABI 6
  `VultraLiveRenderSharedFlaggedLiveResources` and opt-in
  `VULTRA_LIVE_RENDER_LIVE_RESOURCES=1` (used with post-draw and live-before).
  The proxy reads the live IA VB/IB and VS CB0-2, copies them buffer-to-buffer
  into a raw-view D3D11 buffer, compute-packs the bytes into a keyed-mutex shared
  R8_UINT texture, and the helper imports it and copies it into one device
  buffer bound at byte offsets. This skips the captured VB/IB/CB host uploads.
  A single shared-buffer bundle was rejected by `CreateBuffer` with
  `E_INVALIDARG` (`0x80070057`) on the RTX 5060, and a direct buffer-to-texture
  `CopySubresourceRegion` produced an all-zero texture because D3D11 requires
  same-type resources; the compute pack replaces both. In-game 20MTD draw 1:
  `postdraw-live-resources=prepared/applied`, `postdraw-live-before=applied`,
  flag=1, exact target, 0 validation errors. An ABI 6 call failure fails closed;
  ABI 5 live-before is used when the bundle is unavailable or the ABI 6 export
  is missing. Review found two High issues; both are fixed:
  the first transition of the imported bundle and before images now uses
  `VK_IMAGE_LAYOUT_GENERAL` (external D3D11 implied layout) while creation keeps
  `UNDEFINED`; the pack layout is computed in 64-bit and rejects bundles over
  the D3D11 dispatch/texture/32-bit limits with
  `postdraw-live-resources=too-large`. The pack also restores compute-shader
  class instances and predication, packs only when ABI 6 is loaded, and requires
  the live IA stride/offset/index format to match the capture (zero offsets) or
  logs `postdraw-live-resources=ia-mismatch`. A test-only
  `VULTRA_LIVE_RENDER_LIVE_RESOURCES_POISON=1` control flips the first used
  index and produces `postdraw-flag=0` with the target left intact. Limitations:
  one game/draw/UNORM and the RTX 5060 only; sRGB and cross-vendor import
  untested; the imported image uses `UNDEFINED` at creation and `GENERAL` as the
  first old layout; the 64-byte texture upload, disk read/host vectors,
  host-visible upload buffers and per-frame bundle resources remain; the pack
  compiles a shader and creates D3D11/Vulkan objects per prepared draw, performs
  a full D3D11 queue wait and a synchronous helper call with 5 s timeouts; no
  persistent cache or performance measurement; no positive automated ABI 6
  harness test; `cleanup_check` is not a GPU handle-leak measurement; the
  compute path has no D3D11 debug-layer check. 142 tests including the layout
  boundary test. Re-review accepted experimental retention. Residual Low
  findings: the H2 test now covers the 65,472/65,536 group boundary but not
  every limit transition; no dedicated tests exercise the CS class-instance,
  predication or IA-mismatch paths; the helper's bundle extent trusts the proxy;
  per-run poison/ABI 5 target hashes are archived in
  `poison-target-hash.txt`/`abi5-target-hash.txt`.

- **K-052d** T-109 third increment adds a process-persistent D3D11 pack cache:
  compiled compute shader, parameter buffer, raw-view staging buffer/SRV and the
  shared texture/UAV/keyed mutex/resource/NT handle are reused while the layout
  matches. The cache is exercised by a same-prepare self-test
  (`VULTRA_LIVE_RENDER_LIVE_RESOURCES_CACHE_SELFTEST=1`) that logs a miss then a
  hit (`hits=1 misses=1`) and an exact target. It is not verified across frames:
  the replacement matcher fires once per process because `DrawOrdinal()` is not
  reset per frame. Draw 4 (same shader pair, different start/base) also passes,
  but its `rtv_before` and `rtv_after` are identical, so it is argument/ordinal
  coverage only. A second game is blocked: the live wrapper only accepts the
  pinned 20MTD shader pair. Aperture now has live 4x MSAA sRGB capture and a
  KMT shared-handle preflight (T-135), but still needs a Vulkan import and a
  specialized sprite wrapper; Lethal Company fails the pinned pair before
  BC3/mips, and no other capture has an approved pair. The helper still creates
  a Vulkan instance/device/pipeline per call; the 64-byte texture upload, disk
  read/host vectors and host-visible upload buffers remain. The cache has one
  size-dependent entry and assumes serialized immediate-context hook calls. No
  performance or GPU-handle-leak measurement. 142 tests.

  Cache review fixes: packing is gated on live-before and a valid before handle
  (`live-before-unavailable` otherwise); acquire/release/queue and failed ABI 6
  helper calls invalidate the size-dependent objects (`invalidated`), so a
  leftover key-1 state cannot cause a later 5 s stall. The returned bundle now
  owns AddRef'd texture/resource and a duplicated NT handle, so cache eviction
  cannot invalidate the helper's objects. The cache is intentionally
  process-lifetime retained instead of being released by a static destructor.
  A poison-second self-test (`...CACHE_SELFTEST_POISON_SECOND=1`) proves the
  cache-hit path refreshes texture contents (flag=0, target intact);
  `selftest-key-handoff` is logged. A helper-failure run archives
  `failed`/`invalidated`; a live-before-disabled run archives
  `live-before-unavailable` without packing. Cache re-review accepted
  experimental retention. Residual Lows: a `DuplicateHandle` failure after the
  pack's key-1 release can cause one 5 s stall before the next acquire failure
  invalidates and recovers; the test-only key-handoff failure path is not
  exercised; the poison-second control proves the dispatch/rewrite but not that
  the buffer-to-buffer copy stages re-read changed live sources (same source
  buffers); no automated cache test or layout/device-eviction test; the cache is
  intentionally process-lifetime retained with no teardown test; the per-call
  cost list omits the post-draw D3D objects.

- **K-052e** T-109 fourth increment adds per-frame replacement matching: a
  separate frame draw ordinal is reset by a named auto-reset event signalled in
  the D3D11 and DXGI Present wrappers; draw hooks consume it before matching.
  The global draw ordinal remains for logging/capture. The pinned 20MTD draw
  log has 12 frame segments, 11 consumed resets and 12 frame-1 candidates. The
  exact captured Unity tuple (`start=6/base=768`) occurs once and the single
  prepare is first-segment-only. The Unity pair recurs at frame ordinal 0 in
  later segments with advancing `start/base`; the later frame-1 candidates are
  the invariant depth-background draw (`start=0/base=0`,
  `0x9d5a.../0xd8e9...`), which the ABI 6 wrapper does not support. The bench
  `frames_captured=11` is a swapchain backbuffer count, not a draw-segment or
  Present count. Cross-frame cache hits and repeated Vulkan handle imports
  remain unexercised; a specialized live depth-background wrapper (the only
  recurring draw with invariant arguments) or Aperture/MSAA support is next.
  Residual limits: the frame ordinal/event are process-global; deferred/
  multi-context/multi-device/multi-swapchain use is untested;
  `IDXGISwapChain2::Present2` bypasses the signal; event-creation failure is
  logged but has no DXGI-only fallback; the event name is predictable by
  same-session processes; the direct reset plus event reset is redundant and
  nested wrappers can double-signal; the older pre-draw fallback remains
  once-per-process via the global ordinal. The unit test only covers in-process
  signal/consume, not the swapchain/DLL wiring. 143 tests; review note
  `docs/reviews/2026-12-10-agent-10-t109-perframe.md`; evidence/claims corrected
  and re-review accepted experimental retention. Residual Lows: the
  event-failure diagnostic is frame-log-gated and its error code is read after
  other calls; DXGI-only signal failure is not observable from the D3D11
  consumer; the unit test sets the frame-log env process-wide without restoring
  it and is order-sensitive. These do not affect the matcher success path.

- **K-052f** T-109 fifth increment is a test-only live depth-target preflight,
  not the depth-background renderer. Direct D3D11 `CreateTexture2D` for the
  D32_FLOAT_S8X24 depth target with `SHARED_NTHANDLE` (typed/typeless, with or
  without keyed mutex, depth-stencil/SRV or zero bind flags) returns
  `E_INVALIDARG` (0x80070057) on the RTX 5060. Legacy
  `D3D11_RESOURCE_MISC_SHARED` + `IDXGIResource::GetSharedHandle` (KMT) succeeds
  in that one run (source format 19/R32G8X24_TYPELESS, view format 20), and the
  helper's `VultraLiveRenderProbeDepthKmt` imports/binds it as
  `VK_FORMAT_D32_SFLOAT_S8_UINT` with
  `VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_KMT_BIT` and `TRANSFER_SRC`,
  transitions it from `GENERAL`, copies both depth/stencil aspects into an
  internal attachment image and submits; with validation requested it fails if
  the layer is not enabled or reports an error.
  The recurring depth pair matched on later frames: 10 prepared, 9 observed KMT
  imports, 9 logged errors, 0 observed failures in the import-only run; the
  10th probe outcome is unknown. The later transition/copy run reached 2
  prepares, 2 observed KMT `GENERAL`-layout transition/depth+stencil copies and
  0 failures with validation enabled. The preflight returns false and the real
  draw runs (code-inspected).
  The 3-VB/IB/4-CB depth bundle layout is unit-tested, including boundaries, but
  is not used by the preflight.

  Limits: the legacy route is not strictly runtime-validated and is scoped to
  one RTX 5060/NVIDIA adapter (Vulkan 1.4.357); no AMD/Intel/WARP. The probe
  creates its own device and proves KMT import/bind, the `GENERAL` layout
  transition and a depth/stencil copy -- no content/checksum, depth-attachment
  draw, sampling or helper-render-device import. There is no keyed mutex or
  reverse synchronization; the KMT handle is borrowed from the D3D11 texture,
  which the preflight releases after the probe. Per matched draw it copies about
  16.6 MB and creates a Vulkan instance/device; no depth cache. D32S8 only,
  single-sample, 1 mip/1 array, 1920x1080. No D3D11 debug layer, no GPU
  handle-leak measurement.

  Sixth increment: ABI 7 `VultraLiveRenderSharedFlaggedLiveDepth` is wired as an
  opt-in post-draw replacement. It imports shared color/before/flag plus the KMT
  depth, renders with the captured invariant BC3/3VB/IB/4CB data and the GPU
  checksum/flag, and the existing post-draw pass overwrites the RTV only on
  flag=1; the real draw still runs. Clean-build in-game: 11 frames, 8 depth
  draws reached, 8 prepared/applied, 8 `flag=1`, 8 `postdraw-applied`, 0
  helper/depth failures, 0 Vulkan validation errors. A wrong-checksum control
  reached 7 draws with 7 `flag=0`/`postdraw-flag=0` and 0 `flag=1`, so the
  shader discarded the overwrite. Remaining: live 3VB/4CB
  bundle, cross-frame depth cache, reverse sync/handle lifetime, positive
  automated ABI 7 harness test, visual/frame-capture comparison, AMD/Intel/WARP,
  GPU handle-leak measurement. 144 tests; re-review accepted experimental
  retention for the tested adapter.

  Seventh increment: ABI 8
  `VultraLiveRenderSharedFlaggedLiveDepthResourcesStrided` plus opt-in
  `VULTRA_LIVE_RENDER_LIVE_DEPTH_RESOURCES=1` packs live IA VB0-2/IB/VS CB0-3
  into a dedicated shared bundle cache and binds them at the depth layout
  offsets; the legacy shared depth texture/KMT handle is cached across frames.
  Default run: 8/8 flag=1, depth cache 7 hits/1 miss, 0 validation errors.
  Live-bundle run: 8/8 resources prepared, pack cache 7 hits, 8/8 flag=0. A
  test-only buffer dump showed VB0/VB1/VB2/IB/CB1/CB3 identical to the capture
  but CB0/CB2 different, so the captured `rtv_after` checksum is stale for the
  live frame and rejection is correct. The default remains the accepted ABI 7
  captured replay; a live reference gate (run the real draw, compare on GPU,
  then gate) is the next step. One adapter; no positive ABI 8 flag=1 run, second
  game, cross-vendor coverage or GPU handle-leak measurement. 144 tests; review
  requested.

  Eighth increment: ABI 9 `VultraLiveRenderSharedFlaggedLiveDepthReference`
  plus opt-in `VULTRA_LIVE_RENDER_DEPTH_REFERENCE=1` defers the depth helper
  until after the real draw, imports a shared copy of the real RTV, computes
  both four-word sums and compares them on the GPU in
  `image_flag_compare.comp`. Clean-build run: 12 frames, 9 gate runs, 9 applied,
  9 `flag=0`, 0 failures, 9 validation enabled+messenger lines, 0 errors. The
  gate is fail-closed but the live-bundle render is not yet identical to the
  real post-draw RTV; the likely mismatch is the live PS SRV/BC3 texture or
  uncovered pipeline state, not the validated VB/IB/CB bundle. Next: log both
  sum sets and add a test-only pixel diff, then a positive `flag=1` run. The
  ninth increment fixes the proxy flag read (it was after the keyed-mutex
  release) and adds a 16-byte sum/flag readback. Clean-build positive run:
  11 frames, 8 gate runs, 8 applied, 8 helper `flag_result=1`, 8 reference
  `flag=1`, 8 `postdraw-flag=1`, 0 failures, 8 validation lines, 0 errors;
  helper/reference sums identical. This is the first positive ABI 9 live-depth
  replacement for the tested draw/adapter. Still opt-in: the always-on gate is
  a four-sum equality; the test-only pixel diff is byte-exact, but there is no
  positive control, no second game, AMD/Intel/WARP coverage or GPU handle-leak
  measurement. 144 tests; review requested.

- **K-052g** T-135 adds Aperture Desk Job live 4x MSAA sRGB capture and a
  test-only preflight. The swapchain capture resolves a multisampled backbuffer
  before staging; the old path created a multisampled staging texture and
  failed with `E_INVALIDARG`. Real capture: 12 frames, format 29
  (`R8G8B8A8_UNORM_SRGB`), 1280x720, 0 capture errors; a full draw-10 capture
  carries `rtv_samples=4`, `scissor=1`, full-target scissor rect and the
  expected VS/PS pair. `VULTRA_LIVE_RENDER_APERTURE_PREFLIGHT=1` calls
  `ResolveSubresource` on the live 4x sRGB RTV into a shared texture. This
  game's D3D11 device rejects NT-handle + keyed-mutex texture creation at
  `create-texture` (NT sharing alone was not isolated; `E_INVALIDARG`), so the
  legacy KMT path is used (`resolved-legacy width=1280 height=720 format=29
  samples=4`; RTX 5060 LUID `00000000:000104dd`). ABI 10 adds
  `VultraLiveRenderProbeColorKmt`; the preflight reads the resolved D3D11
  texture back, imports the KMT color into Vulkan, reads it back and matches
  the four-word checksum (`match=1`,
  `56bf7d97,36a2a9e2,166ed019,983f19f9`, 0 validation errors; clean build
  `acc052391138`). The helper was staged next to the game because Smart App
  Control blocks loading the new unsigned helper from the repository path. The
  sprite is rendered into the imported KMT texture, compared with the live
  post-draw reference and blitted into the real MSAA RTV when the checksums
  match (`match=1`, `replaced`). The review-fix verification now resolves and
  reads the target after the blit: with the target cleared to magenta, the
  poison readback confirms the clear took effect (`poison=1 changed=1`), the
  post-blit resolve matches (`post-blit-match=1`, post=sprite=
  `56bf7d97,36a2a9e2,166ed019,983f19f9`), and a forced wrong-sprite control
  logs `match=0`/`discarded-mismatch`. The executed `4d24f50` build
  saved/restored the state it changed (RTV/DSV, shader class instances,
  predication, IA/OM/RS state, PS SRV slot 0, all viewports/scissors) and used
  `D3D11_KEEP_UNORDERED_ACCESS_VIEWS`; round-2 review found KEEP does not
  preserve UAV slots below `NumRTVs`. The final source removes both OM
  render-target/UAV rebinding calls: the blit requires the target to be the sole
  bound RTV and fails closed otherwise, draws with the existing OM state, and
  disables depth with a temporary depth-stencil state. The post-blit sentinel is
  chosen from eight solid colors so its checksum differs from the sprite
  checksum, and `post_match` also requires `post_checksum != verify_checksum`.
  The verification texture is pre-cleared (reused, not freshly allocated), and
  device removal is checked after each resolve. Replay validation is gated and
  logged, non-coherent uploads are flushed, and the replay/import require the
  same adapter LUID. The test-only preflight matches global draw ordinal 10;
  normal per-frame replacement is unchanged. The H1 follow-up evidence build
  (`273459ebb2fd-dirty`) is source-identical to commit `4d24f50`; Smart App
  Control enforcement blocked executing the clean rebuild, so no clean-build
  execution is claimed. The final round-2 source has 153 tests. The live-run
  build passed 151/151, including the FL11.0, 0-RTV/UAV-slot-0 and
  zero-viewport/scissor WARP checks; the later
  `aperture_sprite_blit_rejects_non_slot_zero_states` test adds multiple-RTV,
  sole-RTV-at-slot-1 and UAV-slot-3 coverage. Every Aperture test passes. The
  truth-table build runs 149/153 because Smart App Control blocks four freshly
  linked binaries (`vultra_dxbc_spirv.exe` for two CLI tests,
  `vultra_d3d11_proxy.dll`/staged copy for two proxy tests); the pre-truth-table
  binary passed 152/0 on a rerun. These are environment blocks, not assertion
  failures. The
  no-rebind/sentinel path was executed live on the same source (build
  `2026-12-10T18:08:07Z 23acff5e58cc-dirty`, source committed as `4743784`
  immediately after link): normal and poison runs both `replaced` with
  `post-blit-match=1`, the poison clear changed the target
  (`58cb8c61,f8316c25,aa753065,1b69edd2`) and the post resolve returned
  `56bf7d97,...`; a forced wrong sprite logged `match=0`/`discarded-mismatch`;
  all three helper logs report 0 validation errors. The captured sprite draw reports one non-null RTV (`rtv=1`); the successful
  `replaced` outcome confirms the slot-0 sole-RTV check passed, and the blit
  adds no draw ordinal. No live UAV-bound case was
  exercised; UAV preservation is structural plus the WARP 0-RTV/UAV-slot-0
  test. The opt-in per-frame flag
  (`VULTRA_LIVE_RENDER_APERTURE_SPRITE_PERFRAME=1`) matched the within-frame
  ordinal and replaced 4 of 6 prepared frames in one run; 2 frames were
  discarded because the live reference differed. The helper still creates a
  Vulkan device per replacement. One
  adapter/title; no cross-vendor coverage or synthetic MSAA game regression test
  beyond the WARP blit-state tests.
  Evidence: `docs/benchmarks/2026-12-10-aperture-msaa-preflight/`,
  `docs/benchmarks/2026-12-10-aperture-color-import/`,
  `docs/benchmarks/2026-12-10-aperture-sprite-verify/`,
  `docs/benchmarks/2026-12-10-aperture-sprite-norebind/`,
  `docs/benchmarks/2026-12-10-aperture-sprite-perframe/`,
  `docs/reviews/2026-12-10-agent-10-t135-sprite-blit-r2.md`,
  `docs/reviews/2026-12-10-agent-10-t135-sprite-blit-r3.md`.

- **K-053** The T-118 stencil replay validates the captured EQUAL/ZERO state with
  seeded 16/17/1 bands, not a game-authored stencil change. All scanned game
  captures (Lethal Company, Fallout Shelter, Subnautica) had an all-zero stencil
  buffer at the captured draw. T-119's `--stencil-readback-probe` verifies that
  the proxy's `CaptureDepthStencil` copy/staging path sees a synthetic nonzero
  uniform stencil (0x5A/0xA5 on hardware, 0x3C on WARP, 0x7E at 640x360) and the
  1.0 depth word. T-120 records and checks the DSV read-only-stencil flag and
  the OM sample mask; the refreshed capture has writable stencil and the full
  mask. A nonzero game-authored stencil value and partial stencil writes are
  still unobserved. A 2026-12-08 scan of ten pending Lethal Company captures
  found zero changed stencil bytes in every original capture; only the
  disposable `badref` mutation differs by one byte. The replay also has no
  color attachment and cannot validate pixel-shader or color output for this
  draw.

- **K-054** T-121 MRT replay is synthetic only: two to four 640x360 RGBA8
  targets, no depth, no MSAA, blending disabled, constant red/blue/green/white
  outputs and fixed two-/multi-output VS/PS pairs. It validates slot-aware
  capture, per-slot metadata, N-attachment Vulkan rendering and independent
  comparison for 2/3/4 targets (target checksums `0x9d121f29b37f2b25`,
  `0x459a5e98ca69cb25`, `0x24ec3681a1754325`, `0xb3f01229fd7df325`, exact on
  all three GPUs; every-target control and 3-target gate failure covered). It
  does not cover real G-buffer shaders, encoded outputs, per-slot blending,
  MSAA or variable attachment formats. A 2026-12-09 capture search found no
  existing real-game MRT capture: Subnautica logged 577 single-target draws,
  and the Dying Light/Aperture/Generation Zero direct-launch attempts produced
  no qualifying capture. Real-game MRT remains blocked on a qualifying capture
  or approval to hand-translate the game shader. The constant fullscreen output
  overwrites every
  pixel, so the before-image `loadOp=LOAD` path and UV orientation are not
  observable in the evidence; the barrier is code-verified. A partial-coverage
  probe is future work.

- **K-055** T-122 AFR is a precomputed, host-staged probe, not live game AFR.
  Unique frames (default 8, capped by `--afr-unique-frames`) are rendered before
  presentation; each secondary frame is compared with a primary-GPU reference
  and falls back on mismatch/failure. Presentation runs through the primary
  swapchain and every frame is read back and validated. `--afr-force-fallback`
  corrupts one pixel of each secondary frame so the mismatch/fallback path is
  exercised end-to-end. The assignment is `frame % gpu_count`, so N GPUs are
  accepted, but only two-GPU pairs are validated. There is no temporal
  compatibility detection, concurrent GPU submission, zero-copy interop or
  in-game integration; SFR remains the synthetic distributed-render benchmark.

- **K-056** T-123 captured-frame AFR is offline and host-staged. The temporal
  guard uses inter-frame changed-pixel/delta metrics, not TAA, motion-vector or
  game-state analysis; a scene cut or large change selects the primary-only
  fallback. Manifests must have contiguous indices from zero,
  `frame_NNNN.bin` names matching the index and nonzero checksums matching the
  stored bytes; malformed lines and partial loads are rejected, and a one-frame
  sequence is primary-only. The per-GPU
  execution is an upload/copy/readback round-trip, not a shader re-render, and
  the raw game frames remain external. It is not live in-game AFR and does not
  cover concurrent submission or zero-copy interop.

- **K-057** T-016a render-benchmark scheduler integration is experimental and off
  by default. Compute throughput is calibrated at the actual layer/pass depth
  and link rates are measured from the GPU-to-host-visible copy, but distributed
  composition/serialization is a fixed 0.33 ms input. The archived run selected
  distribution for both cases but under-predicted distributed time by 30.1%
  (1080p, measured 0.89x) and 32.8% (4K, measured 0.93x); earlier runs also
  varied with the link state. `--scheduler-enforce` can therefore select a
  slower plan. The compute benchmark and runtime are not integrated; do not
  enable enforcement automatically (T-016b).

- **K-058** T-014 Steam discovery is heuristic and Steam-only. Executable search
  is limited to four path components and scores name/substring/acronym matches,
  Windows `ProductName`, utility tokens/paths and file size; it can still import
  a non-game application that ships a plausible `.exe` (for example Blender) or
  choose a runtime helper for a tool-heavy install. Executables shared by
  multiple apps are imported once with a warning (5 on this machine);
  utility-only installs (Steamworks redistributable, tModLoader) are skipped.
  Install directories are required to be safe relative paths under the library's
  `common` folder, StateFlags must be present and parse with installed (4), and
  duplicate profiles are detected by a canonical lower-case path key (forward
  slashes and Unicode paths included). Utility matches veto name/product/size
  bonuses; Satisfactory resolves to `FactoryGameSteam.exe` rather than its large
  crash reporter, and 64-bit companions are preferred over 32-bit. GOG/Epic
  manifests, storefront launch URIs, artwork and automatic profile regeneration
  are not implemented (T-014a). The scanner runs synchronously on the UI thread
  (~0.4 s here); the launcher button is covered by discovery/import tests, not
  an automated UI test.

- **K-059** T-124 instanced replay covers synthetic `DrawInstanced`,
  `DrawIndexedInstanced`, `DrawIndexedInstancedIndirect` and
  `DrawInstancedIndirect` probes: six vertices, three instances, 640x360 RGBA8;
  the indexed probes use six `R16_UINT` indices pinned to `0..5`; the indirect
  probes add one 20-byte (indexed) or 16-byte (non-indexed) argument record at
  offset 0. There is no vertex buffer, constant buffer, texture, depth, blending,
  MSAA or per-instance vertex data. Multiple argument records, `DrawAuto`,
  instance step-rate semantics, arbitrary index buffers/types and real-game
  instanced draws remain open. T-095 captures deferred `Draw`/`DrawIndexed`
  only; deferred instanced/indirect draws are forwarded but not captured
  (K-062).
  `StartInstance` is zero-based in the shader (push-constant base); with no
  per-instance inputs, start=1 is an equivalence control rather than a
  data-fetch test. The loader requires both synthetic
  shader hashes to be zero; it does not pin real shader hashes.

- **K-060** The DXBC-to-SPIR-V path is a checked wrapper, not a bundled
  translator. It can run `vkd3d-compiler` (`-b spirv-binary -o <output>
  <input>`),
  `dxbc_compiler`/`dxbc-spirv` (`<input> --spv <output>`) from
  `VULTRA_DXBC_SPIRV_BACKEND` or PATH, with a configurable timeout (30 s
  default) and SPIR-V magic/size/version/bound/schema validation. A configured
  missing backend fails closed. T-130 built the MIT `dxbc-spirv` backend
  outside the repository and translated the real captured 20MTD VS/PS pair;
  T-131 added `--game-shader-backend`, an opt-in Vulkan 1.3 device with
  `bufferDeviceAddress`/`vulkanMemoryModel`, separate cb0/cb1 bindings and a
  game-shader replay that matches the D3D11 reference with `max_delta=0` and
  zero validation errors. T-132 added `--draw-replay-external-backend` and a
  hash-matched shader inventory; the captured full 20MTD draw (1920x1080,
  RTV changed) replays with `max_delta=0`, zero mismatched pixels and zero
  validation errors after remapping the PS sampler/image descriptors to set 1.
  T-133 adds external shader selection to the live in-process
  `vultra_live_render.dll`; the in-game proxy logged the expected GPU checksum,
  zero validation errors, `translator=external-backend` and the denorm
  fallback, while the ABI harness matched the full shared-texture readback with
  zero mismatched bytes. NVIDIA does not advertise `DenormFlushToZero`, so the
  32-bit execution mode/capability is stripped and reported; that is a
  compatibility path, not exact float-control semantics for arbitrary shaders.
  `vkd3d-compiler` remains unavailable, and there is still no general shader
  translator, full game-frame replay, optimization, cache or in-game
  replacement beyond the one captured draw. Validation remains header-only plus the device/pipeline checks
  exercised here. Vendoring `vkd3d-shader` or another compiler remains a
  licensing/dependency decision.

- **K-061** Split graphics/compute queue-family support is hardware-exercised on
  this machine: the selector picks dedicated compute families 2 (NVIDIA) and 1
  (AMD), and a validation-enabled quick compute run is byte-exact. The
  timestamp-less split-family fallback is not hardware-tested because no such
  GPU is present; if a distinct compute family lacks timestamps, compute falls
  back to the graphics queue and the device is usable only if that family
  advertises compute. Compute buffers remain exclusive to the compute queue, so
  cross-family ownership transfer and multiple/async compute queues are not
  exercised. The usability gate still requires graphics-family timestamps
  because render timing uses them; split compute timestamps only cover compute.
  Reports record `validation_enabled` but not a validation-error count, so a
  zero-error claim also relies on logs.

- **K-063** T-136 frame-range capture is capture coverage and chain validation,
  not a frame replay. `VULTRA_DRAW_FULL_RANGE` records draw calls only; clears,
  copies, resolves, resource transitions and target changes between draws were
  not captured in this run (T-138 later added clear/copy/resolve events and
  stable IDs; T-139 applies clears), so a real frame that performs them fails
  the chain check. The
  live 20 Minutes Till Dawn 0-4 control fails at the 2-3 pair for this reason;
  only the 0-2 three-draw chain validates. The 162 MB binary capture is not
  committed and the validator does not replay the frame through Vulkan. The
  game's shader hashes are zero in the recorded run because DXBC capture was
  not enabled; the validator does not require them. The T-136 manifest records
  target format/extent/samples but not a stable resource identity (T-138 adds
  `rtv_id`); T-142 later groups by `rtv_resource_id` when present, so the
  current validator does not conflate same-shape resources. The historical
  T-136 run still falls back to shape grouping because its manifests lack
  resource IDs; the chain check there is necessary but not sufficient proof of
  a single target. One title/range/adapter.

- **K-064** T-137 frame-sequence replay is a two-draw host-memory composite, not
  a general full-frame replay. It uses the existing per-draw Vulkan paths for a
  20MTD Unity sprite and depth-background capture, writes the first rendered
  image to a temp file, and uses it as the second draw's `rtv_before`; the final
  comparison is exact. It does not support arbitrary shader pairs or a frame
  graph. The ~72 MB binary captures are existing local single-draw captures, not
  a fresh frame-range run. The sequence CLI executed with `--validation`
  (exit 0, `validation_clean=true`, 0 errors). The test suite has two SAC
  proxy-DLL failures; both sequence tests pass, including the perturbed-feed
  control that inverts the first replay's RGB and makes draw 2 fail on all
  2,073,600 pixels. One title/adapter.

- **K-072** T-146 live 2593-2602 chain is one capture instance. Ten draws use
  resource 25 (`rtv_id=2`, 1600x900 RGBA8); the validator reports one target
  group and 9 chained pairs. The only clear is at `at_draw=2593`, the first
  draw, so it is skipped. T-147 removed the depth/CB/descriptor gates: the same
  range now replays 10/10 draws byte-exactly with validation enabled. Draw 2593
  leaves the target unchanged, but a depth-disabled control also matches, so it
  is not evidence of depth rejection. Inverted-comparison controls prove the
  depth test is active: 2602 with `LESS` mismatches 1,748 pixels (max delta 107)
  and 2598 with `LESS` mismatches 41,140 pixels (max delta 53); disabling depth
  still matches because all visible fragments pass the captured `GREATER_EQUAL`
  test. Remaining limits: one title/range/adapter; single-sample D32S8 depth
  only (depth writes are applied but not read back or compared); no live
  fragment is rejected by the captured comparison; stencil only as an
  `ALWAYS`/`KEEP` no-op; every sampler binding reuses captured sampler slot 0;
  up to four single-mip 2D textures; A8_UNORM is expanded to RGBA8 on the CPU;
  no live between-draw clear was applied. External bindings are keyed by the
  backend's `cbN`/`sN`/`tN` `OpName` registers; missing/mismatched names,
  storage descriptors, partial decorations, sets above 1, duplicate registers
  and unsupported uniform-block layouts fail closed. The VS input signature is
  verified against the supported semantic locations, and multi-RTV/sample-mask/
  scissor/depth-bias/depth-read-only captures are rejected. The mapping relies
  on the configured `dxbc-spirv` backend naming resources `cbN`/`sN`/`tN` and
  inputs by semantic; another backend or a renamed module fails closed, and
  uniform blocks with nested struct members are rejected. The VS input format
  is taken from the captured input layout; the SPIR-V input type is not
  independently compared beyond Vulkan pipeline validation. The loader still
  requires one captured SRV and VS CB0-CB2 files, and texture slots must be
  contiguous from 0; no-SRV, cb3-only and t1-without-t0 captures are rejected.
  The live depth planes are uniformly zero and every draw uses `depth_write=0`;
  nonzero original depth and depth writes remain untested. Matrix/array block
  members are sized without `MatrixStride`/`ArrayStride` padding (the live
  layouts are vectors). The ~347.5 MB draw binaries and full event log are not
  committed.

- **K-073** T-148 synthetic between-draw clear validation executed: all 11
  checks pass. The positive fixture (visible 2598 draw, red clear at draw 1,
  no-op 2594 draw, red expected after) reports `applied_clears=1`,
  `matched_draws=2`, `final_match=true`, final checksum `0x8f9a2f6be8f79525`
  and 0 validation errors; the no-clear negative control reports
  `final_match=false` and `0x31112d700f9cd55d`. The fixture is synthetic from
  existing live captures, and the between-draw clear is applied in host memory
  to the chained before image, not by replaying a GPU clear command. The
  machine owner later disabled Smart App Control, which had been blocking
  freshly linked binaries.

- **K-096** D3D9 staged proxy is experimental. The interception loss was resolved in T-186: the D3D9 runtime swaps the device object's vtable pointer back to the shared table after certain calls, so the proxy now patches the shared vtable in place (VirtualProtect, idempotent per vtable) instead of swapping the object pointer. Draw capture now records the state, shaders and RTV before/after, but the proxy still writes its own log/manifest rather than the Vultra capture format, so no proxy-captured D3D9 draw has been replayed yet. The vtable indices depend on SDK method order.

- **K-097** T-188 edge tolerance is heuristic: it classifies a mismatched pixel as an edge when a rendered neighbour differs in color, and is opt-in (`--draw-replay-edge-tolerance`). The strict comparison is unchanged, and the D3D9/Vulkan fill-rule tie-break itself is not eliminated.

- **K-102** T-197 the D3D9 subset translator still has no flow control, PS texture register file beyond texld, or D3D9 shader compiler; the canonicalizer's uniform-block size derivation now treats bool vectors as zero-sized. The textured replay remains dependent on the opt-in tolerance policy.

- **K-101** T-196 the D3D9 tolerance policy is heuristic and opt-in (coverage ties plus interpolation ties between adjacent colors). The strict default is unchanged, and the fill-rule/fixed-point interpolation differences are documented rather than eliminated.

- **K-110** RESOLVED (T-228): the reference-harness bundle mismatch was the layout - the proxy 256-byte aligns every resource, uses VS cb0-cb3 (the fourth group is not PS cb0) and packs the bundle as an R8 texture with width min(size, 16384). Mirroring that makes the single-GPU reference path validate as well. Previously: the reference harness case validated the alt-GPU handoff (flag=1 against the live reference sums), but the same synthetic bundle fails on the single-GPU reference path (`reference_match=false`), so the packed bundle layout (likely the CB group order or offsets) does not yet match what the live renderer expects. One adapter pair.

- **K-114** T-232 in-game cross-GPU handoff now renders the live bundle state and matches the live RTV on both reached draws (flag=1). Remaining limits: host-memory transfer between the GPUs, the offload's own capture comparison is ignored by design, and the live PS texture is still the captured chain. One title/adapter pair.

- **K-113** T-231 with the sums override fixed the alt branch really compares against the live RTV. In-game the first reached draw reports `flag=0` because the render uses the captured draw state (plus live before/depth) and cannot reproduce the live frame; the second draw had no reference and used the capture checksum (`flag=1`). An in-game positive would need the live bundle as the render input, not the capture. The ABI-7 harness (where live content equals the capture) validates `flag=1`.

- **K-112** T-230 the alt branch now reduces the reference on the GPU (16-byte readback) so the host allocation failure in K-111 cannot recur; the harness alt reference case validates. In-game the reference handle is still delivered intermittently (a rerun reached two draws with flag=1 but no reference handle), so the in-game live-reference compare remains unproven.

- **K-111** T-229 in-game diagnostic: the reference export IS entered (`live reference path entered reference=<handle>`) and the reference texture imports (`alt reference imported=1`), but the host-visible readback buffer allocation for it fails (`host=0 mapped=0`), so the alt flag falls back to the capture checksum. That is most likely host-visible/BAR memory pressure from the concurrent large allocations rather than a routing bug. The proper fix is to compute the reference sums on the GPU (the existing checksum shader) instead of staging the whole image to host.

- **K-117** T-271 reconfirmed in-game: three depth draws in one run all logged `alt handoff uses the live reference sums (GPU reduction)` with `actual == expected` and `flag=1` (0 flag=0). Together with K-115 this shows the reference does reach the alt branch on the current build; the earlier "reference never reaches the alt ABI" state was the pre-T-231/T-232 behavior and per-run draw variance.

- **K-115** T-240 the alt compare is gated on a live reference, so runs without one fall back to the normal path instead of the capture checksum. In the last run all three reached draws used the live reference sums with flag=1. Draw count per run still varies (1-3 reached) because of game timing.

- **K-109** RESOLVED (T-239): after the T-231 (sums read before release) and T-232 (live bundle render) fixes the live reference reaches the alt branch in-game and both reached depth draws report flag=1 against the live reference sums (2 captured/applied, 0 flag=0), reproduced in a second run. The earlier 'reference never reaches the alt ABI' observation was the sums override silently not running, not a routing failure. Open remainder: in some runs no reference handle is delivered for a draw (intermittent), which then falls back to the capture checksum. Previously: the alt-GPU handoff can now use the live reference sums (the reference texture is imported and checksummed on the host when supplied), but in the observed in-game runs the helper never received a reference texture: `VultraLiveRenderSharedFlaggedLiveDepthReference...` does set `live.reference` and `live.expected` to an all-zero checksum, yet the alt branch's reference import did not run, so the proxy's `postdraw-live-depth-reference=...` lines are its own bookkeeping around a non-reference helper call. The proxy must call the reference export for the alt path to compare against the real RTV.

- **K-108** T-224 the one-pixel textured D3D9 boundary shift is explained by a half-pixel attribute-evaluation difference: Vulkan evaluates the varying at pixel centers (row 32 -> v=0.484 -> texel 0), while D3D9 behaves as if it evaluated at the pixel edge (row 32 -> v=0.5 -> texel 1). Emulating D3D9's fixed-point interpolator (or shifting the varying by half a pixel in the interpolator) is out of scope, so the residual stays documented and covered by the opt-in interpolation tolerance.

- **K-100** T-195 the textured D3D9 residual is characterized: with a 2x2 point-sampled texture the sampled texels agree away from boundaries, so there is no row swap; the mismatches are 16 fill-rule edge pixels plus 16 texel-boundary pixels caused by D3D9's fixed-point attribute interpolation versus Vulkan's implementation precision. Not practically resolvable exactly; the coverage-only tolerance rejects them.

- **K-099** T-194 the textured D3D9 replay differs on 64 pixels (max delta 162) with 0 validation errors; the mismatches are a texture-detail band plus the 16 left-edge pixels. The interpolated texture coordinate, the default sampler state or the texture upload orientation is off by about one texel row in places. The coverage-only edge tolerance now rejects this case instead of hiding it.

- **K-098** T-190 D3D9 subset translator covers only mov/add/mul/mad/dp4/def/dcl with vec4 registers and no texture sampling, flow control, predication, PS texture registers or TEXCRDOUT. Validated on one proxy-captured draw; the 16-pixel rasterizer tie-break still needs the documented edge tolerance.

- **K-095** T-182 D3D9 translation is a hand-written mapping for one shader pair, not a D3D9 shader compiler. The replayed probe draw differs on 16 of 4,096 edge pixels (max delta 229) with 0 validation errors - a rasterizer fill-rule/subpixel difference at integral vertex positions - and the capture is still probe-driven (no IDirect3DDevice9 proxy).

- **K-107** T-209 the alt handoff in reference mode compares the rendered image with the *capture's* rtv_after checksum (computed on the host) because the reference ABI supplies none; the proxy's own GPU reference compare still runs, but the alt flag is not the helper-vs-live-RTV gate. A future ABI version could pass the reference sums to the alt path. One title/adapter pair.

- **K-106** T-208 the alt-GPU handoff is skipped whenever the deferred reference mode supplies no expected checksum; in the last run all 9 reached depth draws were handled by the normal single-GPU reference path (9/9 flag=1, 0 flag=0). Running the handoff and the reference compare together still needs the expected sums to be made available in the reference path. Earlier handoff runs matched 1 of 2, and the not-ready explanation is confirmed.

- **K-105** T-207 the not-ready guard added in `PreparePostDrawReplacement` does not cover the reference path: the reference prepare is deferred and the helper is actually called from the deferred apply (`depth_reference_fn`), where no expected checksum is passed at all, so the alt branch sees zero expected sums on first use. A real fix must handle the deferred reference call (skip the alt compare or compute the reference sums there). Confirmed by rerunning: `alt handoff sums actual=1217844407,... expected=0,0,0,0 flag=0 expected-not-ready` then `expected=<actual> flag=1`.

- **K-104** RESOLVED (T-206): the in-game cross-GPU handoff's `flag=0` frame was caused by the caller's expected checksum being all zeros on first use, not by the imported content. With gated sum logging in the alt branch the two frames read `actual=1217844407,2346003814,1018882850,2111665677 expected=0,0,0,0 flag=0` and then `actual=<same> expected=<same> flag=1`. The render is deterministic and correct; the cold frame simply had no reference yet. The branch now marks that case `expected-not-ready` and does not treat an all-zero expected checksum as a match. The proxy should avoid comparing before the reference is available. One title/adapter pair.

- **K-103** T-203 an in-game alt-GPU run was attempted (20MTD with the live depth preflight and `VULTRA_LIVE_RENDER_ALT_GPU=3`, a depth-background replace capture and the T-109 env subset): the game ran, but the live render path did not engage - no live log was produced - so there is no in-game evidence for the handoff yet. The T-109 environment matrix needs to be reproduced (or the proxy's gating inspected) before the handoff can run in-game; the ABI-7 harness remains the validated evidence.

- **K-094** T-175 live depth handoff is validated through the ABI-7 harness with
  harness-created shared textures; the before/depth contents come from the
  capture, not from a running game's live resources, and the handoff renders
  from captured data. Host-memory transfer, sequential render then upload, one
  adapter pair. The AMD render/import cases still show the known 1-ULP
  vendor-specific difference for draw 502.

- **K-093** T-174 cross-GPU handoff is validated in the bridge harness
  (`--bridge-d3d11-handoff`), not in the in-game live ABI path: the live
  D3D11 depth/before resources are still imported and rendered on the
  presenting adapter. The shared texture is a fixed 1024x1024 RGBA8 target with
  a keyed mutex, and the render and upload are sequential. One adapter pair.

- **K-092** T-169 concurrent chains give a measured 1.31x (3.121 s sequential
  one-GPU vs 2.383 s parallel on two GPUs) because every draw still creates its
  own Vulkan device and uploads all resources; only two chains were available,
  and the sequential reference ran on one GPU rather than a forced sequential
  two-GPU path.

- **K-116** T-250 draw_550 differs by 1 ULP (9,412 pixels, max delta 1) on the AMD RX 6500 XT but is byte-exact on the RTX 5060 - the same vendor-specific precision difference as draw 502 (K-091). Five other draws in the range match exactly. One title.

- **K-091** T-167 draw 502 (12-mip BC3 depth-background capture) differs from the
  captured RTV on 9,708 of 2,073,600 pixels with max delta 1 only on the AMD RX
  6500 XT; both the hand-written GLSL path and the external DXBC-to-SPIR-V path
  reproduce it, while the RTX 5060 and RTX 3050 are exact with either path. A
  point-sampling control gives the identical mismatch, so it is not filter
  precision; it is a vendor-specific 1-ULP precision difference for this
  content (the 2593-2602 chain is exact on the AMD card). The capture range
  500-505 is invalid as a whole sequence (interleaved targets, 3 chain
  mismatches); only individual draws were replayed.

- **K-090** T-166 replay profiling shows Vulkan instance/device setup
  (76-142 ms) dominates a replay; pipeline creation is 8-19 ms, submit 1-13 ms
  and readback ~17 ms. Caching the instance process-wide helped the 10-draw
  chain (3.225 s vs 3.500 s) but regressed the 4-draw reference chain
  (1.708 s vs 1.406 s) and was reverted. Per-draw `replay_ms` is reported in
  the sequence JSON. A real speedup needs a replay architecture that reuses
  devices with teardown paid once, measured over longer runs.

- **K-089** T-165 shader-translation cache is per process and not persisted to
  disk; it gives 1.05-1.07x on the measured chains because per-draw Vulkan
  setup, pipeline creation, uploads, the draw and readback dominate. Disable
  with `VULTRA_DXBC_SPIRV_CACHE=0` for comparison.

- **K-088** T-164 persistent replay device pool did not improve wall time and
  was reverted: equal-work 4-draw chain 1.502 s baseline vs 1.891 s pooled
  (validation) / 1.917 s (no validation); 4 tiles on 2 GPUs 0.713 s vs
  1.144 s. Replay is dominated by per-draw uploads, pipeline creation and the
  draw (~1.0 s of logged activity in a 1.85 s process); keeping devices alive
  defers teardown to exit. The legacy sampler fallback kept from the same work
  makes pre-T-159 captures reuse sampler slot 0 instead of failing.

- **K-087** T-162 overlay text uses a full printable-ASCII font but a fixed
  layout (2x FPS line, 1x adapter and GPU-count lines) with no wrapping or
  widgets. `GPUS <n>` counts DXGI adapters, which can differ from the Vulkan
  device count. Dump validation needs an 8-bit backbuffer, the overlay runs on
  the presenting adapter, and it was checked in short runs of one title.

- **K-086** T-161 overlay text covers only digits and `FPSGU` glyphs, one fixed
  2x line at (8,8); GPU adapter text is not shown. Backbuffer dump validation
  needs an 8-bit format. The overlay runs on the presenting adapter (no
  multi-GPU aspect), and stability was checked only in short runs of one title.

- **K-085** T-160 in-game overlay is a solid green quad only (no text, image or
  widget rendering), drawn once per Present into backbuffer 0. Backbuffer dump
  validation is restricted to 8-bit BGRA/RGBA formats. It runs on whichever
  adapter presents the swapchain, so there is no multi-GPU aspect. One title,
  no long-run stability measurement. `VULTRA_OVERLAY=1` is required; the overlay
  is off by default.

- **K-084** T-159 distinct multi-slot sampler state is validated synthetically:
  the live captures bind only sampler slot 0, so the per-slot differential uses
  a non-constant slot-1 texture on draw 2602 (different rendered checksums for
  linear vs nearest). Comparison samplers, border addressing and anisotropic
  filtering remain unsupported, and slots above 3 are not captured. One
  title/adapter.

- **K-083** T-158 multi-group frame replay is validated with a synthetic
  interleaved fixture (live draws plus a no-op second draw per group), not a
  fresh interleaved live capture. Copies that write a replayed resource still
  fail closed, so such live ranges cannot replay. Only the last draw's image is
  exported, and the run used one title range on two GPUs.

- **K-082** T-157 MRT and stencil support is validated with synthetic fixtures
  derived from live draw 2602. The PS declares a single output, so additional
  targets are validated as pass-through (unchanged) rather than a real second
  shader output; independent blend state for targets 2-3 is not captured and is
  rejected. The stencil write control is a manifest edit (REPLACE 255), not a
  live non-trivial stencil draw. Per-tile depth/stencil checksums come from the
  first tile. One title range.

- **K-081** T-156 BC texture support is validated only with synthetic variants
  of live draw 2602 (a solid white 4x4 slot replaced by exactly-decoding BC1/
  BC3 blocks), not a live capture containing a BC texture. Only single-mip 2D
  non-array BC textures are accepted; BC2/BC4/BC5/BC7 are mapped but unexecuted.
  MRT and non-trivial stencil state remain unsupported in the generic path.

- **K-080** T-155 parallel split-frame tiles run concurrently but still create a
  Vulkan instance/device and upload all resources per tile, so the measured
  wall-time speedup is only 1.11-1.19x on 4 GPUs; timing is single-run and
  includes process startup. The fresh 443-455 live range exposes no MRT, BC
  texture or non-trivial stencil state (one RTV per draw across 1000 logged
  draws, only RGBA8 textures, R16 indices, ALWAYS/KEEP stencil, no depth
  writes), so those fail-closed gates remain untested against live data.

- **K-079** T-154 split-frame multi-GPU draw replay is correctness-first. Tiles
  are submitted sequentially and each tile creates its own Vulkan instance and
  device and re-uploads the full before image and textures, so there is no
  speedup. Depth comparison is per tile; depth checksum fields come from the
  first tile. Validated on 4 GPUs (AMD RX 6500 XT, RTX 5060, AMD iGPU, RTX
  3050) for draw 2602 split 2/3/4 ways and draw 449 split 3 ways, all exact with
  depth matching and zero validation errors; a depth-write control fails
  closed with the same 5,388 mismatched samples as single-GPU. One title range.

- **K-078** T-153/T-163 live between-draw clear. In earlier runs the clears of a
  target always preceded a new run of it, so single-target ranges only had the
  clear at their first draw (skipped as already captured), and the clear
  application was validated only by the synthetic T-148 fixture. T-163's fresh
  multi-group range (814-820) contains a clear of rtv 3 at `at_draw=817`
  *inside* group 20's run (which started at 814), and the multi-group replay
  applies it (`applied_clears=1`) while all 7 draws still match exactly across
  RX 6500 XT, RTX 5060 and RTX 3050 with 0 validation errors. The clear is
  applied in host memory to the carried feed, not by a GPU clear command; it is
  one instance in one 7-draw range.

- **K-077** T-152 multi-GPU captured-draw sequence distributes a dependent
  chain, so it runs sequentially with no parallel speedup; color/depth hand off
  through host memory, not peer VRAM. Validated on two NVIDIA GPUs (RTX 3050 +
  RTX 5060); the AMD iGPU was not enumerated in those runs, so cross-vendor
  exactness is not established. One title range. The generic renderer now
  honors the replay GPU index; previously `--gpus` had no effect on it.

- **K-076** T-151 depth carry assumes consecutive sequence draws share one
  depth attachment and checks only the packed plane size; a draw without a
  depth attachment keeps the last known plane for the next draw. Stencil is
  not carried (captured stencil bytes are preserved). Validated on one live
  chain (no writes) and one synthetic write-enabled two-draw fixture.

- **K-075** T-150 general vertex input is validated with a synthetic fixture,
  not a fresh live capture. A two-stream + R32-index variant of the live 2602
  draw replays exactly (`0x062c7872e145356d`, 0 validation errors); the
  per-instance-rate variant renders a different image (`0x4d3d30ff1197f2dd`),
  proving the rate is honored, but only one instance exists. At most four VS
  input locations and a fixed set of DXGI vertex formats are supported; the
  live resource bundle path still accepts one slot-0 binding. One
  title/adapter.

- **K-074** T-149 depth readback executed with Smart App Control disabled.
  Draws 2593/2598/2602 replay exactly with `depth_match=true`, zero validation
  errors and identical depth checksums `0xc438adc49dd5f325` (live depth planes
  are zero with `depth_write=0`). A `depth_write=1` control writes 5,388 depth
  samples (max delta 0.9003) while color stays exact, and the replay fails with
  "replayed depth does not match the captured depth". Depth-plane 1.0 controls
  mismatch all 1,440,000 samples. Limits: one title/adapter, D32S8 single
  sample only, the write-enabled control is a synthetic manifest edit (no live
  draw writes depth), the sequence does not carry depth between draws, and
  stencil is not compared.

- **K-071** T-145 external-backend frame-sequence replay plumbing executed; the
  first attempt had no successful external replay. `RunCapturedFrameSequence`
  accepts `shader_dir`/`external_backend` and passes them to each per-draw
  `RunCapturedDrawReplay`; the sequence CLI reuses
  `--draw-replay-external-backend --draw-replay-shader-dir`, and JSON carries
  `external_backend`, `shader_dir` and per-draw `translator`. T-147 generalized
  external mode beyond the textured Unity draw; the textured-Unity-only and
  depth gates no longer apply to generic captures, and the live 2593-2602 chain
  replays 10/10 exactly. Specialized hand-written fixtures remain rejected in
  external mode. See K-072 for the remaining generic-path limits.

- **K-070** T-144 draw-log stable IDs executed in the WARP test. `LogDraw`
  records the first non-null bound RTV's `rtv_id` and `rtv_resource_id`; the
  draw-log path cache is resettable for tests, and the WARP draw-log test sets
  the path before `InstallDrawHooks`, checks stability across repeated draws, a
  distinct second target and a slot-0-hole draw. 165 tests, 0 failures; the
  logged IDs are 1,1,2,2 including the hole draw. A live metadata-only scan was
  blocked (no draw log). Limits: no game-scan evidence; IDs use the same
  pointer-keyed map (aliasing after release); the draw-log file grows with every
  logged draw; only one target identity is recorded per draw.

- **K-069** T-143 frame-sequence image export is a synthetic-fixture BMP
  artifact, not presentation. `WriteBmp32` writes a 32-bit bottom-up BGRA BMP;
  `--frame-sequence-image` exports the final replay image and the JSON carries
  path/extent/FNV checksum/error. The writer flushes/closes before success and
  removes partial files on failure; a failed final draw exports its own
  attempted image, never an earlier draw's; an early copy/setup failure exports
  no image and sets `image_error`. The 1920x1080 image is 8,294,454
  bytes; the 8.3 MB BMP and fixture binaries are not committed. Limits: BMP
  only (no PNG), file export is not swapchain presentation or overlay,
  `image_checksum` is FNV-1a over RGBA (the file SHA-256 is recorded
  separately), one title/adapter, and copies/resolves that write the replayed
  resource still fail closed.

- **K-068** T-142 resource-aware frame validation groups by stable
  `rtv_resource_id` when present and falls back to format/extent/samples when
  absent; malformed `rtv_id`/`rtv_resource_id` tokens fail closed. The live
  806-810 capture now reports two groups (resources 29 and 32) and the sequence
  rejects it at the one-group preflight. Limits: a capture with mixed ID
  coverage (some draws with IDs, some without) splits into resource and shape
  groups, which can be valid as a multi-target frame but is not a single-target
  sequence; `valid` does not imply a single replayable target. One live
  capture/adapter.

- **K-067** T-141 live 806-810 capture assessment is one run, no replay. The
  capture has 5 draws on two alternating resources (29 and 32), 17 shaders and
  3,207 events (48 in range, no clear). The pre-T-142 shape-only validator
  accepted it as one target group; T-142's resource-aware grouping reports two
  groups and the sequence rejects it at the one-group preflight. Two draws use
  the supported Unity sprite pair, three use an unsupported pair. The earlier
  `at_draw=808` clear did not reproduce because draw ordinals shift between
  runs, so no live intermediate clear was applied. The ~260 MB draw binaries
  and full event log are not committed; the DXBC binaries are not committed
  (only the shader manifest). One title/range/adapter.

- **K-066** T-140 frame-sequence event guards are test-only. The sequence
  classifies in-window clears, copies and resolves: pre-first and wrong-`rtv_id`
  clears are skipped/counted; matching clears require single-sample
  `R8G8B8A8_UNORM` (28) or fail `unsupported-format`; copies/resolves that write
  the replayed resource fail `unsupported-event`; read-only copies/resolves are
  left to the per-draw capture; missing `rtv_resource_id`, malformed event lines,
  unknown events and disagreeing stable resource IDs fail closed. The
  review-fix build executed 163 tests, 0 failures; an earlier build was
  intermittently Smart App Control-blocked (Device Guard exit 4551), and the
  new malformed/mixed-ID/MSAA cases were also executed through the
  `vultra_bench` CLI. Limits:
  copies/resolves are still not replayed; skipped clears are counted but not
  individually logged; no live frame with an intermediate clear has been
  replayed; the live 0-2 event log's in-range copies read resource 14 rather
  than write it, so they are ignored; the clear fill does not handle sRGB/BGRA
  or MSAA. Pointer-ID aliasing and the uncapped process-wide event log remain
  (K-065). One title/adapter.

- **K-065** T-138 frame-event capture records `ClearRenderTargetView`,
  `CopyResource`, `CopySubresourceRegion` and `ResolveSubresource` with stable
  RTV/resource IDs. The WARP test and a live 20MTD range 0-2 capture pass; all
  three manifests report `rtv_id=1 rtv_resource_id=14`. Limits: the event log is
  process-wide, grows beyond the captured range and is unbounded (3,216 events
  in a 15 s run); the sequence's `LoadFrameEvents` reads the whole event file
  uncapped; payloads
  record IDs and subresource indices, not copied bytes or boxes; the 162.9 MB
  binary capture and full event log are not committed. T-139 applies
  between-draw clear events to the sequence's intermediate image, requires
  `rtv_id` on every draw manifest and matches the event's `rtv_id`; the clear
  test executed with `at_draw=2`, `applied=1`, final mismatch 2,073,600 pixels.
  A non-matching `rtv_id=2` clear is skipped (`applied=0`, final match) and a
  hermetic fixture without manifest `rtv_id` fails closed
  (`unsupported-capture`); 158 tests, 0 failures. The captured 0-2 clear is
  before the first draw, so its sequence is unchanged.
  Residuals: pointer-keyed IDs can alias after release; every hooked call
  still assigns IDs and formats the event line even when no event path is
  configured (`FrameEventPath()` probes the environment per call and the write
  is skipped when unset), and the process-wide event log is unbounded; the
  clear fill assumes RGBA8 UNORM, so sRGB/BGRA targets are not handled. Copies
  and resolves are recorded but not replayed; T-140 later fails closed when a
  copy/resolve writes the replayed resource and leaves read-only copies/resolves to the
  per-draw capture.


- **K-062** T-095 deferred-context capture is synthetic-only. With
  `VULTRA_DRAW_FULL_DIR` and `VULTRA_DRAW_FULL_DEFERRED=1`, a deferred
  `Draw`/`DrawIndexed` records staging copies for vertex-buffer slot 0, the index
  buffer, VS/PS constant buffers 0-7, the PS texture and the RTV before/after;
  it captures full blend, depth/stencil and rasterizer state. The manifest and
  `deferred_status.txt` are written only after the immediate
  `ExecuteCommandList` executes the command list returned by
  `FinishCommandList`; an unrelated list does not complete the capture. The
  candidate filter requires single-mip, single-slice `Texture2D` SRV/RTV views;
  multi-mip/array/3D/cube views are rejected. Only vertex-buffer slot 0 is
  captured on the deferred path (the immediate path captures 16). Only contexts
  from the base `ID3D11Device::CreateDeferredContext` are hooked;
  `QueryInterface` forwards `ID3D11Device1/2/3`, so `CreateDeferredContext1/2/3`
  bypass the wrapper. Deferred instanced/indirect draws are forwarded but not
  captured, deferred ordinals are assigned at record time, and the immediate
  capture filters/`VULTRA_DRAW_FULL_INDEX` do not select deferred draws. Depth
  and stencil resources are not read back, so depth-tested deferred captures
  cannot be replayed. One diagnostic slot exists at a time; only the first
  `FinishCommandList` after the selected draw is associated. A command list that
  is recorded but never executed keeps the slot and staging resources until
  process exit. The capture holds a reference on the recording context, so an
  app that releases the context before execution cannot cause address reuse;
  the capture and its context remain alive until execution or process exit.
  Staging copies execute at `ExecuteCommandList` time, so a dynamic/constant
  buffer update between `FinishCommandList` and execution changes the captured
  bytes (the same bytes the draw consumes). Immediate and deferred capture share
  `VULTRA_DRAW_FULL_DIR` and file names; do not enable both at once. No real
  game has exercised the path, and it is validated only on the installed
  NVIDIA runtime. Shader hashes remain zero unless a compiler proxy is staged,
  and the deferred capture has not been replayed through Vulkan. Evidence:
  `docs/benchmarks/2026-12-09-t095-deferred-capture/`; verification:
  `scripts/verify-deferred-capture.ps1`.

## Open technical questions
- Which true peer-VRAM mechanism (vendor peer APIs, NVLink, or a D3D12/Vulkan
  interop path) can avoid system memory, since D3D12 cross-adapter resources are
  system-memory-backed and `OPAQUE_WIN32` is same-physical-device only. CUDA
  reports no peer access and there is no NVLink on this machine, so a different
  hardware configuration is required. Host staging, shared host memory and
  D3D12 cross-adapter sharing are measured.
- How much of the current transfer cost disappears after the owner's PCIe link
  fix; the recorded numbers must be re-measured, not extrapolated.
- Render-pass distribution requires real dependency analysis (VGIR) before it can
  be enabled safely.
- AFR is only the T-122 precomputed probe; live game AFR and temporal-effect
  compatibility detection remain.

- **K-118** T-413 texture-view capture is implemented but not yet exercised
  end-to-end. The proxy now captures 2D array, cube and 3D SRVs slice by slice
  and records a `Texture3D`'s depth; the capture loader maps the raw
  `D3D11_SRV_DIMENSION` and is unit-tested (T-415: a WARP device with a 2-slice
  2D array, a six-face cube and a 2-slice 3D texture checks the `[mip][slice][row]`
  layout). T-417 captured all four view types live from `vultra_d3d11_app
  --texture-views` through the staged proxies and replayed the draw exactly with
  validation clean. No game has yet bound such a view in PS slots 0-3 during a
  live run (20 Minutes Till Dawn, Lethal Company and ENA Dream BBQ captures were
  all `dim=4`, and a 20MTD capture after the T-418 eight-slot extension still
  showed only `dim=4`), and Racket Nx cannot be re-captured on this machine
  because SteamVR reports `HmdNotFound` (no headset attached). T-418 extended
  capture and replay to PS slots 0-7; a cube at slot 6 from the test app
  replayed exactly. T-419 captured array and cube views from Lethal Company:
  draw_895 (array views at t1/t2) replayed exactly with validation clean, while
  the cube draws (825-839) render into multisampled or non-2D RTVs that the
  replay path does not support yet, and draw_894 fails on missing captured
  binaries. T-420 replayed Lethal Company draws 873-875 with cube SRVs and
  R11G11B10 targets exactly (val=0); draw_871 still fails on a manifest/slot
  metadata disagreement was fixed by T-421 (it skipped the legacy texture
  agreement when `texture_ok=0`), and T-421 also captured single slices of
  array RTVs, so Lethal Company draw_828 (cube-face R16G16B16A16_FLOAT target)
  replays exactly. T-422 made MSAA targets replayable (they are resolved before
  readback; a 4x MSAA app draw replays exactly) and accepted TEXTURE2DMS views.
  Neighboring cube-face draws 829/830 still do not match: draws 828-830 have
  identical captured SRVs and shaders but distinct PS constant buffers and
  D3D11 outputs, and replaying 829 reproduces 828's output exactly - recorded,
  not fixed (next step: record sampled-texture resource IDs and RTV slices to
  detect render-target feedback). T-431 added multi-slice RTV capture: every
  slice is captured, the replay renders one layer and requires slice 0 to match
  while the other slices stay untouched (a 2-slice app RTV replays exactly).
  T-425 found the main cube-face cause: the
  capture always read mip 0 while later draws render mip 1, 2, ...; it now
  maps the RTV's actual mip slice and records the mip extent, and mip>0 faces
  replay exactly (813/815/816) with one still mismatching (814). Multiple-slice
  RTVs remain unsupported. Re-capturing
  needs a headset or SteamVR's null driver, a configuration change that
  requires the owner's approval. The old Racket capture still has `ok=0` for
  its cube and 3D slots, so draw_1 lacks its cube texture. draw_2 had one
  validation error (`VUID-RuntimeSpirv-maintenance4-06817`) that T-414 fixed by
  enabling Vulkan 1.3 maintenance4 on the translation device.

- **K-119** Racket Nx replay status after T-413: draw_0 and draw_3 replay
  exactly (validation clean), draw_1 fails with "the external PS samples a
  texture slot the capture lacks" (the cube SRV at slot 3 was not captured),
  and draw_2 matches pixels but keeps one validation error. The draw_3 3D slot
  is empty in the capture, so its exact replay does not prove 3D sampling.

- **K-120** T-423: the PS constant buffer does not affect the replay output.
  Draws 831/832/833 of a Lethal Company capture have an identical sampled cube
  chain but distinct `ps_cb0` data (3 bytes) and distinct D3D11 outputs.
  Replaying all three produces the same rendered checksum (831's exact output);
  swapping 832's `ps_cb0` for 831's, or zeroing it, changes nothing. The PS
  SPIR-V does read `cb0` members 0, 1, 2, 4, 5 and 6. The descriptor is written
  to set 1 binding 0 and validation is clean. T-424 confirmed the canonicalized
  SPIR-V has cb0 at set 1 binding 0, that the descriptor write uses
  VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER with range 176 and that the mapped buffer
  holds the captured bytes. T-426 corrected the earlier conclusion: zeroing
  draw_813's `ps_cb0` does change its rendered checksum (exact value ->
  0xcb9a459c55e22325, matching neither before nor after), so the PS constant
  buffer reaches the shader. The no-effect observation on draw_832 was
  entangled with the mip-slice bug fixed in T-425. draw_814 still mismatches
  (D3D11's draw changes nothing while the replay writes). T-428 disassembled the
  PS: it has no discard/terminate ops and the CB is applied, but near-identical
  per-face transforms sample the same result in the replay and not in D3D11.
  T-429 forced point filtering and mip 0, which changed nothing, so filtering
  and mip selection are ruled out. T-430 gave the test app's array, cube and 3D
  views distinct per-slice colors and replayed them exactly, which refutes the
  cube-direction convention as the cause. The residual is still unexplained;
  it may be derivative/LOD precision for this specific shader. T-432 added
  spatial diagnostics: the 5616 mismatching samples form a contiguous full-width
  band (top 44 of 128 rows) and differ from both the before and after images,
  which is consistent with a face-selection/direction difference in that region.
  T-433 then replayed face-crossing cube directions (all quadrants), array
  slice 1 and a varying 3D z exactly, so face selection is validated for those
  ranges too. T-434 decoded a face/mip-coded cube: the whole target samples
  face 1 mip 2, so the band is not a face or mip boundary, and forcing mip 0
  was shown to be effective. The residual is within one face/mip - sampled
  texel content or shader arithmetic. T-435 added a value-based half-float
  comparison: draw_813/815 report zero relative error while draw_814 reports
  max_rel=1, and per-pixel analysis shows zero visible RGB mismatches with all
  5616 mismatches in alpha (rendered 255 vs D3D11 0). The residual is
  alpha-only, so RGB reproduces D3D11 exactly. T-436 separated the channels in
  the report (draw_814 rgb=0 alpha=1) and showed the captured after image is
  (0,0,0,0) in rows 0-43 and (0,0,0,1) below - identical to its before image -
  while the replay writes alpha 1. Zeroing the sampled cube's alpha or the LUT's
  alpha does not change the replayed alpha. T-437 disassembled the PS: it stores
  `SV_Target.w = float_1`, a constant, so the residual is not an alpha
  computation at all. The captured after image is (0,0,0,0) in rows 0-43 and
  (0,0,0,1) below and equals before, i.e. D3D11 left rows 0-43 unwritten while
  the replay rasterizes the full target - a coverage/write difference that the
  draw-only capture cannot distinguish from a skipped draw. T-438 compared the
  full draw_813/draw_814 manifests: only draw_index and rtv_id differ (same
  viewport, scissor off, fill, cull, front-CCW, shaders, CBs, sampler and depth
  state), and the VS writes all four SV_POSITION components. The residual is
  therefore a D3D-side write/skip difference invisible to draw-only capture.
  T-439 replayed all 42 cube-face draws of a fresh capture: 31 match, and the
  failures follow a face pattern - slice 0 (the only face whose draw changes
  the target) matches at every mip, slice 1 mismatches at every mip, and mip 0
  also fails slices 2-5. The residual is the unchanged-target case. T-442
  captured predication: none of the 42 cube-face draws is predicated, and a
  face/mip-coded cube shows the sampled face does follow the destination face
  (slice-0 draw -> face 0, slice-1 draw -> face 1), so the identical replay
  checksums come from similar face content after the LUT-weighted math, not
  from an ignored transform. D3D11's differing slice-1 reference remains
  unexplained. T-443 showed the replay of that draw matches neither before nor
  after and found inter-draw copy traffic on the cube resource in
  frame_events.txt (faces copied in from another resource and copied out again,
  no clears). Those copies are outside the draw-only capture model, so a
  frame-level replay including them is the next step. T-444 correlated the
  events with the draw's resources: the sampled cube (199) is only ever a copy
  source, the RTV cube (203) receives mip-0 copies at 812 and is copied out at
  813/814, and none touch draw 813's mip-1 slice-1 target - so an event-applying
  replay would leave its inputs unchanged. The copies do not explain the
  mismatch either. T-446 added a viewport control: slice 0 matches with the
  full captured viewport but mismatches when restricted to rows 44-127, so the
  viewport is accurate and slice 0 is fully covered; slice 1 is therefore a
  genuine D3D-side no-op with identical capturable state. T-448 then measured
  occlusion: every cube-face draw has a nonzero count equal to the target area
  (mip 0: 65536, mip 1: 16384, mip 2: 4096), so D3D does execute them with full
  coverage and the no-op explanation is falsified - the after image equalling
  before means the written values equal the pre-existing content. The residual
  is a shader-result difference. Recorded, not fixed.

- **K-121** T-453: a deferred-context array-RTV draw crashes inside the AMD
  driver (`amdxx64.dll`, 0xc0000005) when captured, so the subresource-aware
  deferred readback cannot be validated end to end on this machine. The
  deferred 2D capture works and replays exactly, and the subresource math has
  a WARP unit test (T-452). T-454 retried on an RTX 5060: it still crashes
  (now in `nvwgf2umx.dll`), including with the proxy capture disabled, so the
  fault is the probe's deferred array-RTV usage pattern rather than a vendor
  driver or the readback. T-455 then tested a mip-1 RTV instead of an array
  slice and it also crashed, so a deferred draw into any non-zero subresource of
  the target crashes in the driver on both vendors; the probe is back to a
  mip-0 2D target.

- **K-122** T-459: the RTV-after capture used `CopyResource` of the whole
  texture plus a manual slice offset, which read the wrong subresource for most
  cube faces (only 9/42 targets appeared changed). Copying the exact
  subresource with `CopySubresourceRegion` fixes that. T-460 corrected the
  tally: the earlier 32/42 figure reused stale per-draw JSONs, and the fresh
  tally is 42/42 (mips 0-6 all 6/6). The slice-1/draw_814 contradiction and the
  apparent CB-sensitivity residual were readback artifacts, not shader
  differences.

- **K-123** T-477: live-shared rendering now accepts externally translated
  shader pairs (the entry points previously rejected anything but the Unity
  sprite pair before translation). Racket Nx draw_0 validates on GPU 0; on
  GPUs 1 and 3 the checksum, flag, external and validation checks all pass but
  one negative helper case was not rejected. T-478 found the case was rejected
  on NVIDIA too, just at a later API step (memory allocation instead of handle
  properties), so it now accepts any rejection; the harness validates on GPUs
  0, 1 and 3.

- **K-124** T-494: the ping-pong chain validates on one GPU (draw N's shared
  output as draw N+1's before, exact reference match on AMD and NVIDIA). The
  copy required holding both keyed mutexes. A cross-GPU chain is still not
  possible over shared NT handles (K-119/T-480); it must move the intermediate
  through host memory. T-496 implemented that: a second D3D11 device on another
  adapter receives the host intermediate and renders the next draw, validating
  the cross-GPU chained handoff in both directions (AMD -> NVIDIA and
  NVIDIA -> AMD).
