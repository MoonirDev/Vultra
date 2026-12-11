# Vultra — Architectural Decisions

Format: ID, date, status, decision, rationale, consequences.

## ADR-001 — C++20 + CMake + Ninja for the runtime
Status: accepted
The performance-critical runtime uses C++20 with MSVC on Windows. CMake with the
Ninja generator is the single build system. Rust remains an option for isolated
future components (e.g., installer or addon host), but the rendering path is C++
to keep Vulkan interop and allocation control direct.

## ADR-002 — Dynamic Vulkan loading, no link-time loader dependency
Status: accepted
All Vulkan entry points are resolved at runtime. Rationale: the development
machine has NVIDIA's Vulkan driver but no registered system loader; dynamic
loading lets Vultra locate a driver-provided loader, report precise diagnostics,
and port to Linux via dlopen. Consequence: every used function must be declared
and resolved; missing functions fail with an explicit error.

## ADR-003 — Independent logical devices for multi-GPU
Status: accepted
Vultra creates one VkDevice per physical GPU and never assumes that GPUs can form
a device group. The two GPUs on the development machine report separate device
groups (no SLI/NVLink). Device groups are enumerated and may be used later as an
optimization when available.

## ADR-004 — CPU-staged readback for the first validated workload
Status: accepted (MVP), superseded later by Vultra Bridge
The first split-frame benchmark reads each GPU's tile back to host memory and
composes on the CPU. This is transparent, portable across vendors, and easy to
validate. It is not the production transfer path; external memory/semaphore
interop is planned in Vultra Bridge. Performance reports separate transfer and
compose time from GPU execution so the bottleneck is explicit.

## ADR-005 — Integer-deterministic workloads for correctness
Status: accepted
Benchmark shaders use 32-bit integer math where final validation must be
byte-exact across GPU architectures. Render validation additionally reports
per-pixel mismatches. This avoids masking real differences behind float
tolerances and makes regression detection meaningful.

## ADR-006 — Weighted row partition with measured calibration
Status: accepted
The scheduler measures each GPU's throughput on a short calibration pass and
allocates rows proportionally, with a minimum tile height and a deterministic
remainder rule. No GPU model names are hardcoded. Hysteresis/cooldowns and
transfer-aware cost modeling are planned; the MVP plan is recomputed per run.

## ADR-007 — Launcher: Win32 + Direct2D instead of Qt/WinUI/Dear ImGui
Status: accepted
A native Win32 window with Direct2D/DirectWrite provides a lightweight,
dependency-free UI (no Qt runtime, no web runtime) and full control over
rendering performance. Trade-off: more manual UI code than Dear ImGui. The
launcher never blocks on benchmark execution; work runs in a child process.
Qt/WinUI were rejected for deployment size and dependency complexity at this
stage; Dear ImGui remains an option for developer tools.

## ADR-008 — Benchmarks run in a separate process
Status: accepted
A benchmark crash or device loss cannot destabilize the launcher. The launcher
invokes `vultra_bench.exe` with JSON output, captures logs, enforces a timeout,
and displays results only after parsing. This also enables headless CI runs.

## ADR-009 — No bundled third-party binaries
Status: accepted
The repository contains no NVIDIA/AMD/Intel binaries and no translation-layer
binaries. The runtime locates installed Vulkan drivers and shader tools at
runtime. This avoids redistribution/licensing problems. Any future third-party
integration must be documented in LICENSES.md with its obligations.

## ADR-010 — Environment-specific Vulkan bootstrap, not a system modification
Status: accepted
When no system loader is registered, Vultra locates the loader shipped inside
the installed display driver and the driver's ICD JSON, then loads them for its
own process only. It does not write to System32, the registry, or global
environment variables without explicit user action. This is documented as a
development-environment workaround in KNOWN_ISSUES.md.

## ADR-011 — Archive raw benchmark reports as evidence
Status: accepted
Unmodified JSON reports from real runs are copied into `docs/benchmarks/` with
date/hardware names, and `BENCHMARKS.md` cites them. Numbers are never
hand-entered without a report, and reports are never edited to look better.
Consequence: the repository grows slightly and reports contain the host name,
GPU UUIDs and driver versions. That is acceptable for this development
repository; reports must be scrubbed or regenerated before any public release.

## ADR-012 — Correctness and performance are reported separately
Status: accepted
A green "validated" status means output correctness only. Speedup is a separate
metric, displayed in red when below 1.0x, and the launcher explicitly says when
an end-to-end run was slower than single-GPU due to transfer time. Rationale:
the first distributed workload validates exactly but is transfer-bound on the
current hardware; conflating validation with a performance win would be
misleading. Consequence: the UI may report a successful run as slower, which is
the intended honest behavior.

## ADR-013 — Requested distributed validation must actually run
Status: accepted
A multi-GPU request does not count as validated unless the distributed workload
executed and its output matched the single-GPU reference. If only one usable GPU
or fewer than two calibrated workers are available, the result is
`distributed-skipped` with `success=false`, `distributed_validated=false` and CLI
exit code 3. An explicitly requested single-GPU run (`--single-only`) may be
`single-gpu-only` and successful. Rationale: an earlier implementation wrote
`success=true` for skipped distributed paths, which could show green
"validated" and exit 0 without testing multi-GPU execution. Consequence:
launchers and CI must distinguish "correct single-GPU run", "validated
distributed run" and "requested distributed run that did not execute"; reports
carry `multi_gpu_requested` and `distributed_validated` for this purpose.

## ADR-014 — Reports must describe their own workload
Status: accepted
Every report records resolution, iterations, compute/render passes, render
layers, seed, build information, multi-GPU request and distributed-validation
state. Rationale: archived evidence is only reproducible if the workload is
recorded with it; the earlier reports required `BENCHMARKS.md` to explain their
configuration. Consequence: reports written before this change are marked as
lacking workload metadata; comparisons across report generations must check the
fields rather than assume defaults.

## ADR-015 — Report schema 2 and legacy reports are unverified
Status: accepted
Schema 2 adds per-GPU `usable` / `selected` / `participated` state,
`participating_gpus`, `validation_enabled`, a configure-time build ID and the
existing workload/multi-GPU/distributed-validation fields. The launcher treats
reports without these fields as legacy and shows them as `unverified`; it never
infers suite-level validation from `success` alone. Rationale: the first fix
pass still allowed old or malformed reports to show green validation, and
`selected` was being displayed as hardware usability. Consequence: consumers
must handle schema-1 reports conservatively and should re-run the benchmark to
produce current evidence.

## ADR-016 — Distributed validation requires actual multi-GPU participation
Status: accepted (extends ADR-013)
A requested distributed run is validated only when at least two calibrated GPUs
receive tiles and every calibrated GPU participates. The scheduler may return
one tile when the image has fewer rows than GPUs; the benchmark rejects that
plan instead of marking a single-GPU execution as distributed. Consequence:
tiny or degenerate workloads report `distributed-skipped` and exit 3; they must
not be used as multi-GPU evidence.

## ADR-017 — Build identity is generated at configure time
Status: accepted
CMake embeds an ISO UTC timestamp and short git commit (with `-dirty` when the
tree is modified) into `BuildInfoSummary()` and every report. Rationale: the
previous `__DATE__` / `__TIME__` string changed only when `version.cpp` was
compiled, so a relinked binary could carry a stale identity. Consequence:
`scripts/build.ps1` reconfigures on every build; direct Ninja builds without a
configure step can still carry the previous ID, which is documented.

## ADR-018 - Bridge capability queries do not imply peer-to-peer support
Status: accepted
`vultra_bench --bridge-capabilities` is a read-only query of
`vkGetPhysicalDeviceExternalBufferProperties` and
`vkGetPhysicalDeviceExternalSemaphoreProperties`. It records export/import
feature bits and compatible handle types, but it does not export a Win32 handle,
import it on another device, or measure transfer bandwidth/latency. Rationale:
the research shows external memory is UUID/driver-gated and capability bits do
not prove cross-device interoperability. Consequence: a capability report must
never be presented as a successful Bridge transfer; T-010 still requires an
export/import experiment and measured copy.

## ADR-019 - OPAQUE_WIN32 is a same-physical-device path
Status: accepted
`OPAQUE_WIN32` external-memory handles are same-physical-device only.
`VUID-VkImportMemoryWin32HandleInfoKHR-handle-00659` and
`VUID-VkMemoryAllocateInfo-None-00644` require the exporting and importing
physical-device lists to match, and `vkGetMemoryWin32HandlePropertiesKHR` must
not be called with an opaque handle type
(`VUID-vkGetMemoryWin32HandlePropertiesKHR-handleType-00666`). The transfer
probe therefore creates two logical devices on one physical GPU, reuses the
source allocation size and memory type
(`VUID-VkMemoryAllocateInfo-allocationSize-01743`), and never attempts a
cross-physical-device import. Same-device import validated on all three GPUs;
T-037 measures host staging and T-040 measures shared host memory. True
T-045 evaluated CUDA peer VRAM and found no peer access on this hardware;
another `OPAQUE_WIN32` attempt is not a valid path.

## ADR-020 - Host-staged transfer is the cross-device baseline
Status: accepted (experimental)

`vultra_bench --bridge-host` uses source readback -> host copy -> destination
upload for cross-device transfer. Rationale: `OPAQUE_WIN32` is same-device only,
and D3D12 cross-adapter heaps and vendor peer APIs are not implemented or
validated. Host staging is vendor-independent, uses only core Vulkan transfer
commands, and already underpins the validated distributed benchmarks.
Consequence: the probe measures a real cross-device transfer and verifies exact
content, but it is a fallback baseline, not a peer-to-peer path.
Reports must say so. The measured total includes synchronous submit/wait latency
and a host memcpy; it is not a claim about direct Bridge throughput. Shared
host memory is ADR-021; T-045 evaluated CUDA peer VRAM and found no peer access
on this hardware.

## ADR-021 - Shared host memory is a direct shared-host path
Status: accepted (experimental, T-043)

`vultra_bench --bridge-host-memory` imports one aligned host allocation into two
distinct physical devices with `VK_EXT_external_memory_host`. The source GPU
writes directly into shared host memory and the destination GPU reads directly
from it, removing the CPU copy from the measured path. Rationale: the extension
is supported by all three GPUs here, requires no vendor API or D3D12
interoperability, and can be validated by comparing both the shared host bytes
and the destination buffer. After warm-up both ends are poisoned, so a measured
copy that silently does nothing cannot pass on warm-up data. The destination
host-pointer properties are re-queried after the source import. Consequence:
this is a direct shared-memory path, but not peer-to-peer; both GPUs still
traverse PCIe to host memory. The probe requires a host-visible coherent
imported memory type and imports the same allocation into two different
physical devices (the spec does not guarantee multiple imports into one
physical device). D3D12 cross-adapter sharing is ADR-022/T-042; vendor peer APIs
and true peer VRAM remain unavailable on this hardware (T-045 negative).

## ADR-022 - D3D12 cross-adapter sharing is a feasibility probe
Status: experimental (T-042)

`vultra_bench --bridge-peer-d3d12` creates a row-major `Texture2D` with
`D3D12_HEAP_FLAG_SHARED | D3D12_HEAP_FLAG_SHARED_CROSS_ADAPTER`, shares it with
`CreateSharedHandle`, opens it on the destination adapter, and copies source
buffer -> shared texture -> destination buffer with D3D12 copy queues. Rationale:
this is the vendor-supported cross-adapter mechanism available on this machine;
the Vulkan external-memory path cannot do cross-physical-device `OPAQUE_WIN32`.
Consequence: Microsoft documents cross-adapter resources as system-memory-backed,
so this is not peer VRAM. It is a D3D12-only probe, not a Vulkan transfer path.
`CrossAdapterRowMajorTextureSupported=false` means copy-only support; `true`
adds SRV/UAV/RTV support. The probe uses copies only, records the per-adapter
bits and the effective result separately, and does not test shader/render views.
T-045 evaluated CUDA peer VRAM and found no peer access on this hardware.

## ADR-023 - Peer-VRAM capability is hardware-gated
Status: evaluated (T-045, negative on this machine)

`vultra_bench --bridge-peer-vram` loads `nvcuda.dll`, matches CUDA devices to
Vulkan UUIDs, and queries `cuDeviceCanAccessPeer` in both directions. If both
directions report access, it runs a `cuMemcpyPeer` exact-readback transfer. On
this machine the RTX 5060 and RTX 3050 are connected through a PCIe Host Bridge
(PHB) with no NVLink, and CUDA reports no peer access in either direction. The
AMD integrated GPU has no matching CUDA device. Consequence: no true peer-VRAM
path is available here; the probe returns `unsupported` with the capability
evidence rather than fabricating a measurement. The `cuMemcpyPeer` transfer
path is implemented for hardware with peer access but is untested on this
machine. D3D12 cross-adapter sharing is system-memory-backed and does not
substitute for peer VRAM.

## ADR-024 - Pass-through proxy is opt-in and forwards to System32
Status: experimental; accepted after T-049/T-055, Low residuals documented

The D3D11 proxy is a separate DLL that exports the device-creation entry points
and forwards each call to `System32\d3d11.dll`, loaded by absolute path. It is
never installed over the system DLL and is never loaded into a game by Vultra.
The shared `StagedProxy` helper creates a uniquely named directory exclusively,
rejects reparse points, copies the proxy there as `d3d11.dll`, loads it
explicitly with `LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32`,
and checks cleanup. The proxy uses `InitOnceExecuteOnce` to load the real DLL
once, guards against the loader returning itself instead of the System32 module,
and returns the actual loaded module path for verification. This establishes the
substitution mechanism without hooking, injection or system modification.

Consequences: the probe validates forwarding, not translation. Only the
device-creation exports are covered; DXGI, resource, shader and command
interception are future work. The temporary copy is deleted after the run, and
the proxy is not part of the launcher's normal launch path. Shipping any
third-party translation DLL still requires a licensing ADR (ADR-009).

T-050 adds a windowed variant that creates a swapchain, clears the backbuffer,
reads it back and presents once through the direct and proxied paths. It checks
the readback checksum, not a scene or shader. `Present` must return `S_OK`;
occluded status is not counted as presented. The window is a fixed-size probe
window, not a game window, and the probe requires an interactive desktop. The
proxy is statically linked and is not a drop-in `d3d11.dll`; it exports three of
the creation entry points and `D3D11CreateDeviceForD3D12` is omitted. The real
System32 module handle is cached for the proxy's process lifetime and is not
released; this is benign for the one-shot probe process.

## ADR-025 - Feature-level probing is opt-in and separate from the read-only probe
Status: experimental; accepted after T-056/T-057, Low residuals fixed

The read-only capability probe must not create devices. Feature levels require
device/context creation, so they live in a separate `--translation-features`
mode. It creates a D3D11 device (hardware, WARP fallback), a D3D12 device and an
OpenGL context, reports the actual levels/version, and releases everything.
Consequences: the mode is visibly opt-in, reports per-API failures, and does not
render or touch a game process. It is a capability probe, not a translation or
performance validation. On this machine it reports D3D11 11_1, D3D12 12_2 and
OpenGL 4.6.0 on the RTX 5060.

## ADR-026 - Distributed presentation uses a host-composed Vulkan swapchain frame
Status: experimental; accepted after T-058/T-059, Low residuals fixed

The first distributed presentation path runs one distributed render, composes
the frame on the host, uploads it to a device-local image, blits it into a Win32
Vulkan swapchain image, optionally reads it back for exact comparison, and
presents once. This proves the compose/upload/present chain without claiming a
continuous game loop. Consequences: the host round-trip is not a production
zero-copy path; frame pacing, resize/out-of-date recreation and continuous
presentation are future work. If the distributed render fails validation, the
CLI presents a single-GPU reference frame and records the fallback. The
presentation window is a fixed-size probe window, not a game window.

## ADR-027 - Continuous presentation is a paced synthetic probe
Status: experimental; accepted after T-061/T-062, Low docs cleaned up

The continuous loop keeps a Win32 Vulkan swapchain alive, animates a validated
base frame deterministically, presents N frames at a target FPS, and validates
each presented image by readback when the extent matches the base frame. It
recreates the swapchain on explicit intervals, out-of-date/suboptimal results
and window resize, with separate recreation-reason counters and deterministic
resize diagnostics. Work time and paced period are reported separately.
Consequences: the loop proves persistent presentation, pacing and recreation,
but it is not a game loop and does not present game content. Per-frame readback
synchronizes the CPU and contributes to work spikes, but average work is small;
pacing/scheduling dominate. Resized frames are reported as unvalidated.
`--validation` controls Vulkan API layers, while readback
validation is always attempted when supported. A failed distributed base-frame
validation falls back to a single-GPU base frame.

## ADR-052 - Scheduler cost model is transfer-aware and hysteretic
Status: accepted as an experimental planning model (T-016)

The scheduler estimates per-row compute and transfer cost from calibration
supplied by the caller and uses the inverse per-row cost as partition weights.
A zero link rate means "unknown" and removes the transfer and latency terms
rather than inventing a bandwidth. The estimated distributed frame time is the
slowest tile plus a fixed composition cost; the single-GPU time is all rows on
the explicit primary device. A target policy scales transfer and synchronization
cost and sets the minimum predicted gain (3% balanced, 1% max-fps, 10%
lowest-latency, 25% low-power, 0% max-utilization).

Strategy changes require `confirm_frames` consecutive evaluations above a
`switch_margin` and a cooldown of exactly `cooldown_frames` evaluations after
each switch. This prevents measurement noise from flapping the plan. The model
is deterministic and explainable; it does not use machine learning, does not
measure GPU work itself, and is not yet wired into the benchmark planner or
runtime. Consequences: the CLI can evaluate measured calibration and produce a
decision trace, but live frame timings, deadlines, VRAM/queue/power inputs and
benchmark/runtime integration remain follow-ups
(`docs/SCHEDULER_COST_MODEL.md`).

## ADR-051 - Captured-frame AFR uses a conservative temporal guard
Status: accepted as an experimental probe

T-123 captures a bounded sequence of real Present backbuffers and replays them
as an AFR sequence. The temporal guard is intentionally simple: for each
consecutive pair it measures the changed-pixel fraction and maximum channel
delta. A sequence outside the configured threshold (defaults 25% and 192) is
treated as temporally incompatible and uses the primary GPU for every frame.
`--captured-afr-force-fallback` and a lowered threshold provide archived
fallback controls.

Each frame is executed through a GPU upload/copy/readback round-trip on its
assigned GPU before presentation. This validates device execution and transport
of the captured frame, but it is not a shader re-render of the game. The paced
loop still readback-validates every presented image.

The loader requires contiguous frame indices from zero, `frame_NNNN.bin` names
matching the index and nonzero manifest checksums that match the stored bytes;
malformed lines and partial loads are rejected. The capture truncates the
manifest at the start of a new sequence. A single frame, an incompatible
sequence or a secondary round-trip failure selects the primary-only path; the
forced GPU fallback control exercises the per-frame substitution path and
refuses runs without two GPUs and two compatible frames. GPUs are sorted
deterministically so the primary is stable.

Consequences: the probe covers real consecutive frames, frame order, pacing,
assigned/effective GPU reporting and primary-only fallback. It does not detect
TAA/motion vectors or temporal history semantics, does not capture live game
state, and is host-staged rather than zero-copy. It is not live in-game AFR;
those remain T-015 follow-ups.

## ADR-050 - AFR probe uses precomputed frames and primary-reference validation
Status: accepted as an experimental probe

The first AFR mode does not attempt live game frame alternation. A small set of
unique frames is rendered before presentation, alternating across the selected
GPUs with a frame-specific seed. Every frame assigned to a secondary GPU is
rendered again with the same seed on the primary GPU and compared
byte-for-byte. A mismatch or render failure substitutes the primary frame and is
counted as a fallback; a single usable GPU is an explicit single-GPU fallback.

`PresentLoop` accepts the precomputed sequence and presents it through the
primary GPU's swapchain with frame pacing and per-frame readback validation.
Consequences: the probe validates alternating-GPU execution, primary-reference
equivalence, fallback behavior, frame ordering, pacing and presented-image
correctness. `--afr-force-fallback` corrupts one pixel of each secondary frame so the
mismatch/fallback path is exercised and archived, not merely code-inspected.
The assignment is `frame % gpu_count`; N GPUs are accepted, but only two-GPU
pairs are validated. It is not live AFR: frames are precomputed, cross-GPU
output is host-staged, and there is no temporal-effect detection, concurrent
submission, zero-copy interop or in-game integration. Those remain T-015
follow-ups.

## ADR-049 - MRT is validated with a synthetic 2/3/4-target probe first
Status: accepted as an experimental diagnostic

The proxy previously captured only RTV slot 0. T-121 adds slot-aware capture:
`rtv_count`, per-slot format/extent/sample/probe data, slot-1 blend state and
the `VULTRA_DRAW_FULL_MRT` filter. Slot 0 keeps the existing filenames and
fields so the single-RTV paths load unchanged.

The replay target is a controlled probe, not a game G-buffer. The D3D11 test
app binds two to four 640x360 RGBA8 targets and writes pure red to target0,
blue to target1, green to target2 and white to target3. Pure 0/1 constants
avoid cross-vendor UNORM rounding; an earlier 0.25/0.5/0.75 gradient differed
by one on the AMD iGPU. The Vulkan replay binds N attachments in one render
pass, compares each target independently and gates on every target matching
and changing.

The capture filter requires the requested 2/3/4 bound-target count so a
different draw cannot be silently truncated; a mismatched count is not
captured. Slot-1 blend state mirrors slot 0 when `IndependentBlendEnable` is
false, matching D3D11. Consequences: the synthetic probe validates slot-aware
capture, per-slot metadata, N-attachment rendering and independent comparison
for 2, 3 and 4 targets. It does not cover real G-buffer shaders, depth, MSAA,
per-slot blending, encoded outputs or variable attachment formats; those remain
T-094/T-121 follow-ups. The fixed VS/PS pairs are pinned by hash, so the path
cannot silently claim another shader's draw.

## ADR-053 - DXBC translation uses a checked external backend
Status: accepted as an experimental integration point

`vultra_dxbc_spirv` invokes an external `vkd3d-compiler`,
`dxbc_compiler`/`dxbc-spirv` process. The backend is selected from
`VULTRA_DXBC_SPIRV_BACKEND` or PATH; a configured path that is missing fails
closed rather than silently searching. Built-in defaults use the upstream
syntax: `vkd3d-compiler -b spirv-binary -o <output> <input>` and
`dxbc_compiler <input> --spv <output>`.
Arguments are passed as separate process arguments with `{input}`, `{output}`
and `{profile}` placeholders, so file paths with spaces are not re-parsed by a
shell. The process has a 30-second timeout, and the returned file is rejected
unless it has a plausible SPIR-V header (magic, word alignment, nonzero
version/bound, zero schema).

Consequences: the project has a general translation interface and an honest
`unsupported-backend` result when no compiler is installed, without vendoring a
compiler. The wrapper does not translate shader code itself; semantic
validation, real-game DXBC, pipeline creation and caching remain open (K-060).
Vendoring `vkd3d-shader`/`dxbc-spirv` or requiring an installed backend is a
future dependency decision.

## ADR-054 - Live helper lifetime and module loading are explicit
Status: accepted as an experimental safety boundary

`VULTRA_LIVE_RENDERER` must be an absolute path whose filename is
`vultra_live_render.dll`. This is a filename allowlist, not an Authenticode or
publisher check; enabling the path is a developer opt-in and remains a trusted
local configuration input. An overlong value fails closed instead of falling
back to the executable-directory default. The proxy loads the helper once and
retains it for the process lifetime. It does not call `FreeLibrary` because the helper may own
Vulkan loader/device state and callbacks after the first render, and because a
later draw may still call the exported function pointers. Initialization failure
is sticky for the same lifetime reason. The `ready` flag is set only after the
ABI/export checks pass, so a rejected helper is never invoked through a
partially resolved function table. The out-of-game harness owns its module
and may unload it after all calls complete.

Consequences: a wrongly named helper or a failed initialization falls back to
the real draw rather than retrying. Signature enforcement and a broader addon
allowlist remain future work. Shared Vulkan replay code centralizes resource
cleanup and calls it on every failure after allocation; the harness records
`helper_duration_ms` so the synchronous in-process cost is evidence rather than
an unmeasured claim.

## ADR-055 - Keyed-mutex sharing and D3D11 debug are explicit opt-ins
Status: accepted as an experimental diagnostic boundary

`VK_KHR_win32_keyed_mutex` is enabled only when `Device::Create` receives
`enable_keyed_mutex = true`; external-memory devices do not inherit it. The
D3D11/Vulkan shared-texture probe and the live shared replay opt in because
their protocol uses the keyed mutex. Bridge transfers and unrelated
external-memory devices do not. This prevents a driver that exposes the
extension from changing every external-memory device's enabled-extension set.

The probe requests `D3D11_CREATE_DEVICE_DEBUG` only when the caller's Vulkan
instance has validation enabled. If debug-device creation fails (for example,
the layer is unavailable), it retries without the flag and records
requested/enabled/error; a diagnostic run must not fail solely because the
optional D3D11 SDK layer is missing. Before the Vulkan
clear, the probe poisons the shared allocation with a magenta D3D11 clear, waits
for completion and verifies the magenta bytes through a D3D11 staging readback.
Because the first Vulkan transition uses `UNDEFINED`, this is a pre-Vulkan
control rather than a guarantee that discarded contents survive. The image
remains in `TRANSFER_DST_OPTIMAL`; D3D11 has no Vulkan layout state and the
submit plus device idle makes the clear visible for the external handoff.

## ADR-057 - Compute uses a distinct queue family when timestamps are valid
Status: accepted as an experimental device capability

`vk::Device` always creates the graphics queue and command pool used by render,
presentation and transfer probes. If `GpuInfo.compute_family` is distinct from
the graphics family and that family reports timestamp-valid bits, the device also
creates a second queue and command pool. The compute benchmark allocates its
command buffer from the compute pool, submits to the compute queue, and converts
timestamps with the compute family's valid-bit count. If the distinct family
cannot provide timestamps, compute falls back to the graphics queue; the device
is usable only if the graphics family advertises compute in that case.

Consequences: split-family devices no longer need compute on the graphics family,
and the selector prefers a dedicated compute-only timestamp-valid family. On this
machine NVIDIA uses compute family 2 and the AMD iGPU family 1; a
validation-enabled quick compute run validates the split path. The timestamp-less
split fallback remains code-inspected. Cross-family resource ownership is not
introduced because compute buffers remain exclusively used on the compute queue.

## ADR-048 - Static stencil captures validate state with seeded bands
Status: accepted as an experimental diagnostic

The Lethal Company stencil-only fullscreen draw has a non-trivial stencil state
(read/write mask `0x12`, reference 16, EQUAL, pass ZERO, fail/zfail KEEP) but the
captured stencil-before and stencil-after planes are both all zero. Replaying
the captured contents can only prove that an all-zero buffer stays all zero, and
a forced-NEVER control would also leave it unchanged, so the exact path rejects
this capture.

The replay therefore has an explicit seeded mode. It runs the captured state and
a synthetic fullscreen triangle at the captured full-target viewport against
deterministic 16/17/1 bands and compares the result with an analytically
derived expectation (0/1/1), then runs the same pass with a NEVER comparison
that must preserve the seed. The captured contents are still replayed and
compared; an altered `stencil_after.bin` fails. The loader also pins the
1920x1200 target, triangle-list topology, no scissor, the full-target viewport,
the captured Lethal Company VS/PS hashes, read/write mask
`0x12`/reference 16, writable stencil, the full sample mask and an
`rtv_probe.txt` reporting `no_render_target`, so a mutated capture cannot
inherit the claim.
Consequences: the mode validates the state translation (read mask, compare,
ZERO pass, write mask and fullscreen coverage) without claiming a game-authored
stencil change. It is opt-in, the JSON records the captured masks, reference,
ops, topology, scissor flag and viewport in addition to `stencil_seeded` and
`stencil_capture_changed`, and the gate requires both the captured comparison
and the seeded control. T-119 adds a
synthetic nonzero-stencil readback probe that verifies the proxy's copy/staging
helper observes 0x5A/0xA5 on hardware, 0x3C on WARP and 0x7E at 640x360; a
game-authored partial stencil write is still unobserved. The replay still
supports one captured draw/state pair, not a general stencil translator.

## ADR-045 - GPU-side checksum reduction replaces the full-frame readback
Status: experimental (T-105); shared path, one draw

The shared live helper ABI 3 renders the captured draw into its internal color
image, copies the image into a device-local buffer, dispatches
`image_checksum.comp` (four independent 32-bit sums over per-pixel hashes), and
reads back only 16 bytes. The proxy computes the same reduction over
`rtv_after.bin` with `ComputeGpuChecksum()` and compares it before the keyed
`CopyResource`. This removes the full-frame `vkCmdCopyImageToBuffer` + host
readback from the shared path. Consequences: the GPU checksum matched the CPU
reference exactly (`253801eb...`) and the magenta control reached Present; a
mismatch falls back to the CPU live path and then the real draw. A 16-byte host
readback still exists, so this is "no full-frame readback", not literal
zero-readback; T-107 tracks removing it. The helper still uploads captured
VB/IB/UBOs/texture/RTV-before through host-visible buffers. The compute shader
and CPU reference must remain bit-identical; the unit test covers CPU
determinism and the live evidence covers GPU/CPU agreement on the RTX 5060.

## ADR-044 - Live shared-texture upload uses a checksum gate
Status: experimental (T-103); partially superseded by ADR-045 (GPU checksum)

The live helper ABI 2 accepts a caller-owned D3D11 NT shared handle and the
game's adapter LUID. The proxy creates a keyed-mutex shared texture matching the
game RTV, passes the handle, and the helper imports it as `D3D11_TEXTURE`,
selects the Vulkan GPU by LUID, renders the captured draw, copies its internal
color image into the imported image, and returns the FNV-1a checksum of the
rendered pixels. On a checksum pass the proxy acquires the keyed mutex, copies
the shared texture to the game RTV with `CopyResource`, waits for the copy with a
D3D11 event query, and skips the draw. On a mismatch or any failure it may fall
back to a successful CPU live upload; the real draw runs only if the shared and
CPU paths both fail. A copy that is issued but cannot be confirmed is an
explicit safe skip (`replace-shared-unverified`) rather than a fallback over a
possibly modified target. This removes the full-frame
CPU **upload** and the staging texture from the live path while preserving the
byte-exact gate. Consequences: ABI 2 still performs a full-frame readback to
compute the checksum; ABI 3 replaces it with the GPU reduction in ADR-045. The
path is same-adapter/same-driver, one
1920x1080 RGBA8 draw, and requires `VK_KHR_external_memory_win32` and
`VK_KHR_win32_keyed_mutex`. Normal and magenta-control runs reached Present; the
control changed samples from (35,31,32) to (35,0,32) with 2,074,042 channel
bytes differing (max 32).

## ADR-043 - First shared D3D11/Vulkan texture path is same-adapter only
Status: experimental probe (T-101); used by the T-103 shared live upload

A D3D11 Texture2D is created with an NT shared handle
(`D3D11_RESOURCE_MISC_SHARED_NTHANDLE`) and, when the driver exposes it, a keyed
mutex. Vulkan imports the same allocation with
`VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT`, a dedicated allocation and
`vkGetMemoryWin32HandlePropertiesKHR`; `VK_KHR_win32_keyed_mutex` serializes
Vulkan access against the D3D11 keyed mutex. The probe clears the imported image
on Vulkan and reads the same allocation back through D3D11 staging. Rationale:
this removes the CPU readback/staging round-trip from the eventual live
replacement while proving the handle, format, memory-type and synchronization
path independently. Consequences: the probe validates byte-exactly on the
RTX 5060, RTX 3050 and AMD Radeon iGPU. It is same-adapter and same-driver
interop, not cross-GPU sharing and not a presentation path. The live renderer
still uses CPU readback until the helper ABI and RTV copy path are integrated
and reviewed (T-103).

## ADR-042 - Live in-process Vulkan rendering uses a helper DLL and readback
Status: experimental (T-098); one draw, review T-100 pending

The proxy loads `vultra_live_render.dll` into the game process when
`VULTRA_LIVE_RENDER=1`. The helper creates its own Vulkan instance/device, reads
the captured **snapshot** (not the game's current bound state), renders the draw
live with the same hand-written SPIR-V as the offline replay, and returns the
pixels through a caller-owned buffer. The proxy compares the live checksum with
the captured `rtv_after.bin` before uploading; a mismatch, load failure or
render failure logs `live-render-status=fallback` and runs the real draw instead
of skipping. `VULTRA_LIVE_RENDER_CONTROL=1` bypasses the gate only for the
explicit magenta-texture diagnostic. On success the proxy uploads the pixels via
a D3D11 staging texture and skips the draw. The normal live checksum exactly
matches the offline Vulkan checksum; the magenta-texture control matches the
offline modified render and changes the Present samples. This avoids
cross-API texture sharing and CRT coupling (the proxy and helper both use the
static CRT; only a byte buffer crosses). Consequences: it is CPU-readback,
snapshot-based, one-draw, blocking on the render thread and not a frame-loop
architecture. Shared D3D11/Vulkan texture or external-memory zero-readback
interop remains T-101; live D3D11 state capture, depth/MSAA/BC/mips, MRT,
instancing, indirect draws and general game compatibility remain out of scope.

## ADR-041 - First in-process draw replacement uses precomputed Vulkan RTV output
Status: experimental (T-092); accepted one-draw scoped result after T-097 review; T-099 completed hardening (loader/signature/scissor, raw sidecar, object hashes, sync/async preload); residual malformed-key parsing and code-inspected fallback

The proxy reads the offline replay's `rtv_after.bin`, uploads it to the
currently bound D3D11 render target through a CPU-write staging texture and
`CopyResource`, and skips the matching immediate-context `DrawIndexed`. A
reference run without replacement and replacement runs both captured the first
Present-call backbuffer. The normal comparison is **non-diagnostic**: the game's
own draw produces the same uniform `(35,31,32)` fade, and differences are
confined to a post-draw spinner. Diagnostic evidence is the magenta
wrong-output control (6,220,800 channel bytes differ, max delta 223) and a
distinct-image probe that changed `rtv_after.bin` to a cyan top/magenta bottom
pattern; a normal replacement logged `replace-upload`/`replace-skip` and the
Present sampled those colors at all four corners, with 99.55% of pixels matching
and 9,373 spinner pixels. The proxy verifies index count/start/base vertex,
captured VS/PS hashes, a full-target viewport and a single Texture2D
mip-0/slice-0 1-mip/1-array RTV before uploading, and falls back to the real
draw on failure. This is in-process substitution of Vulkan-produced pixels, not
live Vulkan rendering inside the game, not D3D11 state translation and not a
general replacement path. It is limited to the single-sample RGBA8 full-target
draw already captured. Depth/MSAA/multi-target draws, shared-texture interop,
live in-process Vulkan submission and a presented Vultra frame remain future
work.

## ADR-047 - More than four constant buffers are captured as explicit slots

Status: experimental (T-117); one six-VS-CB draw

The full-draw capture now records VS and PS constant-buffer slots 0-7 (up from
0-3) and can select draws by minimum VS/PS CB count or exact shader hash. The
ATLYSS character-preview replay uploads and binds all six VS CBs (CB0 UV, CB1
fog scale, CB2 SH ambient, CB3 world, CB4 view-projection, CB5 fog density) and
three PS CBs; a control that zeroes CB5 changes the captured RTV, proving the
sixth buffer is consumed rather than merely bound. D16 depth is supported as a
tight 2-byte plane, and a D3D stride-0 per-vertex color stream is expanded to
one RGBA value per vertex for Vulkan. Culling exposed a coordinate-system
detail: with the negative-height viewport used to match D3D's screen Y, a
D3D clockwise front face maps to Vulkan `VK_FRONT_FACE_COUNTER_CLOCKWISE`. The
capture now records `FrontCounterClockwise`, depth-bias values and
`ScissorEnable`; the preview loader rejects non-default values when those fields
are present. The archived T-117 capture predates them and used D3D defaults.
Consequences: the exactness on RTX 5060/3050 is evidence for this one draw and
shader pair; the AMD iGPU differs by 8 pixels/max 1. Additional PS CBs beyond
three, non-trivial stencil, MRT, instancing and indirect draws remain open
(T-094).

## ADR-046 - Multi-SRV and stencil state are captured explicitly, replay stays per-shader

Status: experimental (T-116); one additional-SRV draw

The full-draw capture records every capturable PS SRV slot 0-3 in
`texture_slots.txt` and the stencil comparison/mask/op state in `manifest.txt`.
The replay consumes the metadata rather than inferring it from the shader: it
rejects missing/truncated slots, unsafe file names, metadata that disagrees with
the manifest, and unsupported state. A8_UNORM is mapped to Vulkan R8_UNORM and
the hand translation reads the single channel as alpha; this is correct for the
captured draw but is not a general A8 semantic mapping. D32_FLOAT_S8X24 is
repacked from 8-byte texels to a tight 4-byte depth plane; the stencil/padding
bytes are not consumed as depth. The stencil buffer contents are not captured,
so exact replay is only claimed when the captured stencil state does not
discriminate (the current draw is ALWAYS/KEEP). Capture
filters (stencil/SRV/hash/match-skip/trigger) are read-only research selectors;
they do not modify game state. The atlas shaders are one hand translation of one
shader pair, not a two-texture translator; t1 is solid white, so its content is
exercised by the zeroed-t1 control rather than by varied texel data. Consequences: the observed exactness
on RTX 5060, RTX 3050 and the AMD iGPU is evidence for this state/resource
combination, not a cross-vendor or general translation claim. Non-trivial
stencil comparisons, additional constant buffers, MRT, instancing and indirect
draws remain open (T-094).

## ADR-040 - Real-game draw replay is offline first
Status: experimental (T-091); one accepted draw

The proxy can capture one full immediate-context draw when
`VULTRA_DRAW_FULL_DIR` and `VULTRA_DRAW_FULL_INDEX` are set: VB/IB contents,
input-layout descriptors, VS constant buffers 0-2, SRV0 texture/sampler,
blend/raster state and the render target before and after the draw. The replay
runs in a separate `vultra_bench` process, starts from the captured RTV-before,
uses hand-written GLSL/SPIR-V translations of the captured Unity VS/PS, and
compares byte-for-byte with the captured RTV-after. This keeps the first
correctness proof free of cross-API sharing, writeback and in-process Vulkan
lifetime problems. Consequences: the accepted 20 Minutes Till Dawn menu draw
matches exactly with a magenta-PS negative control; the game still executes the
draw normally. Depth/MSAA/BC/mip/multi-target/instanced/indirect draws and
in-process replacement are not covered (T-092, T-094). The capture requires
re-patching draw vtable entries because the runtime/overlay restores them.

## ADR-039 - Draw interception starts on immediate contexts
Status: experimental (T-090); metadata log; full capture added by T-091

The staged `d3d11.dll` proxy optionally patches
`Draw`/`DrawIndexed`/`DrawInstanced`/`DrawIndexedInstanced` plus the indirect
and auto draw entry points when `VULTRA_DRAW_CAPTURE` is set. It logs the bound
VS/PS hashes, input layout, vertex/index buffer pointers, stride, format,
topology and viewport. The D3D11 runtime (or an overlay) restores the draw
vtable slots after installation, so the proxy re-patches them from
`VSSetShader`/`IASetVertexBuffers`/`OMSetRenderTargets` and chains to the
restored entry. Before this, 20 Minutes Till Dawn produced zero draw logs; after
it, its menu produced 1,000 immediate-context draws. Only immediate contexts are
instrumented. Deferred-context and device `CreateDeferredContext*` hooks were
removed after review H1 because global original-function pointers are unsafe
across different context vtables; the deferred staging code is an uninstalled
prototype for T-095. The metadata hook alone does not capture contents or
replay; T-091 adds an explicit full-capture mode. The log contains
process-local pointers and is opt-in/diagnostic. It is not game compatibility or
a translated draw by itself.

## ADR-038 - Real-game shaders are manually translated and validated
Status: experimental; T-087 accepted the PS prototype; T-089 accepted the
VS+PS pair, no Critical/High/Medium findings

`--translation-game-shader [--game-vs-dxbc <path>] --game-ps-dxbc <path>` loads
captured game DXBC shaders into the D3D11 reference app. With a VS supplied it
uses POSITION/COLOR vertices, identity CB0/CB1 matrices, and the captured
vertex/pixel shaders unchanged. Vulkan renders the same triangle with
`game_matrix.vert` and `game_passthrough.frag`, a 400-byte identity matrix UBO
and the same vertices. The archived pair is 20 Minutes Till Dawn
`shader_2_vs.dxbc` (636 bytes, `0x9a2a922d7dd90590`) + `shader_3_ps.dxbc` (244
bytes, `0x391092b7a0b9817f`); the output is exact (`max_delta=0`). A
halved-triangle VS control changes the reference (`0xd6bc8e2e1de61525`,
`max_delta=76`), proving the supplied VS is used. Consequences: this is the
first game-authored VS/PS pair translated and executed through Vultra, but the
draw, matrices and resources are harness-controlled. It is not a DXBC
decompiler, does not translate input layouts/resources/pipeline state, does not
replace a game draw in-process, and does not render a game frame. The captured
DXBC is supplied externally and is not embedded or redistributed; the checked-in
GLSL is a generic equivalent for this pair.

## ADR-037 - Translated frame presentation is opt-in and readback-validated
Status: experimental; accepted after T-082, no Critical/High/Medium findings

`--translation-render-present` extends the T-077 chain: after the translated
Vulkan frame matches the D3D11 reference exactly, it is packed into the
presenter's RGBA-in-memory convention, uploaded, swizzled to the BGRA swapchain,
presented in a window titled "Vultra translated frame" and read back. Success
requires `presented` and `present_readback_match`; `present_readback_supported`
and the presenter validation flags are reported. When the swapchain is
`B8G8R8A8_UNORM`, the readback checksum equals the D3D11 reference checksum
because both cover BGRA bytes of the same scene; this is reported by
`present_reference_checksum_match` and is not assumed for other formats.
Consequences: this is the first translated frame Vultra presents through its
own Vulkan presenter, but it is still the standalone app's one synthetic scene.
The presenter creates a visible Win32 window. `--translation-shader` opens no
presenter window, but the standalone app it captures still shows its own
window; it is not fully headless. This is not a game presentation loop, not
distributed and not an in-process replacement of the D3D11 draw.

## ADR-036 - Real-game DXBC is captured at Create*Shader
Status: experimental; accepted after T-081, no Critical/High/Medium findings

The staged `d3d11.dll` proxy wraps the base `ID3D11Device` returned by
`D3D11CreateDevice`, `D3D11CreateDeviceAndSwapChain` and
`D3D11On12CreateDevice`. When `VULTRA_DXBC_CAPTURE_DIR` is set, successful
`CreateVertexShader`/`CreatePixelShader`/... calls write their bytecode and a
manifest to that directory, then forward unchanged. Consequences: this yields
a real game's D3D11 shader inventory without decompilation or translation; the
manifest counts creation calls, so duplicates appear. R.E.P.O. produced 110
calls / 77 distinct blobs / 164108 call-summed / 135496 unique bytes, and eight
games across Unity, GameMaker and Source 2 produced complete inventories. The
harness validates every manifest entry against the file size and recomputed
hash, reports `shader_inventory_complete`, and treats shader extraction as
successful even when `frame_capture_ok=false` (static loading screen or no
wrapped presentation). `shader_inventory_complete` means every captured entry
was validated; `capture_end_reason` records the frame threshold/timeout/process
exit, so the inventory is not claimed to be every shader the game can create.
Capture write failures and the 4096-call cap are reported as incomplete. The wrapper implements only the base interface: a game
that queries `ID3D11Device1`+ and uses that pointer bypasses capture, as do
`IDXGISwapChain::GetDevice` and the real immediate context's `GetDevice`.
D3D12/OpenGL games produce no DXBC. The proxy remains app-local, opt-in and
removable; no shader is installed, replaced or executed on Vulkan. A post-run
sweep terminates same-directory processes created by the run so a
Steam/launcher relaunch cannot outlive the harness.

## ADR-035 - Translated SPIR-V render is compared to the D3D11 reference
Status: experimental; accepted after T-078, no Critical/High/Medium findings

The proxy captures the first D3D11 frame as raw BGRA pixels in addition to the
per-frame checksum. The shader probe compiles the captured HLSL to SPIR-V and
renders the same fullscreen triangle/color scene on Vulkan; the Vulkan RGBA
readback is converted channel-wise and compared to the D3D11 BGRA reference.
Consequences: this is an offscreen translated-render validation probe whose
pass/fail criterion uses actual D3D11 output rather than a hardcoded color;
the scene itself is still a hardcoded fullscreen triangle/constant color. It is
one-scene only; the D3D11 draw is not replaced in-process, no game shader is
translated, and no distributed translated path exists. Presentation of this
one frame is a separate opt-in mode (ADR-037). It is not the general translated
render path described as future work in ADR-034.

## ADR-034 - Shader extraction uses the D3DCompile boundary
Status: experimental; accepted after T-076, no Critical/High/Medium findings

A staged `d3dcompiler_47.dll` proxy captures the HLSL source and DXBC blob at
the `D3DCompile` call, then forwards to System32. The shader probe compiles the
captured HLSL to SPIR-V with `dxc`, validates it with required `spirv-val`
(Vulkan 1.0 target), creates a Vulkan graphics pipeline (with optional
validation layers) and renders offscreen for a pixel comparison against the raw
D3D11 reference frame from the standalone app. Consequences: this proves shader
capture and HLSL→SPIR-V compilation without a game or a general translated
render path.
It is not shader decompilation or semantic translation: the probe uses the
captured HLSL source, handles one VS/PS pair, and does not intercept a game's
shader manager. The D3DCompiler proxy exports only `D3DCompile` and is staged
app-locally, never installed system-wide.

## ADR-033 - Real-game capture is structural and temporary
Status: experimental (T-073); review pending (T-074)

`--translation-game-capture` stages `vultra_d3d11_proxy.dll` as `d3d11.dll`
and `vultra_dxgi_proxy.dll` as `dxgi.dll` in the game directory, launches the
game with caller-supplied arguments, waits for the proxy capture file to reach
a frame threshold, terminates the game, removes the proxies and validates the
capture. Validation is structural: at least ten frames, consistent
extent/format, at least two distinct checksums, no capture errors and clean
cleanup. It is not a reference-image comparison and does not establish game
compatibility. The game binary is unmodified; the only added files are the
proxies, which are removed after the run. No DRM or anti-cheat bypass is
attempted; games that refuse to launch under these conditions are out of
scope. R.E.P.O. was captured at 1280x720 with 39 distinct frames using
`-force-d3d11`. The child runs in a kill-on-close Job Object, is
force-terminated after capture (unsaved progress can be lost), and stale
proxies from an interrupted run are removed on the next run only when they
byte-match the current proxy binaries.

## ADR-032 - Standalone app capture validates proxy interception
Status: experimental; accepted after T-072, no Critical/High/Medium findings

A separate executable, `vultra_d3d11_app.exe`, uses standard D3D11/DXGI/Win32
APIs, loads `d3dcompiler_47.dll` by name for capture, and contains no Vultra
code. The harness copies it into two
temporary directories: one containing only the app and one containing the app
plus the staged proxies named `d3d11.dll`/`dxgi.dll`. Both copies run; the proxy
copy writes one line per `Present1` with the current backbuffer checksum to the
path in `VULTRA_PROXY_CAPTURE`. The harness requires five 256x256 BGRA frames
with checksum `0x3e909f32e8ba2325`, matching dimensions/format and clean exit
codes. Consequences: this validates the staged proxies against a separate
process rather than the in-process probe, without modifying the app. The
capture path is probe-only, performs per-Present1 file I/O and staging readback,
and is not a performance measurement. The app is synthetic; no game process is
involved.

## ADR-031 - Staged DXGI proxy wraps factory-created swapchains
Status: experimental; accepted after T-070, no Critical/High findings

A second staged proxy is loaded as `dxgi.dll` from a temporary directory. It
forwards `CreateDXGIFactory`, `CreateDXGIFactory1` and `CreateDXGIFactory2` to
System32 and wraps the returned `IDXGIFactory`/1/2. `CreateSwapChain`,
`CreateSwapChainForHwnd`, `CreateSwapChainForCoreWindow` and
`CreateSwapChainForComposition` return wrapped swapchains, so `Present`,
`Present1` and `ResizeBuffers` are counted by the DXGI proxy's own counters.
Consequences: this proves factory-path interception without replacing the
system DLL. `IDXGIFactory3`+ are forwarded to the real object and bypass the
wrapper; the proxy exports only the factory/debug entry points and is not a
drop-in `dxgi.dll`. The probe creates the D3D11 device before loading the proxy,
uses `CreateSwapChainForHwnd`, presents five frames across one resize and
validates first/resized frames by readback; no game is involved.

## ADR-030 - IDXGISwapChain1 wrapper counts Present1 separately
Status: experimental; accepted after T-068, no Critical/High/Medium findings

The swapchain wrapper implements `IDXGISwapChain1` in addition to
`IDXGISwapChain`. `Present1` is forwarded to the real `Present1` and counted in
separate `present1_*` fields, including `S_OK`/occluded/failed, flags, dirty
rect count and scroll-rect presence. `QueryInterface(IID_IDXGISwapChain1)` now
returns the wrapper, so the probe reaches the counted path. Consequences:
`Present` and `Present1` can be measured independently; `IDXGISwapChain2`/3/4
still forward to the real object and bypass the counters, and `dxgi.dll`
factory swapchains remain outside the wrapper. The dedicated
`--translation-present1` probe presents five frames across one resize and
validates first/resized frames by readback; no game is involved.

## ADR-029 - Swapchain interception wraps the D3D11-created IDXGISwapChain
Status: experimental; accepted after T-066, no Critical/High/Medium findings

The staged proxy wraps the `IDXGISwapChain` returned by
`D3D11CreateDeviceAndSwapChain` in a thin COM object implementing
`IDXGISwapChain` and `IDXGISwapChain1`. Every method is forwarded unchanged;
`Present`, `Present1` and `ResizeBuffers` additionally update atomic counters,
and a fixed-layout struct exposes them to the probes. Consequences: this proves
swapchain and Present1 interception at the D3D11 entry point without hooking
`dxgi.dll` or installing anything. It is deliberately partial and probe-only:
`QueryInterface` forwards newer interfaces (`IDXGISwapChain2`/3/4) to the real
object, so all calls through them bypass the counters and have a different COM
identity; swapchains created through `dxgi.dll` factories bypass the wrapper.
The proxy must remain loaded while a wrapper exists, and the stats getter
requires a caller-provided size because the counters are independent relaxed
atomics, not a coherent snapshot. The probes present five frames across one
window/swapchain resize and validate first/resized frames by readback; no game
is involved.

## ADR-028 - Shader-driven D3D11 sample is a pass-through correctness probe
Status: experimental; accepted after T-064, no Critical/High/Medium findings

The next translation step compiles a small HLSL vertex/pixel program at runtime
with the system `D3DCompile`, creates a D3D11 pipeline, draws a fullscreen
triangle into a 256x256 swapchain, reads the backbuffer back through a staging
texture and presents one frame. The identical sample runs through System32
`d3d11.dll` and through the staged `vultra_d3d11_proxy.dll`, and both paths must
produce the same checksum and pass the same channel-wise comparison.
Consequences: this validates that the proxy forwards creation to a real device
on which shader compilation, a render pipeline, draw, readback and present all
work, and provides the pipeline scaffolding for later command interception. The
proxy itself still exports only creation entry points; draw and present run on
the real COM objects. It is still pass-through: HLSL is compiled by D3DCompile,
no game shader is translated and no game swapchain is intercepted; the separate
T-065 probe wraps only the D3D11-created swapchain. No game process is involved.
The probe is opt-in, requires an interactive desktop and briefly shows a window.

## ADR-058 - Deferred-context hooks resolve originals by live vtable
Status: experimental, accepted after independent review; synthetic end-to-end
validation (T-095)

The D3D11 capture path keeps one original-function table per patched vtable.
A hook resolves its table from the calling context's live vtable instead of a
single process-wide global or a context-address map, so an immediate and a
deferred context cannot consume each other's draw, state-binding,
`ExecuteCommandList` or `FinishCommandList` pointers. The proxy installs the
immediate context hooks after device creation and `VultraDevice` installs the
same table on each deferred context.

Deferred capture records staging copies into the game's command list for
vertex buffer 0, the index buffer, VS/PS constant buffers 0-7, the PS texture
and the RTV before/after images. `FinishCommandList` attaches the returned list
without publishing a manifest. After `ExecuteCommandList` forwards, the hook
completes the capture only if the executed list is the attached one, maps the
staging resources and then writes `manifest.txt` and `deferred_status.txt`.

Rationale: vtable layout is the stable unit for original-pointer ownership, and
mapping a deferred context before its command list has executed is illegal or
observes stale data. Consequences: the synthetic probe proves decoy-list
rejection, full blend/CB capture and correct pixels; the path remains limited to
one capture slot, vertex-buffer slot 0, non-instanced deferred draws and
non-depth replay, with no real-game evidence. See `docs/DEFERRED_CAPTURE.md` and
K-062.

## ADR-059 - DXBC translation uses an optional external backend, primary vkd3d-compiler
Status: accepted for implementation planning; no backend is bundled or installed

Vultra standardizes on the existing checked external-process DXBC-to-SPIR-V
boundary. The primary reference backend is `vkd3d-compiler` from vkd3d-shader,
invoked as `-b spirv-binary -o <output> <input>`; `dxbc-spirv` / `dxbc_compiler`
remain supported secondary CLI backends through the same wrapper. Backends are
resolved from `VULTRA_DXBC_SPIRV_BACKEND` or PATH, run with a timeout and output
size/magic/version validation, and never linked into the launcher or game
process.

Rationale: vkd3d-shader has broad DXBC coverage, but is LGPL-2.1 and would
create distribution and crash-isolation obligations if vendored or linked.
The documented wrapper already validates external output and has negative tests;
process isolation matches the addon-host boundary. ADR-009 (no bundled
third-party binaries) remains in force. Consequences: real-game shader
translation remains unavailable until an operator installs an approved backend
binary; vkd3d must be treated as a separate executable, not copied into this
repository or packaged without a licensing/distribution review. A future
translator host may add IPC/caching, but not in-process loading. See
`docs/DXBC_BACKEND.md` and T-129.

Update (2026-12-09, T-130/T-131): the MIT secondary backend
`doitsujin/dxbc-spirv` was built from source outside the repository and
exercised through the wrapper on the real captured 20MTD VS/PS pair; both
modules pass `spirv-val`. T-131 adds an opt-in Vulkan 1.3 instance/device with
`bufferDeviceAddress`/`vulkanMemoryModel`, binds cb0/cb1 separately and replays
the backend output against the D3D11 reference with `max_delta=0` and zero
validation errors. T-132 adds `--draw-replay-external-backend` and replays the
captured full 20MTD draw (1920x1080, RTV changed) with the same exact pixel
match and zero validation errors after remapping the PS sampler/image
descriptors to set 1. NVIDIA lacks `DenormFlushToZero`, so the 32-bit mode is
stripped and reported; this is a compatibility path, not exact float-control
semantics. This does not change the primary-backend decision or the
no-bundling rule. `vkd3d-compiler` remains uninstalled and unexercised.

## ADR-060 - Zero-readback T-107a uses a post-draw conditional overwrite

Status: accepted; T-107a first increment implemented experimentally as T-108,
independent review pending. The pre-draw checksum gate remains the default.

T-107 is split. **T-107a** removes the 16-byte GPU-to-CPU checksum readback
while preserving an exact real-draw fallback by changing the replacement point:
the real D3D11 draw always runs, Vulkan renders the captured draw into a shared
color texture and writes a 1-bit pass/fail flag into a shared 1x1 texture, and a
post-draw D3D11 fullscreen pass samples the flag and either overwrites the game
RTV with the shared color or discards. The flag comparison uses the expected
checksum as a push constant, so no checksum returns to the CPU. Captured
resources are still uploaded once per capture.

**T-107b** remains a separate, dependent task: live GPU resource residency and
caching to remove repeated and ultimately first-use host uploads. It requires
live capture or shared game resources (T-095/T-101 follow-on).

Rationale: option A is the only variant that removes the readback and keeps an
exact fallback. Option C (pre-draw preservation) can drop the draw on mismatch
and is rejected for the zero-readback claim. The existing pre-draw checksum gate
remains available as an experimental fallback until T-107a is implemented and
validated. A new ABI revision is required because the two-handle flag/color
contract and post-draw overwrite change the helper behavior. Do not claim
literal zero-readback until T-107a is implemented, tested, and independently
reviewed, and do not claim zero uploads until T-107b exists.

See `docs/T107_ZERO_READBACK.md`, T-107, T-108 and T-109.

## ADR-061 - Post-draw remains opt-in; promotion criteria

Status: accepted

T-108/T-107a is accepted as experimental for the one-draw (per-run) scope.
Evidence now covers the UNORM helper/harness, an sRGB-encoded helper/harness
target, and a second 20MTD `DrawIndexed` ordinal/argument match. Draw 4 has
`rtv_changed=false` and the same output SHA as draw 1; it is plumbing coverage
only, not distinct visual/state coverage. The post-draw proxy has **not** been
validated on a real sRGB target, a second game, a non-indexed or instanced
draw, another vendor, or a multi-draw capture. Lethal Company has an sRGB
target but its Unity draw uses a BC3 texture and 12-mip chain that the generic
live path does not support.

Decision: keep the pre-draw checksum gate as the default. Do not make
`VULTRA_LIVE_RENDER_POSTDRAW=1` the default until all of the following have
evidence:

1. A real sRGB proxy target (or a documented sRGB-compatible target path).
2. A second game or a second draw type with exact post-draw output.
3. At least one non-NVIDIA adapter, or a documented cross-vendor tolerance.
4. Multi-draw/multi-capture behavior and draw-ordinal transparency.
5. Independent review of the expanded scope.

The next work on the resource-residency track is T-107b (live GPU resource
residency). Its first increment (T-109/ABI 5) shares the pre-draw RTV and skips
the 8 MB `rtv_before` host upload; texture/VB/IB/CB uploads and persistent
caching remain. It does not remove GPU-to-CPU readback. Promotion of postdraw to
the default remains blocked by the ADR-061 criteria above; do not conflate
zero-readback with zero-upload. T-107a may be promoted later without changing
the helper contract.

See `docs/benchmarks/2026-12-10-t108-postdraw-flag/`, T-107, T-108 and T-109.

## ADR-062 - Frame-range capture and sequence replay are validation tooling

Context: T-136–T-144 built a capture/validate/replay pipeline around the staged
D3D11 proxies. It can replay a validated multi-draw range through the existing
per-draw Vulkan paths, apply between-draw clears, reject unhandled events, group
targets by stable resource IDs and export the final image. It is not a general
frame graph or full-frame translation.

Decision:

1. Keep the frame-range pipeline opt-in (`VULTRA_DRAW_FULL_RANGE`,
   `VULTRA_FRAME_EVENTS`, `--translation-frame-sequence`); games remain
   unmodified and proxies are staged/removed per run.
2. Treat `ValidateCapturedFrame` as capture coverage: `valid` means per-group
   chains are consistent, not that the frame has one replayable target. The
   sequence preflight separately requires one target group and every
   consecutive draw chained.
3. Fail closed on malformed events, unknown events, missing stable IDs,
   non-RGBA8/MSAA clears and copies/resolves that write the replayed resource.
   Read-only copies/resolves remain the per-draw capture's responsibility.
4. Keep the image export a deterministic file artifact (BMP), not presentation.
5. Do not describe the pipeline as general translation, full-frame replay,
   multi-GPU rendering or a production runtime. The documented limits (one
   title/adapter, supported shader paths, pointer-keyed IDs, unbounded event
   log) remain until broader evidence exists.

Consequences: the pipeline is useful for correctness/regression work and can
reject frames it cannot faithfully replay; it deliberately refuses captures
that a permissive compositor would silently mis-render. Promotion beyond
experimental requires additional titles/adapters, arbitrary shader coverage,
and a frame graph/presentation path.

See `ARCHITECTURE.md`, T-136–T-144, and `docs/benchmarks/2026-12-10-frame-*`.

Addendum (T-145): the external DXBC backend is opt-in and requires a captured shader inventory; it is an alternative per-draw translation path, not a guarantee of arbitrary shader coverage.

Addendum 2 (T-145): the external backend is opt-in and requires a captured shader inventory. It supports the textured Unity draw and generic captured draws with VS CB0-CB3, PS CB0, up to four texture slots and a single-sample D32_FLOAT_S8X24 depth attachment. Stencil must be an ALWAYS/KEEP no-op; specialized depth-background/aperture/color fixtures remain on their hand-written paths.

Addendum 3 (T-147): the live 2593-2602 range replays 10/10 draws byte-exactly through the generic external path with validation enabled. External bindings are keyed by the backend's `cbN`/`sN`/`tN` resource names rather than declaration order; missing or mismatched names, storage descriptors, partial decorations, sets above 1, duplicate registers and unsupported uniform-block layouts fail closed. The VS input signature is verified against the supported semantic locations. Draw 2593 leaves the target unchanged, but a depth-disabled control also matches, so it is not evidence of depth rejection; draw 2602 uses VS CB0-CB3, two samplers, an A8 texture, an RGBA8 texture and TEXCOORD1 and changes the target. Inverted-comparison controls prove the depth test is active: draw 2602 with LESS mismatches 1,748 pixels and draw 2598 with LESS mismatches 41,140 pixels, while disabling depth still matches because all visible fragments pass the captured GREATER_EQUAL test. The result remains one title/adapter; depth is D32S8-only, all samplers reuse slot 0, and no live between-draw clear was applied.
