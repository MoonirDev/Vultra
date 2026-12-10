# Vultra — Current Implementation Status

Last updated: 2026-12-10, after the T-109 ABI 5-9 live-depth increments, launcher GPU selection (T-134), the Aperture 4x MSAA sRGB capture/preflight plus verified one-draw sprite overwrite, H1 blit fixes, round-2 fail-closed no-rebind fixes, opt-in per-frame sprite replacement, and frame-range draw capture with chain validation (T-135/T-136).
Goal.md status matrix: `docs/GOAL_STATUS.md`.

## Summary

The repository started with only `Goal.md`. This milestone now provides a
buildable Windows Vulkan runtime and launcher that:

1. enumerates two physical GPUs through a dynamically loaded Vulkan loader,
2. runs deterministic native Vulkan compute and render benchmarks,
3. distributes each workload across both GPUs with calibrated weighted row
   tiles and independent logical devices,
4. validates the distributed output against a single-GPU reference (byte-exact
   compute, zero-pixel-mismatch render), and
5. reports single vs multi-GPU timing as JSON, with a native launcher UI.

The first milestone in `Goal.md` §26 is therefore functionally met: GPU
detection, a validated distributed workload, and comparison against single-GPU
execution all run on real hardware. The benchmark/launcher milestone completed
five review passes and is accepted as experimental. The Bridge transfer probe
had a separate initial rejection (T-036) for invalid cross-device
`OPAQUE_WIN32` usage; the corrected same-device probe received conditional
experimental acceptance (T-038) after validation-clean runs. T-037 provides a
measured host-staged baseline: source GPU readback, host copy, destination GPU
upload, exact content verification and per-component timing. T-040 adds a
shared-host-memory path: one aligned host allocation is imported into both
physical devices with `VK_EXT_external_memory_host`, the source GPU writes it
and the destination GPU reads it, with no CPU copy in the measured path. Both
are measured cross-device paths; host staging is the fallback and shared host
memory is an alternative direct shared-host path. Neither is peer-to-peer. The
host-staged path was accepted as experimental after T-041; the shared-host-memory
path was accepted as experimental after T-043. T-042 adds a D3D12
cross-adapter shared-texture feasibility probe; Microsoft documents those
resources as system-memory-backed, so it is not peer VRAM. It was accepted as
experimental after T-044. T-045 adds a CUDA peer-VRAM capability probe; CUDA
reports no peer access between the installed NVIDIA GPUs (PHB topology, no
NVLink), so no true peer-VRAM transfer is possible here. T-047 starts the
translation milestone with a read-only capability probe: it resolves D3D11,
DXGI, D3D12 and OpenGL system DLLs and their creation entry points without
hooking, injection, DLL replacement or device creation. T-048 adds an opt-in
D3D11 pass-through proxy probe: a Vultra proxy DLL is staged under the name
`d3d11.dll` in a temporary directory, loaded explicitly, and forwards device
creation to `System32\d3d11.dll`. Direct and proxied creation match, but this
validates forwarding only, not translation. T-050 extends the probe to a
windowed swapchain: it creates a 256x256 window and D3D11 swapchain, clears the
backbuffer, reads it back and presents once through both direct and proxied
paths; the readback checksums match. T-051 adds a read-only DXGI adapter probe:
it enumerates four adapters (three hardware GPUs plus the Microsoft Basic
Render Driver) with vendor/device IDs, LUIDs, VRAM and software/remote flags,
without creating a D3D device. T-052 adds an opt-in feature-level probe:
it deliberately creates a D3D11 device, a D3D12 device and an OpenGL context,
reports 11_1 hardware, D3D12 feature level 12_2 and OpenGL 4.6.0 on the RTX
5060, then releases everything. It does not render or touch a game. T-011 adds
distributed presentation: a distributed render is composed on the host, uploaded
and blitted into a Win32 Vulkan swapchain on the reference GPU, read back for an
exact comparison, and presented. The readback matched the composed frame and a
single-GPU fallback path is validated. T-060 adds a continuous paced loop:
a validated base frame is animated deterministically and presented through a
persistent Win32 Vulkan swapchain, with frame pacing, explicit/out-of-date
swapchain recreation and per-frame readback validation. The distributed path is currently **transfer-bound** on this machine
because of the RTX 3050's observed PCIe link state; measured results are
recorded without adjustment in `BENCHMARKS.md`.

## Verified evidence

| Check | Result | Evidence |
|---|---|---|
| Release build | Pass | MSVC 19.52 `/W4 /WX`, `scripts/build.ps1` |
| CI pipeline | Configuration added, not run | Hosted Windows build/test + manual-dispatch self-hosted `vultra-gpu` validation job; see `docs/CI.md`; T-020 |
| Unit tests | 154/154 pass | `vultra_tests.exe`; CTest 2/3 in this environment (unit + launcher UI smoke pass; addon-host smoke blocked by Smart App Control loading the unsigned bad-ABI addon test DLL). An earlier truncation rebuild was 150/154 because Smart App Control blocked four freshly linked proxy/live-renderer tests; the final rerun passed |
| GPU enumeration | 3 devices, 3 usable, queue/feature details serialized | `docs/benchmarks/2026-12-06-gpu-enumeration-post-review.json` |
| Device groups | Separate (`group 0 of 2`, `group 1 of 2`) | Enumeration report |
| Graphics/compute queue split | T-027: `Device::Create` creates a second queue and command pool when `compute_family` differs from graphics and has timestamps; compute benchmarks submit to the compute queue and use compute-family timestamp bits. The selector prefers a dedicated compute-only timestamp-valid family. Unit tests cover selection, split/fallback and graphics-only rejection; NVIDIA GPUs use compute family 2 and the AMD iGPU family 1. A validation-enabled quick compute run is byte-exact (`0x81c061fa84190959`, 0 mismatches); the timestamp-less split fallback remains code-inspected. 126 tests | `docs/benchmarks/2026-12-09-t027-compute-queue-quick.json`; T-027 |
| Three-GPU 4K suite (T-035) | Validation-enabled 3840x2160 compute/render exact across RTX 5060 + RTX 3050 + AMD iGPU: compute `0xcd5e7c0efa291896`, render `0x0828a6346c80eeca`, 0 mismatches; speedups 0.24x/0.44x (host-composed path). Discrete AMD/Intel untested | `docs/benchmarks/2026-12-09-t035-4k-three-gpu.{json,txt}` |
| Compute distribution, 4K | Byte-exact, 0 mismatches | `docs/benchmarks/2026-12-06-rtx5060-rtx3050-4k.json` |
| Render distribution, 4K | Pixel-exact, 0 mismatches | Same report |
| Single vs multi comparison | Recorded for GPU, transfer, compose, wall | `BENCHMARKS.md` |
| Launcher UI | Launches, detects GPUs, loads report, exits cleanly | `docs/evidence/launcher-dashboard-2026-12-06.png` (manual capture) |
| Portable package | CMake install rules + `scripts/package.ps1`; verified `Vultra-0.1.0-win64.zip` (2,402,272 bytes, 12 files, SHA-256 manifest; static MSVC runtime, no redistributable needed) | `docs/benchmarks/2026-12-09-t019-package.txt`; `docs/PACKAGING.md` |
| Steam library discovery | Registry root + `libraryfolders.vdf`/`appmanifest_*.acf`; 3 libraries, 66 manifests, 61 apps with executables, 56 unique executable candidates, 5 shared, 10 warnings; 20MTD/ATLYSS/Aperture and corrected Black Mesa/P2CE/Subnautica/Wallpaper/SteamVR picks; idempotent profile import; launcher scan button and `--scan-steam` | `docs/benchmarks/2026-12-08-steam-library-scan-summary.json`; T-014 |
| Instanced draw replay | Immediate `DrawInstanced`/`DrawIndexedInstanced`/indexed-indirect/non-indexed-indirect capture records instances/start_instance and the 16- or 20-byte argument buffer; synthetic `--instanced`/`--instanced-indexed`/`--instanced-indirect`/`--instanced-indirect-vertices` probes replay through `vkCmdDraw(6,3,0,0)`/`vkCmdDrawIndexed(6,3,0,0,0)`/`vkCmdDrawIndexedIndirect`/`vkCmdDrawIndirect` with a zero-based instance index (`gl_InstanceIndex - push.baseInstance`, matching `SV_InstanceID`). Exact `0xb4475d7c25a9e625`, 0/230,400 on RTX 5060/3050/AMD; instance-count controls mismatch, indexed index-count and non-indexed vertex-count controls mismatch, start-instance is an equivalence control because the probe has no per-instance inputs. Synthetic probes only | `docs/benchmarks/2026-12-08-instanced-replay-*`; `docs/INSTANCED_REPLAY.md`; T-124 |
| Launcher benchmark button | Starts child benchmark, reloads report, shows validated results | `docs/evidence/launcher-benchmark-run-2026-12-06.png`; `docs/benchmarks/2026-12-06-launcher-quick.json` |
| Launcher quick path | UI run sent 32 compute / 16 render passes; new report loaded; screenshot shows exact 0 px | `docs/evidence/launcher-post-review-2026-12-06.png`; `docs/benchmarks/2026-12-06-launcher-post-review-quick.json` |
| Launcher full-suite path | UI run sent 3 compute / 5 render passes and 2 layers; report matches; both validated | `docs/evidence/launcher-full-suite-post-review-2026-12-06.png`; `docs/benchmarks/2026-12-06-launcher-full-suite-post-review-small.json` |
| Launcher GPU selection | Dashboard cards and Settings list every usable device with an auto-persisted on/off selection; **Use all** and **Discrete only** actions exclude integrated/virtual GPUs without editing JSON. `rendering.selected_gpus` is stored in config; an empty list means all usable. The selected list is passed explicitly as `--gpus` and one selected GPU forces `--single-only`; bridge children require two selected live devices and fail closed on an empty selection instead of auto-selecting excluded GPUs. A stale list that matches no usable device selects nothing (no silent routing); legacy reports cannot overwrite the saved selection and their selection buttons are disabled. The zero-selected dashboard state says "No GPU selected". Real hardware: RTX 5060 + RTX 3050 selected, AMD iGPU excluded; `--gpus 0,1 --quick` was `all_valid=true`, `distributed=true`, 0 mismatched pixels, GPU 2 `selected=false`; seeded launcher smoke reported `3 usable, 2 selected`, `gpu_selected=[0,1]`. Applies to Vultra child processes only; games still launch unmodified | `docs/benchmarks/2026-12-10-gpu-selection/`; `docs/reviews/2026-12-10-agent-10-t134-gpu-selection.md`; T-134 |
| Legacy report handling | Schema-1 report shown as `unverified`; with no live scan, GPU cards show UNKNOWN | `docs/evidence/launcher-legacy-report-2026-12-06.png`, `docs/evidence/launcher-legacy-unknown-2026-12-06.png` |
| Report history | Benchmark page lists the ten newest `benchmark-*.json` reports with timestamp, host, workload and validation/legacy status; selecting a row loads it through the existing parser, merges GPU participation by UUID/PCI and marks the row selected. Discovery/selection helper unit-tested; 127 tests | `docs/evidence/launcher-report-history-2026-12-09.png`; T-025 |
| Addon manifest loader | Schema/API v1 metadata validation with fail-closed permissions, dotted host/addon version ranges, path-safe IDs/entry points, duplicate-ID rejection and immediate-subdirectory scanning. Reads only `addon.json`; skips symlinks/reparse points; never loads native code, creates processes or touches games. Native-code sandboxing is not claimed | `docs/ADDONS.md`; `examples/addons/example-telemetry/addon.json`; T-125 |
| Addon ABI/host | ABI v1 sized C structs and four exports; `vultra_addon_host.exe` alone loads the DLL. It enforces manifest permissions before load, entry-point containment/reparse rejection, ABI/ID/version match, capability-gated telemetry and clean shutdown. Example addon and bad-ABI fixture; granted/denied/bad-ABI/traversal CTest. Process isolation contains crashes; no OS sandbox is claimed | `docs/ADDON_ABI.md`; `docs/benchmarks/2026-12-09-t127-addon-host/`; T-127 |
| Aperture 4x MSAA sRGB capture/preflight | Experimental, one title/adapter | Swapchain capture resolves a 4x multisampled backbuffer before staging; Aperture's 4x `R8G8B8A8_UNORM_SRGB` swapchain now captures 12 frames with 0 capture errors (format 29, 1280x720, checksums `0xd395e456e4e72325`/`0x3f6f41105ca8d063`). Full draw-10 capture has `rtv_samples=4`, full-target scissor and the expected VS/PS pair. Opt-in preflight calls `ResolveSubresource` on the live 4x sRGB RTV and obtains a shared handle (resolved contents are not validated); NT handles are rejected by this game's device (`E_INVALIDARG`), and the legacy KMT handle path succeeds (`resolved-legacy width=1280 height=720 format=29 samples=4`). The test-only preflight uses global draw ordinal 10; normal per-frame replacement is unchanged. Second increment imports the legacy KMT color into Vulkan and matches the D3D11 resolved four-word checksum (`match=1`, `56bf7d97,36a2a9e2,166ed019,983f19f9`, 0 validation errors); third increment renders the captured sprite into the KMT texture, matches the live post-draw reference (`match=1`, `56bf7d97,36a2a9e2,166ed019,983f19f9`), and replaces the real 4x MSAA RTV (`replaced`, 0 validation errors). The review-fix verification resolves and reads the target after the blit: with the target cleared to magenta, `post-blit-match=1` and post=sprite=`56bf7d97,36a2a9e2,166ed019,983f19f9`; a forced wrong-sprite run logs `match=0`/`discarded-mismatch`. The review-fix build `4d24f50` saved/restored RTV/DSV and used `D3D11_KEEP_UNORDERED_ACCESS_VIEWS`; round-2 review found KEEP does not preserve UAV slots below `NumRTVs`. The final source removes both `OMSetRenderTargetsAndUnorderedAccessViews` calls: `BlitColorTextureToRtv` requires the target to be the sole bound RTV and fails closed otherwise, draws with the existing OM state, and disables depth with a temporary depth-stencil state; the state it explicitly binds is saved and restored. The post-blit sentinel is chosen from eight solid colors so its CPU checksum differs from the sprite checksum, and `post_match` also requires `post_checksum != verify_checksum`. Tests: 153 registered; the new `aperture_per_frame_match_truth_table` passes. The truth-table build runs 149/153 because Smart App Control blocks four freshly linked binaries (`vultra_dxbc_spirv.exe` for two CLI tests, `vultra_d3d11_proxy.dll`/staged copy for two proxy tests); the pre-truth-table binary passed 152/0 on a rerun. These are environment blocks, not assertion failures. The no-rebind/sentinel path was executed live on the same source (build `2026-12-10T18:08:07Z 23acff5e58cc-dirty`; the working-tree changes were committed unchanged as `4743784` immediately after link). Normal and poison runs both `replaced` with `post-blit-match=1`, the poisoned target changed (`58cb8c61,f8316c25,aa753065,1b69edd2`) and the post-blit resolve returned `56bf7d97,36a2a9e2,166ed019,983f19f9`; the forced-wrong run logged `match=0`/`discarded-mismatch`; all helper logs report 0 validation errors. The sprite draw logs one non-null RTV (`rtv=1`); the successful `replaced` outcome confirms the slot-0 sole-RTV check passed, and the blit adds no draw ordinal. Limits: one title/draw/adapter, no live UAV-bound case, captured-state replay. Increment 1 review accepted round 3; increment 2 review accepted; increment 3 first round required fixes; H1/M1/L1/L2 committed as `4d24f50`; round 2 accepted with required fixes (`docs/reviews/2026-12-10-agent-10-t135-sprite-blit-r2.md`), addressed in source/tests and executed live; round 3 accepted with Low findings only (`docs/reviews/2026-12-10-agent-10-t135-sprite-blit-r3.md`), L1/L2/L4 corrected and L3 mostly closed by the new WARP test. A later increment adds opt-in per-frame matching (`VULTRA_LIVE_RENDER_APERTURE_SPRITE_PERFRAME=1` with `VULTRA_DRAW_REPLACE_INDEX=0`): a 12-second investigation logged 80 frame resets and 48 sprite-pair hits, one in each of the 48 frames where the pair appeared, at within-frame ordinal 0; the live run prepared 6, replaced 4 with `post-blit-match=1`, and discarded 2 on a different live reference (`522d282b,eab9d591,8d65f21c,b15a7d11`), 0 validation errors. The helper still creates a Vulkan device per replacement. Evidence: `docs/benchmarks/2026-12-10-aperture-sprite-perframe/` | `docs/benchmarks/2026-12-10-aperture-msaa-preflight/`; `docs/reviews/2026-12-10-agent-10-t135-aperture-msaa.md`; `docs/reviews/2026-12-10-agent-10-t135-color-import.md`; `docs/benchmarks/2026-12-10-aperture-color-import/`; `docs/benchmarks/2026-12-10-aperture-sprite-replace/`; `docs/benchmarks/2026-12-10-aperture-sprite-verify/`; `docs/benchmarks/2026-12-10-aperture-sprite-norebind/`; `docs/benchmarks/2026-12-10-aperture-sprite-perframe/`; `docs/reviews/2026-12-10-agent-10-t135-sprite-blit-r2.md`; `docs/reviews/2026-12-10-agent-10-t135-sprite-blit-r3.md`; T-135 |
| Frame-range D3D11 draw capture | Experimental, one title/range | `VULTRA_DRAW_FULL_RANGE=start-end` captures consecutive draws into `base\draw_<ordinal>` and appends `frame.txt`. `--translation-frame-validate` parses the manifests, groups by target format/extent/samples and checks `rtv_after[N] == rtv_before[N+1]`. Live 20MTD range 0-2: 3 draws, 1920x1080 RGBA8, one target group, 2 chained pairs, 0 mismatches, `valid=true`; the 0-4 control fails at 2-3; the cause may be an intervening clear/copy or a same-format resource switch that the draw-only capture cannot distinguish. 154 tests; the final full rerun passed 154/0, the latest rebuild blocked four freshly linked proxy/CLI binaries under Smart App Control, and the frame test passes. Capture coverage and chain validation only; no Vulkan replay/composition; 162 MB binary capture not committed | `docs/benchmarks/2026-12-10-frame-range-capture/`; T-136 |
| Live in-process external-shader replacement | `vultra_live_render.dll` can load/translate the captured VS/PS through `VULTRA_DXBC_SPIRV_BACKEND` when `VULTRA_LIVE_RENDER_EXTERNAL=1` and `VULTRA_LIVE_RENDER_SHADER_DIR` are set. The external draw path reuses the PS set-1 remap, cb0/cb1/cb2 bindings, denorm fix-up and Vulkan 1.3 features; `vulkanMemoryModelDeviceScope` is enabled because the GPU-checksum compute SPIR-V has Device-scope atomics on the result buffer and VUID-RuntimeSpirv-vulkanMemoryModel-06265 applies once `vulkanMemoryModel` is on. The proxy logs validation/translator/denorm state and fails closed in external mode: it requires ABI 3 plus translator/validation exports at load, verifies `external-backend` and a clean count after the shared or pixel render, and refuses the hand-written fallbacks. In-game 20MTD draw 1 replaced the real draw (`status=ok`, checksum `253801eb...`, `validation-errors=0`, external translator); the non-shared pixel path also verified and replaced; a stale ABI 3 mock DLL and a missing-shader-dir run were rejected with no `replace-skip`; the ABI harness full readback matched `rtv_after.bin` byte-for-byte (`mismatched_bytes=0`, `external_verified=true`) | `docs/benchmarks/2026-12-09-t133-live-external-draw/`; `docs/reviews/2026-12-09-agent-10-t133-live-external.md`; T-133 |
| External-backend full-draw replay | `--draw-replay-external-backend` + `--draw-replay-shader-dir` match the captured draw's VS/PS hashes in the shader inventory, translate both through `dxbc-spirv`, remap the PS sampler/image from set 0 to set 1, and bind three VS UBOs plus separate sampler/image descriptors. One captured 20MTD `DrawIndexed` at 1920x1080 replays with `max_delta=0`, zero mismatched pixels, `rtv_changed=true`, zero validation errors and `denorm_flush_fallback=true`; both checksums are `0xd3bee66eb0f86325` | `docs/benchmarks/2026-12-09-t132-external-draw-replay/`; T-132 |
| DXBC backend decision and replay | ADR-059 selects the checked external-process boundary: `vkd3d-compiler` primary, `dxbc-spirv`/`dxbc_compiler` secondary; user-supplied path/PATH, timeout and SPIR-V validation; never loaded in the launcher/game process. LGPL vkd3d is not bundled or linked without licensing review. T-130 built the MIT `dxbc-spirv` backend at commit `2ecf5bc` in a temporary tree and translated the real 20MTD VS/PS pair through the wrapper; both modules are SPIR-V 1.6 and pass `spirv-val` for Vulkan 1.3. T-131 adds `--game-shader-backend`, an opt-in Vulkan 1.3 instance/device with `bufferDeviceAddress`/`vulkanMemoryModel`, and cb0/cb1 bindings; the backend output replays pixel-exactly against the D3D11 reference (`max_delta=0`, `validation_error_count=0`). NVIDIA lacks `DenormFlushToZero`, so the 32-bit mode is stripped and reported; this is not exact float-control semantics. T-132 adds `--draw-replay-external-backend` and replays the captured full 20MTD draw (1920x1080, RTV changed) with `max_delta=0`, zero mismatched pixels and zero validation errors after a tested PS descriptor-set remap. No `vkd3d-compiler`, no committed backend binary and no full game frame. Review: `docs/reviews/2026-12-09-agent-10-t131-external-replay.md`; `docs/reviews/2026-12-09-agent-10-t132-external-draw-replay.md` | `docs/DXBC_BACKEND.md`; `docs/benchmarks/2026-12-09-t130-real-dxbc-backend/`; `docs/benchmarks/2026-12-09-t131-external-dxbc-replay/`; `docs/benchmarks/2026-12-09-t132-external-draw-replay/`; DECISIONS.md ADR-059; T-129/T-130/T-131/T-132 |
| Launcher isolated addon run | Run is enabled only with an entry point, host present and all requested permissions granted. Execution is background through the kill-on-close job with a 10 s timeout; the page displays pass/exit/duration/job status and the pretty addon JSON response. The launcher never loads the DLL | `docs/evidence/launcher-addon-isolated-gate-2026-12-09.png`; `docs/evidence/launcher-addon-isolated-run-2026-12-09.png`; T-128 |
| Launcher Addons page | Scans addons in metadata-inspection mode, shows valid/invalid manifests, requested permissions and risky badges. Grant/Revoke updates and persists `addon_permissions`; permissions not requested by the manifest are rejected. No addon code executes | `docs/evidence/launcher-addons-2026-12-09.png`; T-126 |
| Performance overlay | Separate topmost launcher-owned tool window; no injection or cross-process reads. Shows last benchmark FPS/frame time, 1%/0.1% lows and iteration graph from parsed samples, result/mode/validation/mismatches, GPU/transfer/compose medians, speedup, participating GPUs with measured busy fraction/total VRAM/weight, and live CPU/system RAM. Temperature/power/live game FPS/live VRAM/sync overhead are explicitly unavailable | `docs/evidence/launcher-overlay-settings-2026-12-09.png`; `docs/evidence/launcher-perf-overlay-2026-12-09.png`; `docs/OVERLAY.md`; T-017 |
| Automated launcher UI smoke | `VULTRA_DATA_DIR`-isolated real launcher window uses `Ui::FindHit` for the Benchmark nav and a report-history row, posts click messages, verifies page/selected row/Last report/status/visible window, writes JSON and exits cleanly. CTest `vultra_launcher_smoke` (label `ui`) skips non-interactive sessions; CTest 2/2 locally | `docs/benchmarks/2026-12-09-t024-ui-smoke/`; `docs/UI_SMOKE.md`; T-024 |
| Benchmark isolation | Child process + JSON, timeout, kill-on-close job | `src/launcher/benchmark_client.*`, `src/core/platform.cpp` |
| Validation-layer run | Layer enabled, no validation errors, outputs still exact | `docs/benchmarks/2026-12-06-post-review-validation-quick.json` |
| Benchmark/launcher review | Five passes; final has no Critical/High/Medium, conditional experimental acceptance | `docs/reviews/2026-12-06-agent-10-initial-milestone.md`, `docs/reviews/2026-12-06-agent-10-follow-up.md`, `docs/reviews/2026-12-06-agent-10-third.md`, `docs/reviews/2026-12-06-agent-10-fourth.md`, `docs/reviews/2026-12-06-agent-10-fifth.md` |
| Bridge probe review | T-036 rejected invalid cross-device OPAQUE_WIN32 usage; T-038 conditionally accepted corrected same-device probe | `docs/reviews/2026-12-06-agent-10-bridge-transfer.md` |
| Host bridge review | Accepted as experimental after T-041; M1/M2/M3 and Low fixes verified | `docs/reviews/2026-12-06-agent-10-host-bridge.md` |
| Shared-host-memory review | Accepted as experimental after T-043; prefix/sentinel/report/docs fixes verified | `docs/reviews/2026-12-06-agent-10-shared-host-memory.md` |
| D3D12 peer review | Accepted as experimental after T-044; H1-H3/M1-M5 and Low fixes verified | `docs/reviews/2026-12-06-agent-10-d3d12-peer.md` |
| Peer-VRAM review | Accepted as a negative capability result; M1 positive-path hardening applied | `docs/reviews/2026-12-06-agent-10-peer-vram.md` |
| Post-review 4K run | 128 compute / 32 render passes recorded; both exact | `docs/benchmarks/2026-12-06-post-review-4k.json` |
| Requested-but-skipped distributed run | `distributed-skipped`, exit 3 | `docs/benchmarks/2026-12-06-post-review-one-gpu-skipped.json` |
| Explicit single-GPU run | `single-gpu-only`, exit 0, not claimed as distributed | `docs/benchmarks/2026-12-06-post-review-single-quick.json` |
| Degenerate one-row workload | `distributed-skipped`, exit 3; only reference GPU participated | `docs/benchmarks/2026-12-06-post-review-h1-small.json`, `docs/evidence/launcher-h1-participation-2026-12-06.png` |
| Bridge capability probe | All three GPUs expose exportable/importable OPAQUE_WIN32 buffers and semaphores; no transfer attempted | `docs/benchmarks/2026-12-06-bridge-capabilities.json` |
| Three-GPU cross-vendor quick | Compute and render match exactly across 2 NVIDIA + AMD integrated | `docs/benchmarks/2026-12-06-three-gpu-quick.json` |
| Bridge transfer probe | Same-device import validates on all three GPUs; CPU baseline measured; cross-device is not a valid OPAQUE_WIN32 path | `docs/benchmarks/2026-12-06-bridge-transfer-*-same-device.json` |
| Host-staged cross-device baseline | Four directions content-exact with validation enabled; median 2,400-2,720 MiB/s, one 315 MiB/s RTX 3050 outlier | `docs/benchmarks/2026-12-06-host-bridge-*.json`; `BENCHMARKS.md` |
| Shared-host-memory baseline | Four directions content-exact; median 4,012-4,164 MiB/s, observed 2,680-6,391 MiB/s; `VK_EXT_external_memory_host` | `docs/benchmarks/2026-12-06-shared-host-memory-*.json`; `BENCHMARKS.md` |
| D3D12 cross-adapter probe | Six directions content-exact, poison-verified, per-iteration verified, debug-clean; median 1,544-4,068 MiB/s; system-memory-backed, not peer VRAM | `docs/benchmarks/2026-12-06-d3d12-peer-*.json`; `BENCHMARKS.md` |
| Peer-VRAM capability probe | CUDA reports no peer access in both directions; PHB topology, no NVLink; AMD has no CUDA device; no transfer possible | `docs/benchmarks/2026-12-06-peer-vram.json`; `BENCHMARKS.md` |
| Translation/interception plan | Implemented through the D3D11 device/swapchain wrapper and shader sample; no game execution | `docs/research/TRANSLATION_INTERCEPTION_MILESTONE.md`; T-063/T-065 |
| Translation capability probe | D3D11, DXGI, D3D12 and OpenGL DLLs available (FileVersion 10.0.26100.9818, fixed 6.2.26100.9818); all creation entry points resolved; no hooking, device creation, adapter enumeration or feature-level query | `docs/benchmarks/2026-12-06-translation-probe.json`; `--translation-probe` |
| Translation probe review | Fixes verified after T-047/T-053; two Low notes documented; no Critical/High/Medium findings | `docs/reviews/2026-12-06-agent-10-translation-probe.md` |
| DXGI adapter probe review | Accepted as read-only; Low LUID/coverage/CLI fixes applied | `docs/reviews/2026-12-06-agent-10-dxgi-adapters.md` |
| Pass-through probe review | Accepted as experimental after T-049/T-055; no Critical/High/Medium findings; Low residuals documented | `docs/reviews/2026-12-06-agent-10-pass-through.md` |
| Feature-level probe review | Accepted as opt-in after T-056/T-057; no Critical/High/Medium findings; Low residuals fixed | `docs/reviews/2026-12-06-agent-10-feature-probe.md` |
| Distributed presentation review | Accepted as experimental after T-058/T-059; no Critical/High/Medium findings; Low residuals fixed | `docs/reviews/2026-12-06-agent-10-distributed-presentation.md` |
| Presentation loop review | Accepted as experimental after T-061/T-062; no Critical/High/Medium findings; Low docs cleaned up | `docs/reviews/2026-12-06-agent-10-present-loop.md` |
| Shader sample review | Accepted as experimental after T-064; no Critical/High/Medium findings; M1-M3/L1-L4 fixed, K-032 cross-reference corrected | `docs/reviews/2026-12-06-agent-10-shader-sample.md` |
| Swapchain interception review | Accepted as experimental after T-066; no Critical/High/Medium findings; M1/M2 and L1-L12 fixed, R1/R2 cleaned up | `docs/reviews/2026-12-07-agent-10-swapchain-interception.md` |
| Present1 interception review | Accepted as experimental after T-068; no Critical/High/Medium findings; L1-L9 fixed | `docs/reviews/2026-12-07-agent-10-present1.md` |
| D3D11 pass-through proxy | Direct and proxied device creation both succeed at feature level 11_1; export addresses differ; proxy reports System32 path; temporary copy removed | `docs/benchmarks/2026-12-06-translation-passthrough.json`; `--translation-passthrough` |
| Windowed D3D11 pass-through | 256x256 swapchain created, cleared, read back and presented through direct and proxy paths; identical checksum; present succeeds | `docs/benchmarks/2026-12-06-translation-present.json`; `--translation-present` |
| Shader-driven D3D11 pass-through | Runtime HLSL compile, vertex/pixel pipeline, fullscreen draw, readback within one UNORM step and present through direct and proxied paths; checksums match at 11_1 | `docs/benchmarks/2026-12-06-translation-sample.json`; `--translation-sample` |
| D3D11 swapchain interception | Proxy-wrapped swapchain counted 5 presents and 1 resize; first/resized frames read back within one UNORM step; direct/proxy checksums match; `GetLastPresentCount=5` | `docs/benchmarks/2026-12-07-translation-swapchain.json`; `--translation-swapchain` |
| D3D11 Present1 interception | Proxy-wrapped `IDXGISwapChain1::Present1` counted 5 calls/5 `S_OK`, 1 resize; first/resized checksums match; `GetLastPresentCount=5` | `docs/benchmarks/2026-12-07-translation-present1.json`; `--translation-present1` |
| DXGI factory interception | Staged `dxgi.dll` proxy forwarded `CreateDXGIFactory2`; `CreateSwapChainForHwnd` returned a wrapped swapchain; 5 `Present1`/5 `S_OK`, 1 resize, matching checksums | `docs/benchmarks/2026-12-07-translation-dxgi-factory.json`; `--translation-dxgi-factory` |
| Standalone app capture | Standalone D3D11 test app (loads `d3dcompiler_47.dll` by name) run with staged proxies; 5/5 256x256 BGRA frames captured, checksum `0x3e909f32e8ba2325`, both runs exit 0 | `docs/benchmarks/2026-12-07-translation-app-capture.json`; `--translation-app-capture` |
| Real-game capture | R.E.P.O. launched unmodified with staged proxies; 39 distinct 1280x720 frames captured, no capture errors, proxies removed; structural validation only | `docs/benchmarks/2026-12-07-translation-game-capture-repo.json`; `--translation-game-capture` |
| Shader extraction / SPIR-V | D3DCompiler proxy captured the app's HLSL/DXBC; dxc produced SPIR-V, spirv-val passed, and the Vulkan translated render matched the raw D3D11 reference frame exactly (`max_delta=0`) | `docs/benchmarks/2026-12-07-translation-shader.json`; `--translation-shader` |
| Real-game shader extraction | Eight games produced validated hash-checked DXBC inventories scoped to the capture window: R.E.P.O., 20 Minutes Till Dawn, ENA: Dream BBQ, Schedule I, Subnautica, Subnautica: Below Zero, DELTARUNE, Aperture Desk Job. R.E.P.O.: 110 calls, 77 distinct, 164108 call-summed / 135496 unique bytes, inventory `0x8ac3bf566e8afe07`. `frame_capture_ok` separate; this inventory mode does not translate bytecode; one separately selected PS is translated in the T-086 row | `docs/benchmarks/2026-12-07-translation-game-shaders-*.json`; `--translation-game-shaders` |
| Translated render presentation | Translated SPIR-V frame presented through Vultra's Vulkan presenter; swapchain readback validated; BGRA readback checksum equals the D3D11 reference `0x3e909f32e8ba2325` (`present_reference_checksum_match=true`); one synthetic scene only | `docs/benchmarks/2026-12-07-translation-render-present.json`; `--translation-render-present` |
| DXGI factory review | Accepted as experimental after T-070; no Critical/High/Medium findings; M1/L1-L4 fixed | `docs/reviews/2026-12-07-agent-10-dxgi-factory.md` |
| App capture review | Accepted as experimental after T-072; no Critical/High/Medium findings; M1/M2 and Low fixes applied | `docs/reviews/2026-12-07-agent-10-app-capture.md` |
| Real-game capture review | Accepted as experimental after T-074; no Critical/High/Medium findings; M1/L1-L6 and final Low fixes applied | `docs/reviews/2026-12-07-agent-10-game-capture.md` |
| Shader extraction/SPIR-V review | Accepted as experimental after T-076; no Critical/High/Medium findings; M1-M4 and Low fixes applied | `docs/reviews/2026-12-07-agent-10-shader-extraction.md` |
| Translated render comparison | Accepted as experimental after T-078; SPIR-V Vulkan render compared against the raw D3D11 reference frame; exact match, `max_delta=0` | `docs/benchmarks/2026-12-07-translation-shader.json`; `--translation-shader` |
| Game shader/presentation review | Accepted as experimental after T-081/T-082 follow-up; M1 (inventory completeness), M2 (parser coverage) and Low honesty/diagnostic items fixed; remaining Low items are capture-scope/cleanup heuristics documented in the review | `docs/reviews/2026-12-07-agent-10-game-shaders-presentation.md` |
| Multi-game shader inventory | Eight titles across Unity, GameMaker and Source 2; all inventories validated/invalid=0; four direct-launch failures documented; no translation or compatibility claim | `docs/benchmarks/2026-12-07-translation-game-shaders-*.json`; `BENCHMARKS.md` |
| Probe display placement | Presenter and standalone app start on the largest non-primary display (current 1280x800 at (0,1080)); normal game top-level windows are moved there best-effort; reports record the rectangle | `docs/benchmarks/2026-12-07-translation-render-present.json`; `...-translation-app-capture.json` |
| Real-game shader translation | Captured 20 Minutes Till Dawn `shader_2_vs.dxbc` (636 bytes, `0x9a2a922d7dd90590`) and `shader_3_ps.dxbc` (244 bytes, `0x391092b7a0b9817f`) used unchanged in D3D11; hand-written VS/PS rendered through Vulkan and matched exactly (`max_delta=0`, reference `0x7e74e026bf3a2325`, rendered `0xca838611e1922325`); identity matrices, synthetic draw, no game draw replaced | `docs/benchmarks/2026-12-07-translation-game-shader-vs-ps.json`; `--translation-game-shader` |
| Game shader translation review | Accepted as experimental after T-087 follow-up; proxy cleanup, absolute paths, temp-file guard, setup-failure reporting, adapter/SPIR-V identity and docs scope verified; remaining Low provenance/test notes documented | `docs/reviews/2026-12-07-agent-10-game-shader-translation.md` |
| Real-game VS+PS translation review | Accepted as experimental after T-089 follow-up; evidence note/label, current-state docs, UBO offset test and control sources verified; remaining Low items documented | `docs/reviews/2026-12-07-agent-10-game-shader-vs.md` |
| Real-game draw interception | Draw/instanced/indirect hooks log shader hashes, geometry metadata and viewport; the runtime restores draw vtable slots, so state-binding re-patching is required. Aperture exposes 2 draws; 20MTD's menu yields 1,000 immediate draws after re-patching. Metadata only; full capture/replay is the next row | `docs/benchmarks/2026-12-07-translation-game-draws-aperture.json`; K-047 |
| Real-game draw replay | 20MTD menu `DrawIndexed` captured with VB/IB, input layout, VS CB0-2, RGBA8 texture, sampler, blend state and 1920x1080 RTV before/after; `unity_sprite` replay matches byte-for-byte (`max_delta=0`, 0 mismatched, `0xd3bee66eb0f86325`); magenta PS control mismatches all pixels (`max_delta=223`); texture-perturbation control (main PS) mismatches all pixels (`max_delta=31`); UBO-perturbation control (main shaders) mismatches exactly half the frame (`max_delta=255`); validation clean. Offline only; no in-process replacement/writeback | `docs/benchmarks/2026-12-07-translation-game-draw-replay*.json`; `--translation-draw-replay`; T-092 |
| Aperture MSAA draw replay (partial) | POSITION/COLOR `DrawIndexed` from Aperture Desk Job captured into a 1280x720 4x MSAA `R8G8B8A8_UNORM_SRGB` target; the proxy resolves before capture. The translated `vs_4_0`/`ps_4_0` pair replays exactly on Vulkan (`max_delta=0`, 0 mismatched, reference/rendered `0xd395e456e4e72325`, validation enabled); magenta control mismatches all 921,600 pixels. The captured draw is a transparent fullscreen quad (`rtv_changed=false`), so this validates resolved-MSAA mechanics but not a visible scene draw by itself | `docs/benchmarks/2026-12-08-aperture-msaa-replay*.json`; T-094 |
| Aperture visible BC1/MSAA sprite replay | Aperture draw 10 (1280x720 4x MSAA resolved; BC1_UNORM_SRGB 2048x1024 9-mip chain; PS CB0; source-alpha RGB blending) replays exactly (`max_delta=0`, 0/921,600, `0x3f6f41105ca8d063`, `rtv_changed=true`, validation enabled). Controls: magenta PS 921,600 pixels, zeroed texture chain 11,607, altered PS CB0 32,123, top-mip-only chain 6,430; missing chain rejected. The proxy writes `texture_chain.bin` next to top-mip `texture.bin` | `docs/benchmarks/2026-12-08-aperture-sprite-*.json`; T-110 |
| Depth-tested background replay | Proxy captures the bound DSV (`depth_before/after.bin`, `depth_probe.txt`) and IA vertex slots 0-15 (`vb_slots.txt`, `vb0..N.bin`). 20MTD draw 2 (1920x1080 D32_FLOAT_S8X24, BC3 12-mip chain, four VS CBs, three VB slots, GREATER_EQUAL, no depth writes, ONE/INV_SRC_ALPHA) matches exactly (`0/2,073,600`, `0xf2c6d30f04050f96`, `rtv_changed=true`, validation enabled). Magenta PS mismatch 91,592 pixels; forcing the repacked depth plane to 1.0 mismatch 9,901 pixels; stencil/padding bytes set to 0xFF remain exact, proving the interleaved stencil word is no longer read as depth. VGIR emits `depth0`; depth before/after checksums identical. Exact on RTX 5060/3050; AMD iGPU differs by 5,731 pixels/max 1 (T-113) | `docs/benchmarks/2026-12-08-depth-background-*.json`; T-112 |
| Depth replay gate | `--translation-depth-replay-gate` runs the depth replay with validation forced on and exits 0 only for exact RTV + zero validation errors; mismatch exits 3, unsupported capture 2. `validation_error_count` is per-instance and recorded in JSON. VGIR requires exact per-slot VB sizes. Gate pass/fail evidence archived | `docs/benchmarks/2026-12-08-depth-replay-gate-*.json`; T-114/T-115 |
| Six-VS-CB character preview | ATLYSS 400x400 preview draw with six VS CBs (CB0-CB5), three PS CBs, two vertex streams, 4x4 RGBA8 texture and D16 depth. Exact `0xcdcefe6aae8ae64e`, 0/160,000, `rtv_changed=true`, `validation_error_count=0` on RTX 5060/3050; AMD differs 8 pixels/max 1. Magenta control 1,086 px/max 248; zeroed CB5 777 px/max 1 and gate fail; D16 depth has 307 distinct values, depth writes change 2,171 bytes, forced depth 1.0 rejects 1,086 px; `--translation-atlyss-preview` / `--translation-atlyss-preview-gate`; 81 tests | `docs/benchmarks/2026-12-08-atlyss-preview-*.json`; T-117 |
| Additional-SRV UI text replay | Proxy records every capturable PS SRV in `texture_slots.txt` and stencil compare/ops in the manifest. A 20MTD UI text draw samples t0 (1024x1024 A8 atlas) and t1 (4x4 RGBA8); `ui_atlas.vert/frag` replays both with four VS CBs, D32S8 depth, GREATER_EQUAL/ALWAYS depth, ALWAYS/KEEP stencil and source-alpha blending. Exact `0x3a89b85613395525`, 0/1,440,000, `rtv_changed=true`, `validation_error_count=0` on RTX 5060, RTX 3050 and AMD iGPU. Magenta control 2,008 pixels/max 216; zeroed t1 656 pixels/max 253; stencil/padding bytes 0xFF exact; depth plane 1.0 changes 656 pixels/max 214; altered reference gate fail 1 pixel/exit 3 | `docs/benchmarks/2026-12-08-atlas-text-replay*.json`; `...-atlas-replay-gate-*.json`; T-116 |
| D3D11 stencil readback probe | `--stencil-readback-probe` clears a synthetic D32_FLOAT_S8X24 texture to depth 1.0 and a chosen stencil value, runs the proxy's `CaptureDepthStencil` helper, and verifies every texel's stencil byte (offset 4) and depth word. Uniform clears 0x5A/0xA5 (RTX 5060), 0x3C (WARP) and 0x7E at 640x360 report 0 mismatches and exit 0. This closes the uniform-clear readback doubt; game-authored partial stencil writes remain unobserved | `docs/benchmarks/2026-12-08-stencil-readback-*.json`; T-119 |
| Seeded stencil-state replay | A Lethal Company stencil-only 3-vertex fullscreen draw (no VB/IB, no color RTV, 1920x1200 D32S8, read/write mask `0x12`, ref 16, EQUAL/ZERO/KEEP, depth ALWAYS/no write) has identical all-zero stencil planes. The exact loader rejects it; `--stencil-replay-seed` runs the captured state on a synthetic fullscreen triangle at the captured full-target viewport with 16/17/1 bands (expected 0/1/1) plus an internal NEVER control. The loader pins topology 4, scissor 0, the full-target viewport, the Lethal Company VS/PS hashes, read/write mask 0x12/reference 16, writable stencil and the full sample mask; mutated manifests are rejected with specific reasons and the JSON emits the captured state. Exact `0x5b9d714f89dab325`, 0/2,304,000 bytes, `seeded_control_match=true`, `validation_error_count=0` on RTX 5060, RTX 3050 and AMD iGPU; gate pass exit 0. Unseeded static capture exits 2; an altered stencil-after byte fails at 1 byte/max 1; a synthetic changing capture exercises the forced-fail control (100 bytes/max 16); three new tests. A 2026-12-08 scan of ten pending Lethal Company captures found zero changed stencil bytes; a gameplay capture that writes stencil is still required | `docs/benchmarks/2026-12-08-stencil-*.json`; `docs/STENCIL_CAPTURE.md`; T-118 |
| Captured-frame AFR | The DXGI proxy writes a bounded consecutive-frame sequence at Present (`VULTRA_PROXY_CAPTURE_DIR`). `--present-captured-afr` loads RGBA/BGRA frames, computes inter-frame changed-pixel/delta metrics, and permits AFR only within a conservative threshold. Each frame is executed through an upload/copy/readback round-trip on its assigned GPU; the sequence is presented with pacing and readback validation. 16 real 20MTD 1920x1080 frames (max 0.68% changed, max delta 178) validated 16/16 on RTX 5060+3050 and RTX 5060+AMD, 0 mismatches at 30 fps; forced and threshold-triggered fallbacks use the primary GPU only; a forced secondary round-trip failure substitutes 8/16 frames and validates 16/16. Raw game frames stay external. Final review accepted as experimental and closed all Mediums | `docs/benchmarks/2026-12-08-captured-afr-*`; `docs/reviews/2026-12-08-agent-10-captured-afr-final.md`; T-123 |
| Scheduler cost model | `vultra::sched` converts measured compute throughput and link rate into per-row costs, plans rows with the existing partitioner, estimates single vs distributed frame time, and applies target policies plus 3-frame confirmation/cooldown hysteresis. The primary is explicit (`--scheduler-primary`) and `assignments` carry device labels plus calibration slots. 1080p selects single GPU (-1.9%, same direction as the measured 0.88x distributed result); 4K-scale (synthetic scaling) distributes (+19.4%); low-power rejects a 19.1% gain; the AMD iGPU at an inferred 27.4 rows/ms selects single (-20.6%) because its 93-row tile takes 7.340 ms, already slower than the 6.361 ms single plan; a 120-frame trace switches four times with 25-evaluation cooldowns. Model-only; no GPU work, no live timings, not yet integrated (T-016a) | `docs/SCHEDULER_COST_MODEL.md`; `docs/benchmarks/2026-12-08-scheduler-plan-*.json`; T-016 |
| Render scheduler integration | Opt-in `--benchmark render --scheduler-cost-model`: full-depth compute calibration, per-run GPU-to-host-visible link calibration, optional `--scheduler-link` override, a `scheduler` JSON object and `--scheduler-enforce` single-GPU skip. 1080p predicted +17.5% but measured 0.89x; 4K predicted +26.0% but measured 0.93x; a forced 50 MiB/s link selects single and enforces exit 0. Off by default; predictions can disagree and composition is not calibrated (T-016b). Compute/runtime not integrated | `docs/benchmarks/2026-12-08-render-scheduler-*.json`; T-016a |
| Deterministic AFR presentation | `--present-afr` renders unique frames on alternating GPUs with frame-specific seeds, compares each secondary frame byte-for-byte with the primary GPU's reference, and substitutes the reference on mismatch/failure. `PresentLoop` presents the precomputed sequence at a paced FPS with per-frame readback validation. RTX 5060+3050: 60/60 validated, 0 mismatches, 0 fallbacks, 30.00 fps; RTX 5060+AMD and RTX 3050+AMD: 30/30 each; single GPU: 30/30 with `single_gpu_fallback=true`; `--afr-force-fallback`: 15/15, 1 fallback, assigned 0,1,0 / effective 0,0,0. Precomputed/host-staged only; no live game/temporal/concurrent/zero-copy | `docs/benchmarks/2026-12-08-afr-*`; T-122 |
| Synthetic MRT capture/replay | Slot-aware RTV capture records `rtv_count=2..4`, per-slot format/extent/probe and per-slot blend state for slot 1. `vultra_d3d11_app --mrt --mrt-count N` draws red/blue/green/white into N 640x360 RGBA8 targets; the proxy captures all before/after planes with `VULTRA_DRAW_FULL_MRT=1/2/3/4` and refuses a mismatched count. The Vulkan replay binds N attachments and compares each target. Exact `0x9d121f29b37f2b25`/`0x459a5e98ca69cb25`/`0x24ec3681a1754325`/`0xb3f01229fd7df325`, 0/230,400 each, every target changed, zero validation errors on RTX 5060, RTX 3050 and AMD iGPU for 2/3/4 targets; control 230,400 px/target max 255; altered target2 byte fails the 3-target gate at 1 px; missing slot/filter mismatch rejected. Synthetic only: no depth, MSAA, per-slot blending or real G-buffer | `docs/benchmarks/2026-12-08-mrt-*`; T-121 |
| DSV read-only stencil/sample mask | The full-draw manifest and `depth_probe.txt` record `stencil_read_only` and the OM sample mask; the stencil loader requires writable stencil and `0xFFFFFFFF`. A fresh Lethal Company capture (draw 926) records `read_only_stencil=0 sample_mask=4294967295`; mutating either is rejected. | `docs/benchmarks/2026-12-08-stencil-*.json`; T-120 |
| VGIR single-draw MVP | `vultra_bench --translation-vgir --draw-capture-dir <dir>` parses a captured draw (manifest, input layout, CBs, SRV, RTV checksums) into a single-pass graph with `pass0`, typed resources (`vb0`, `ib0`, `cb_*`, `srv0`, `rtv0`) and conservative read/write edges; emits JSON. Tracks `samples`, `resolved_on_capture` and `changed`. Does not yet model frame order, queues, barriers, aliasing or multi-pass dependencies | `docs/benchmarks/2026-12-08-aperture-vgir.json`; T-013 |
| Draw replay review | Accepted as experimental for the immediate-context 20MTD replay, no Critical. High H1 was initially fixed by removing deferred/device hook installation; T-095 now re-enables deferred hooks with per-vtable originals and synthetic association evidence. M1 cleanup script and fresh capture verification; M2 deferred path demoted; L1-L6 addressed | `docs/reviews/2026-12-07-agent-10-game-draw-replay.md`; follow-up `...-followup.md`; T-096/T-095 |
| In-process draw replacement | Proxy verifies draw args/VS-PS hashes, topology, scissor state/rect and a single Texture2D mip-0/slice-0 1-mip/1-array full-target RTV, uploads the validated 20MTD `rtv_after.bin` and skips draw ordinal 1 (`replace-upload`, `replace-skip`). Normal Present comparison is non-diagnostic (identical uniform fade + spinner phase); diagnostic evidence is the magenta control (6,220,800 bytes/max 223) and a distinct-image normal-file probe (top cyan/bottom magenta, 99.55% match, 9,373 spinner pixels). T-099 adds manifest/loader rejection tests (the real-draw fallback remains code-inspected), topology/scissor signature checks and scissor-rect capture; legacy manifests default to full-target scissor-disabled and partial-scissor captures are rejected. Raw Present captures write a format/size sidecar and `compare-raw.ps1` rejects cross-format pairs; shader hashes are stored on shader objects via private data; preload is synchronous (`1`) or asynchronous (`async`/`2`) at device creation. 126 tests. Precomputed output only, not live in-game Vulkan | `docs/benchmarks/2026-12-07-translation-game-draw-replacement.*`; T-092/T-099 |
| Replacement review | Accepted as experimental one-draw precomputed substitution, no Critical. High H1 (normal Present comparison non-diagnostic) addressed in docs with distinct-image normal-branch probe; M1 RTV mip/array/view checks, M2 MRT rejection, M3 full-target viewport requirement, M4 cleanup recursion/marker/raw-skip fixed. Low items T-099 | `docs/reviews/2026-12-07-agent-10-game-draw-replacement.md`; T-097 |
| Live in-process Vulkan replacement | `vultra_live_render.dll` loaded into the game process renders the captured snapshot and returns pixels; proxy gates the live checksum against the captured RTV, uploads via D3D11 staging + CopyResource and skips only on gate success; mismatch/failure runs the real draw. Normal live checksum `0xd3bee66eb0f86325` matches offline; magenta-texture live control `0x7da76a5755f46b25` matches offline and changes Present samples (35,31,32)->(35,0,32); no-control magenta run logs mismatch/fallback and does not skip. ABI 1 at the time; helper now ABI 3 (ABI 2 CPU-readback fallback); CPU readback + upload, not shared texture or state translation; one draw | `docs/benchmarks/2026-12-07-translation-game-live-render.*`; T-098/T-100 |
| Live render review | Accepted as experimental one-draw live Vulkan snapshot replay, no Critical/High. M1 checksum gate, M2 live/fallback markers, M3 cleanup false-negative/helper check fixed; ABI/absolute path/size caps/catch-all/latency/provenance/wording addressed. 66 tests; Low T-102 | `docs/reviews/2026-12-07-agent-10-game-live-render.md`; T-100 |
| Live-helper hardening | T-102 centralizes Vulkan cleanup on all post-allocation shared-replay failures, requires an absolute `vultra_live_render.dll` path (filename allowlist, not a signature), retains the module for process lifetime with sticky failure (ADR-054), adds a malformed-manifest DLL test and a bad-ABI sticky-failure regression test, and records `helper_duration_ms` (161.1 ms on the RTX 5060, validation enabled, exact `253801eb...`, 0 mismatched bytes, 9/9 negative/fault cases including unsupported-vertex-format cleanup, archived 33-line helper log with no ERROR/WARN/VUID). The harness unloads its own module; 122 tests. Independent confirmation accepted T-102 as experimental, no Critical/High/Medium; residual failure-path temp cleanup errors are ignored | `docs/benchmarks/2026-12-09-live-shared-t102.*`; `docs/reviews/2026-12-09-agent-10-live-helper-t102-confirmation.md`; T-102 |
| Shared-texture live upload | `VULTRA_LIVE_RENDER_SHARED=1` + helper ABI 3: proxy creates a keyed-mutex D3D11 shared texture, helper imports it as `D3D11_TEXTURE` on the matching LUID and renders the captured draw into it, computes a GPU checksum (`image_checksum.comp`), and the proxy GPU-copies it to the game RTV (`replace-shared-upload`/`replace-skip`). ABI 3 reads back only 16 checksum bytes, not the full frame. Normal GPU checksum `253801eb904e01153e44ac6396e10102` matches the CPU reduction of `rtv_after.bin`; magenta control `0a4179920aa445ddfc11de1171c3b61d` reaches Present; magenta without control logs GPU mismatch/fallback and does not upload. One 1920x1080 RGBA8 same-adapter draw; literal zero-readback still needs T-107 | `docs/benchmarks/2026-12-07-translation-game-live-gpu-checksum.*`; T-105 |
| GPU-side checksum reduction | Helper ABI 3 (`VultraLiveRenderSharedGpu`) copies the internal render to a device-local buffer, runs `image_checksum.comp` (four 32-bit sums over per-pixel hashes), and reads back 16 bytes; proxy computes the same reduction over `rtv_after.bin`. Normal match exact; magenta control reaches Present; gate fallback preserved. No full-frame CPU readback in the ABI-3 path; the ABI-2 fallback still reads back, and 16-byte gate readback remains. T-109 ABI 6 additionally skips the live VB/IB/CB host uploads; the 64-byte texture upload and persistent residency remain. Literal zero-readback is approved for implementation as T-107a by ADR-060 (post-draw conditional overwrite); T-107b covers live GPU resource residency (`docs/T107_ZERO_READBACK.md`; T-108/T-109) | `docs/benchmarks/2026-12-07-translation-game-live-gpu-checksum.*`; T-105 |
| GPU-shared pre-draw RTV | ABI 5 `VultraLiveRenderSharedFlaggedLiveBefore` plus opt-in `VULTRA_LIVE_RENDER_LIVE_BEFORE=1`. The proxy copies the game RTV into a keyed-mutex shared NT-handle texture (acquire 0/release 1), waits for the D3D11 queue, and the helper imports it (UNORM/SRGB; creation layout UNDEFINED, first oldLayout GENERAL) and copies it GPU-to-GPU; the 8 MB `rtv_before` host upload is skipped when this succeeds. In-game 20MTD draw 1: `postdraw-live-before=applied`, flag=1, target exactly matched `rtv_after.bin`; ABI 4 host-upload fallback remains only when ABI 5 is unavailable; an ABI 5 call failure fails closed. |
| GPU-shared live VB/IB/CB bundle | ABI 6 `VultraLiveRenderSharedFlaggedLiveResources` plus opt-in `VULTRA_LIVE_RENDER_LIVE_RESOURCES=1` (used with postdraw and live-before). The proxy reads the live IA VB/IB and VS CB0-2, buffer-to-buffer copies them into a raw-view D3D11 buffer, compute-packs the bytes into a keyed-mutex shared R8_UINT texture, and the helper imports it and copies it into one device buffer bound at byte offsets. In-game 20MTD draw 1: `postdraw-live-resources=prepared/applied`, `postdraw-live-before=applied`, flag=1, target exact, 0 validation errors; the VB/IB/CB host uploads are skipped. The earlier shared-buffer bundle (`CreateBuffer` `E_INVALIDARG`) and direct buffer-to-texture copy (zeros; D3D11 requires same-type resources) were replaced by the compute pack. Review fixes: the imported source images transition from `VK_IMAGE_LAYOUT_GENERAL` (D3D11 implied layout) while creation keeps `UNDEFINED`; the 64-bit pack layout rejects over-limit bundles (`too-large`) with a boundary unit test; CS class instances and predication are restored; packing is gated on ABI 6; live IA stride/offset/index format must match the capture (zero offsets). Test-only `VULTRA_LIVE_RENDER_LIVE_RESOURCES_POISON=1` flips the first used index and produces flag=0 with the target intact. ABI 6 failure fails closed; ABI 5 live-before is used when the bundle or ABI 6 export is unavailable. The 64-byte texture upload, disk read/host vectors and host-visible upload buffers remain; the pack performs a full queue wait per prepared draw. The third increment keeps the pack shader, params, raw-view buffer/SRV and shared texture/UAV/keyed mutex/resource/handle in a process-persistent cache reused while the layout matches; a same-prepare self-test logs `cache-miss`/`cache-hit`, `hits=1 misses=1`, flag=1 and exact target, and draw 4 (same shader pair, different arguments; `rtv_before`=`rtv_after`) also passes. The helper still creates a Vulkan instance/device/pipeline per call; cross-frame cache hits are not exercised because the replacement fires once per process. Aperture now has live 4x MSAA sRGB capture, a KMT shared-handle preflight and a verified one-draw sprite overwrite (T-135); Lethal Company remains blocked by BC3/mips. A cache review found H1 (a skipped/failed ABI 6 consumption could leave the key at 1); fixes gate packing on live-before, invalidate the cache on helper/acquire/queue failure, and return an owning bundle with AddRef'd texture/resource and a duplicated handle. The cache is process-lifetime retained and a poison-second self-test proves the hit path refreshes contents. One game/draw/UNORM/RTX 5060; no GPU-handle-leak measurement. 142 tests; cache re-review accepted experimental retention. The fourth increment adds a separate per-frame draw ordinal reset by a named event signalled in D3D11/DXGI Present; draw hooks consume it before replacement matching, while the global ordinal remains for logging/capture. A unit test passes (143 tests). The 20MTD draw log has 12 frame segments, 11 consumed resets and 12 frame-1 candidates; the exact captured Unity tuple (`start=6/base=768`) occurs once and the single prepare is first-segment-only. The Unity pair recurs at frame ordinal 0 in later segments with advancing `start/base`; the later frame-1 candidates are the invariant depth-background draw (`0x9d5a.../0xd8e9...`) and are skipped. Cross-frame cache hits/repeated handle imports remain unexercised until a specialized live depth-background or Aperture/MSAA wrapper exists. The fifth increment adds a test-only live depth-target preflight: direct NT-handle shared depth creation fails with `E_INVALIDARG`; legacy `D3D11_RESOURCE_MISC_SHARED`/KMT succeeds on one RTX 5060/NVIDIA run (not strictly runtime-validated; no AMD/Intel/WARP), and the helper probe imports/binds the KMT depth as `VK_FORMAT_D32_SFLOAT_S8_UINT` on a fresh validation-disabled device (import/bind only; no transition/copy/content/stencil/render check). The recurring depth draw matched per frame: 10 prepared, 9 observed KMT imports, 9 error lines, 0 observed failures in the import-only run; the later transition/copy run reached 2 prepares and 2 observed KMT transition/copies with validation enabled, 0 failures. The 10th import-only probe outcome is unknown. The sixth increment wires ABI 7 `VultraLiveRenderSharedFlaggedLiveDepth` and the opt-in post-draw path: shared color/before/flag plus the KMT depth are imported, the depth is transitioned/copied, the 20MTD depth draw is rendered with the captured invariant BC3/3VB/IB/4CB data, and the GPU flag gates the existing post-draw overwrite; the real draw still runs. Clean-build in-game run: 11 frames, 8 depth draws reached, 8 prepared/applied, 8 `flag=1`, 8 `postdraw-applied`, 0 helper/depth failures, 0 Vulkan validation errors; a wrong-checksum control reached 7 draws with 7 `flag=0`/`postdraw-flag=0` and 0 `flag=1`, so the shader discarded the overwrite. At the sixth increment the live 3VB/4CB bundle and cross-frame depth cache were not yet wired; the seventh increment adds them, while reverse sync, a positive automated ABI 8 harness test and visual/frame-capture comparison remain; the ABI 7 slice's re-review accepted experimental retention for the tested adapter. The depth bundle layout (3 VBs/IB/4 CBs) is unit-tested, including boundaries; 144 tests. Limits: D32S8-only, single-sample, 1 mip/1 array, 1920x1080, no keyed mutex/reverse sync, borrowed KMT handle released after the probe, ~16.6 MB copy plus Vulkan instance/device per matched frame, captured invariant geometry, one RTX 5060/NVIDIA adapter, no D3D11 debug layer, no GPU handle-leak measurement, no positive automated ABI 7 harness test. Process-global/multi-context/multi-swapchain and Present2 limits, event-failure fallback and narrow test coverage are documented; evidence/claims corrected and the fourth increment's re-review accepted experimental retention. Fifth-increment review fixes are applied (borrowed KMT handle, no `CloseHandle`; acceptance claim corrected; distinct errors; scoped claims/wording/limits; layout boundaries; probe format-query guard); re-review accepted experimental retention, with the copy-probe M1/M2 fixes applied in the sixth increment. ABI 7 moves the proxy cap and stale/bad-ABI fixtures to 7. It remains experimental. The seventh increment adds ABI 8 `VultraLiveRenderSharedFlaggedLiveDepthResourcesStrided` plus opt-in `VULTRA_LIVE_RENDER_LIVE_DEPTH_RESOURCES=1`: live IA VB0-2/IB/VS CB0-3 are packed into a dedicated shared bundle cache and bound at the depth layout offsets, and the legacy shared depth texture/KMT handle is cached across frames. Default run: 8/8 flag=1, depth cache 7 hits/1 miss, 0 validation errors. Live-bundle run: 8/8 resources prepared, pack cache 7 hits, 8/8 flag=0 because live CB0/CB2 differ from the captured frame (VB/IB/CB1/CB3 identical), so the captured `rtv_after` checksum is stale and the shader correctly refuses the overwrite. The default remains the accepted ABI 7 captured replay; a live reference gate is next. 144 tests; review requested. The eighth increment adds the ABI 9 reference gate: after the real draw, a shared copy of the real RTV is imported and the helper render is compared against it on the GPU with `image_flag_compare.comp`. Clean-build run: 12 frames, 9 gate runs, 9 applied, 9 `flag=0`, 0 failures, 9 validation enabled+messenger lines, 0 errors. The gate is fail-closed but the live-bundle render does not yet match the real RTV; the likely mismatch is the PS SRV/BC3 texture or uncovered pipeline state. Next: log both sum sets and add a test-only pixel diff, then a positive `flag=1` run. The ninth increment fixes the flag log (stale read after releasing the keyed mutex) and adds a test-only 16-byte sum/flag readback. Clean-build positive run: 11 frames, 8 gate runs, 8 deferred/applied, 8 helper `flag_result=1`, 8 reference `flag=1`, 8 `postdraw-flag=1`, 0 failures, 8 validation lines, 0 errors; sums identical. First positive ABI 9 live-depth replacement for the tested draw/adapter; still opt-in (always-on four-sum equality; test-only pixel diff byte-exact, no positive control, no second game/AMD/Intel/WARP or handle-leak measurement). | `docs/benchmarks/2026-12-10-t109-live-resources/`; `docs/benchmarks/2026-12-10-t109-live-cache/`; `docs/benchmarks/2026-12-10-t109-perframe/`; `docs/benchmarks/2026-12-10-t109-depth-bundle/`; `docs/benchmarks/2026-12-10-t109-depth-reference/`; `docs/benchmarks/2026-12-10-t109-depth-positive/`; T-109 |
| GPU flag / post-draw overwrite | Helper ABI 4 adds `VultraLiveRenderSharedFlagged` and `image_flag.comp`: the GPU compares the four reduction sums with the expected checksum and writes 1/0 into a shared 1x1 `R8_UINT` texture. Opt-in `VULTRA_LIVE_RENDER_POSTDRAW=1` runs the real `DrawIndexed`, then a fullscreen D3D11 pass samples the flag and overwrites the RTV or discards; the pre-draw checksum gate remains the default. Flag harness: correct=1, wrong=0, `mismatched_bytes=0`, validation clean, plus flagged negative cases. Poison controls prove flag=1 overwrite (exact snapshot) and flag=0 discard (all 2,073,600 pixels remain poison). The post-draw RTV format is validated against the capture and the helper now supports UNORM/SRGB shared color; an sRGB-encoded harness target matches exactly, but a real sRGB proxy target is untested (Lethal Company uses BC3/mips the generic path does not support). The color texture has render-target bind flags, the helper receives the D3D adapter LUID, and shader class instances/GS/HS/DS/predication/viewports are restored. Only DrawIndexed; review fixes applied and re-review accepted as experimental; low control fixes applied | `docs/benchmarks/2026-12-10-t108-postdraw-flag/`; `docs/reviews/2026-12-10-agent-10-t108-postdraw.md`; T-108 |
| Live-shared harness | `--translation-live-shared --draw-capture-dir <dir> --gpus <dxgi-index>` creates a typeless keyed-mutex D3D11 texture, calls ABI 3, acquires key 1, reads the shared allocation back, compares it byte-for-byte with `rtv_after.bin`, checks the helper GPU checksum against the CPU reduction, and rejects invalid capture/format/extent/handle/LUID inputs plus a real keyed-mutex timeout and cross-adapter LUID. Records the Vulkan GPU and validation state; `--validation` is propagated. Exact on RTX 5060, RTX 3050 and AMD iGPU; magenta mismatch detected; query/device-loss injection out of scope | `docs/benchmarks/2026-12-07-live-shared-harness.*`; T-106 |
| D3D11/Vulkan shared texture probe | `--bridge-d3d11-texture` creates a D3D11 `Texture2D` with an NT shared handle and keyed mutex, imports it into Vulkan as `D3D11_TEXTURE`, clears it on Vulkan, and reads the same allocation back through D3D11 staging. Byte-exact on RTX 5060, RTX 3050 and AMD Radeon iGPU (`mismatched_pixels=0`); keyed mutex and dedicated import supported. T-104 makes the keyed-mutex extension an explicit device opt-in, poisons and verifies the allocation before the Vulkan clear, requests the D3D11 debug layer when validation is enabled (with fallback), keeps the final layout at `TRANSFER_DST_OPTIMAL`, and moves LUID/comparison helpers into tests. All three GPU runs report `poisoned=true, poison_verified=true`, debug enabled, 0 mismatches; 126 tests. Independent review accepted as experimental, no Critical/High/Medium; D3D11 info-queue counts/first error are recorded; residual code-inspected fallbacks. The same import path is used by the T-103 shared upload | `docs/benchmarks/2026-12-09-d3d11-texture-share-t104-gpu*.json`; `docs/reviews/2026-12-09-agent-10-shared-texture-t104.md`; T-104 |
| DXGI adapter enumeration | Four adapters enumerated with vendor/device IDs, LUIDs, VRAM and software/remote flags; no device creation | `docs/benchmarks/2026-12-06-translation-adapters.json`; `--translation-adapters` |
| Pass-through review fixes | `InitOnce` proxy init, exclusive/reparse-checked staging, checked cleanup, strict `S_OK` present, static-CRT proxy, actual System32 path | `docs/reviews/2026-12-06-agent-10-pass-through.md` |
| Feature-level probe | D3D11 hardware 11_1, D3D12 max 12_2, OpenGL 4.6.0 NVIDIA 621.47 on RTX 5060; contexts/devices released; no rendering | `docs/benchmarks/2026-12-06-translation-features.json`; `--translation-features` |
| Distributed presentation | Distributed render composed and presented through a Win32 Vulkan swapchain on RTX 5060; readback exact; validation-clean; single-GPU fallback validated | `docs/benchmarks/2026-12-06-present-distributed.json`; `--present-distributed` |
| Continuous presentation loop | 60 frames at a 30 fps target (27.0 measured), all readback-validated, 2 explicit recreations; 60 fps 640x360 sample (52.5 fps, 52-60 variance); resize diagnostics and single-GPU fallback validated | `docs/benchmarks/2026-12-06-present-loop*.json`; `--present-loop` |

## What exists now

| Component | State | Notes |
|---|---|---|
| Persistent project docs | Complete for this milestone | Root documents + research + reviews + archived reports |
| CMake/Ninja build | Working | MSVC, warnings-as-errors, Vulkan SDK shader tools |
| Dynamic Vulkan bootstrap | Working | Loader/ICD discovery, explicit diagnostics |
| GPU enumeration | Working | Vendor/device/memory/queues/groups/PCI/UUID/features |
| Compute benchmark | Working | Integer-deterministic, FNV-1a + element-wise 32-bit validation |
| Render benchmark | Working | Offscreen graphics pipeline, SFR row tiles, zero-pixel tolerance |
| Multi-GPU execution | Working (MVP) | One logical device per GPU, calibrated weights; skipped requested-distributed runs are not marked validated |
| Scheduler | Working (MVP) | Calibrated compute weights, min tile rows, largest remainder |
| CPU readback/composition | Working | Host-cached staging; compose included in wall time |
| Launcher UI | Working (MVP) | Win32 + Direct2D; Dashboard/Benchmark/Library/Settings/About; persisted per-device GPU selection |
| Game library | Manual only | File picker adds an `.exe`; launches it unmodified |
| JSON/config/paths/logging | Working | Schema-2 reports, configure-time build ID, unit-tested; per-user data under `%LOCALAPPDATA%\Vultra` |
| Unit tests | Working | 146 cases; CTest integration; still thin around CLI/launcher parsing |
| Translation layers | Research + read-only probes + hardened pass-through skeleton + opt-in feature levels | `--translation-probe` reports runtime availability; `--translation-adapters` enumerates DXGI adapters; `--translation-features` creates D3D11/D3D12/OpenGL devices and reports levels; `--translation-passthrough` validates opt-in D3D11 device forwarding; `--translation-present` validates a windowed clear/readback/present path; `--translation-sample` validates runtime HLSL compile, a vertex/pixel pipeline, a fullscreen draw, readback within one UNORM step and present through direct and proxied paths; `--translation-swapchain` validates that the proxy wraps the D3D11 swapchain and counts presents and resizes; `--translation-present1` validates the same sequence through `IDXGISwapChain1::Present1`; `--translation-dxgi-factory` validates `CreateSwapChainForHwnd` through the staged DXGI factory proxy; `--translation-app-capture` runs a separate standalone D3D11 app with the staged proxies and validates its captured Present frames; `--translation-game-capture` does the same for an unmodified game executable supplied with `--game-exe`; R.E.P.O. was captured. `--translation-game-shaders` wraps the game's `ID3D11Device` and inventories successful `Create*Shader` DXBC (eight games across Unity, GameMaker and Source 2); `--translation-game-shader` uses one captured game DXBC VS/PS pair as the D3D11 reference and renders hand-translated GLSL/SPIR-V versions on Vulkan; `--translation-shader` compiles the synthetic app's captured HLSL to SPIR-V and compares it to the D3D11 reference; `--translation-render-present` presents that translated frame and validates the swapchain readback. The proxy uses `InitOnce` init, exclusive staging and static CRT. No game draw replacement, command interception or DLL installation; one game VS/PS pair is translated with a harness draw, but no game frame or compatibility claim |
| Vultra Bridge | Experimental probes only | `--bridge-transfer --bridge-same-device` validates same-device Win32 import; `--bridge-host` measures host staging; `--bridge-host-memory` measures shared host memory; `--bridge-peer-d3d12` measures D3D12 cross-adapter sharing; `--bridge-d3d11-texture` validates same-adapter D3D11/Vulkan Texture2D sharing; `--bridge-peer-vram` reports CUDA peer access. No true peer-VRAM path or production Bridge. |
| VGIR/compiler/overlay/SDK | VGIR MVP only; external DXBC interface | `--translation-vgir` builds a single-captured-draw dependency graph; `vultra_dxbc_spirv` wraps a checked external vkd3d-compiler/dxbc_compiler/dxbc-spirv with no backend installed here. No frame graph, automatic pipeline recompilation, bundled translator, compiler pipeline, overlay or SDK |

## Development environment

- Windows 11 Pro 10.0.26300, AMD Ryzen 9 7900X.
- NVIDIA RTX 5060 (PCI 0000:01:00.0) + RTX 3050 (PCI 0000:05:00.0), driver
  621.47.0.0, Vulkan 1.4.357; separate device groups.
- AMD Radeon(TM) Graphics integrated GPU, driver 2.0.353, Vulkan 1.4.315; no
  PCI/UUID exposed; third independent device group.
- Visual Studio 18 Community (MSVC 19.52), Windows SDK 10.0.26100.
- CMake/Ninja bundled with Visual Studio; Vulkan SDK 1.4.363.0.
- No system-registered Vulkan loader. Vultra locates the loader and ICD shipped
  in the NVIDIA DriverStore for its own process only; no system changes.

## Multi-agent execution notes

- Agent 2 (graphics research) completed
  `docs/research/MULTIGPU_RESEARCH.md` (425 lines, 49 references).
- Agent 3 (translation research) completed
  `docs/research/TRANSLATION_INTEGRATION.md` (400 lines, 40 references).
- Agent 1 implemented the runtime, benchmarks, scheduler, launcher and tests.
- Agent 10 completed five review passes for the benchmark/launcher milestone
  and accepted it as experimental. The Bridge transfer probe was reviewed
  separately: T-036 rejected the initial invalid cross-device `OPAQUE_WIN32`
  probe, and T-038 conditionally accepted the corrected same-device probe.
  Findings are summarized in `docs/reviews/`; fixes are tracked in `TASKS.md`
  and `KNOWN_ISSUES.md`.
- Remaining Low/documentation items were corrected after the fifth pass. This
  is experimental acceptance, not production approval.
- Agent 10 reviewed the translation probes separately: T-047 was conditionally
  accepted and T-053 verified the fixes; T-048/T-050 were conditionally
  accepted and T-055 verified the fixes; T-051 was accepted read-only with Low
  fixes. These are experimental probes, not production approval.
- No subagent result is claimed unless the subagent actually returned it.

## Honest limitations

- Multi-GPU end-to-end performance is slower than single-GPU on this machine:
  the secondary GPU's current PCIe link makes readback dominant. Recorded 4K
  wall-clock speedups are 0.24x/0.61x in the original run and 0.21x/0.52x in
  the final schema-2 rerun; the GPU phase was only modestly faster in that run.
  The launcher quick run recorded 0.46x/0.88x, again showing small-workload
  variance. The owner reports an external link/hardware fix is pending.
- The transfer paths are host staging (ADR-020) and shared host memory
  (ADR-021), not the production Vultra Bridge. `OPAQUE_WIN32` handles are
  same-physical-device only; the probe validates same-device export/import on
  all three GPUs. Both cross-device paths verify exact content, but both still
  traverse host memory and are not peer-to-peer. D3D12 cross-adapter sharing is
  measured (T-042) but is system-memory-backed. CUDA reports no peer access on
  this machine (T-045), so a true peer-VRAM path remains unavailable.
- Distributed presentation is one synchronous frame: the host-composed pixels
  are uploaded, blitted into a Win32 Vulkan swapchain and presented once. The
  continuous loop (T-060) presents a deterministically animated base frame at a
  target FPS with swapchain recreation and per-frame readback, but it is still a
  synthetic probe, not a game presentation loop. Work time and paced time are
  reported separately; average work is ~0.9-6.3 ms, while pacing, scheduling and
  occasional readback spikes dominate, so a 60 fps target at 640x360 measured
  52.5 fps in the archived sample (about 52-60 fps across runs). Resized frames
  are reported as
  unvalidated because the swapchain extent differs from the base frame.
  `--validation` controls Vulkan API layers; readback validation is always
  attempted when supported. The window is a probe window, not a game window.
  The loop falls back to a single-GPU base frame if distributed validation
  fails.
- The shader-driven sample (T-063) compiles HLSL at runtime with `D3DCompile`,
  draws a fullscreen triangle and verifies the backbuffer within one UNORM step
  through direct and proxied D3D11 paths. It proves the proxy forwards creation
  to a real device on which a render pipeline works, but it is still
  pass-through: no game shader is translated, no game swapchain is intercepted,
  and no game process is involved. The separate T-065 probe wraps only the
  swapchain created by the D3D11 entry point.
- T-079 adds a game-only `ID3D11Device` wrapper in the staged `d3d11.dll`
  proxy. It records successful `CreateVertexShader`/`CreatePixelShader`/...
  bytecode when `VULTRA_DXBC_CAPTURE_DIR` is set, then forwards the original
  call. Eight games produced validated hash-checked inventories scoped to the
  capture window; R.E.P.O. alone produced 110 creations / 77 distinct DXBC blobs (164108 call-summed /
  135496 unique bytes). This is an inventory, not translation: no game DXBC was
  decompiled, recompiled or rendered through Vulkan. A game that queries
  `ID3D11Device1`+ after creation and uses that interface bypasses the wrapper;
  `IDXGISwapChain::GetDevice` and the real immediate context's `GetDevice` also
  hand out the real device.
- T-080 adds `--translation-render-present`: the one synthetic scene's SPIR-V
  render is presented through the existing Vulkan presenter and the swapchain
  readback is compared to the D3D11 reference. The scene and shaders are still
  the standalone app's, not a game's, and the D3D11 draw is not replaced
  in-process. The BGRA readback checksum equality is reported by
  `present_reference_checksum_match`; other swapchain formats do not have that
  equality.
- T-083 validates every DXBC manifest entry against the file size and recomputed
  hash, reports call-summed versus unique bytes, and lets shader mode succeed on
  a complete inventory even when the game renders a static loading screen or
  never presents through the wrapped swapchain (`frame_capture_ok` is separate).
  A post-run sweep terminates same-directory processes created by the run so a
  Steam/launcher relaunch cannot outlive the harness.
- T-086/T-088 add `--translation-game-shader`: the D3D11 reference app loads a
  captured game DXBC vertex/pixel pair, uses POSITION/COLOR and identity
  CB0/CB1, and draws a 256x256 fullscreen triangle. Vulkan renders the same
  triangle with `game_matrix.vert` + `game_passthrough.frag`. The pair is
  20 Minutes Till Dawn `shader_2_vs.dxbc` (636 bytes,
  `0x9a2a922d7dd90590`) + `shader_3_ps.dxbc` (244 bytes,
  `0x391092b7a0b9817f`); the comparison is exact (`max_delta=0`). A
  halved-triangle VS control changes the reference. This translates one real
  VS/PS pair with identity matrices and a harness-controlled draw;
  resources/pipeline state are not translated, the game draw is not replaced,
  and the captured DXBC is supplied externally and not embedded.
- Real-game draw replay is offline: the proxy captures one draw and its
  before/after RTV, then a separate `vultra_bench` process replays it through
  Vulkan. The replay path itself does not skip or substitute the game draw. The
  accepted evidence is one immediate-context `DrawIndexed` from 20 Minutes Till
  Dawn's menu at 1920x1080. The captured output is a uniform full-screen fade;
  the exact match proves the VS/UBO path, texture sampling, fragment output and
  full-screen coverage. Because the texture is uniform and the effective alpha
  is 1.0, filtering, the blend equation and Y orientation are bound but not
  independently observable. The texture- and UBO-perturbation controls prove
  those resources are consumed.
- In-process replacement (T-092) is **precomputed-output substitution**: the
  proxy verifies the draw signature and a single Texture2D mip-0/slice-0
  1-mip/1-array full-target RTV, uploads the validated `rtv_after.bin`, and
  skips one immediate-context draw. It is not live Vulkan rendering inside the
  game, not D3D11 state translation and not GPU interop. Only one
  single-sample, full-target RGBA8 draw is replaced; depth/MSAA/BC/mips,
  multiple targets, instancing, indirect draws, non-full-target scissors, other
  games and a Vultra-presented frame remain unimplemented. The normal
  next-Present comparison is non-diagnostic because the game's own fade is
  identical and differences are confined to a post-draw spinner. Diagnostic
  evidence is the magenta wrong-output control and a distinct-image probe
  (cyan top/magenta bottom, 99.55% Present match, 9,373 spinner pixels).
- Live in-process Vulkan replacement (T-098) loads `vultra_live_render.dll`
  into the game process when `VULTRA_LIVE_RENDER=1`; the helper creates a Vulkan
  device, renders the captured snapshot (not the game's current draw state),
  and returns pixels. The proxy gates the live checksum against the captured
  RTV, uploads through a D3D11 staging texture and skips only on success; a live
  mismatch or load/render failure runs the real draw. This is CPU readback +
  D3D11 upload, **not** shared-texture/GPU interop or live state translation,
  and still covers one immediate single-sample full-target draw. The helper DLL
  and proxy both use the static VC runtime.
- The replay now also covers a resolved 4x MSAA POSITION/COLOR draw, a visible
  BC1/sRGB sprite with a 9-mip chain and PS CB0, a depth-tested 20MTD draw
  with a D32_FLOAT_S8X24 attachment, a BC3 12-mip chain, four VS CBs and three
  vertex streams, an additional-SRV UI text draw sampling an A8 atlas plus
  an RGBA8 texture, a six-VS-CB ATLYSS character preview with varied D16 depth,
  and a seeded stencil-state probe using the captured EQUAL/ZERO state. The
  D3D11 capture path also verifies a synthetic nonzero uniform stencil readback
  (`--stencil-readback-probe`) and a synthetic 2/3/4-target MRT capture/replay
  (`--mrt` + `--translation-mrt-replay`). Still not covered: per-sample MSAA
  rasterization, a game-authored stencil change, real-game MRT/G-buffer draws,
  per-slot blending, real-game instancing and indirect draws and varied D32
  depth. T-095 adds an opt-in deferred-context capture path with per-vtable
  originals, constant-buffer staging, full blend state and
  `FinishCommandList`/`ExecuteCommandList` association, validated with the
  synthetic deferred probe; independent review accepted it as experimental and
  closed the two Medium findings (patch serialization/fast path, recorder
  lifetime). It captures only vertex-buffer slot 0, does not capture deferred
  instanced/indirect draws or depth resources, and has no real-game or
  Vulkan-replay evidence (`docs/DEFERRED_CAPTURE.md`, K-062,
  `docs/reviews/2026-12-09-agent-10-deferred-context-t095.md`).
- The proxy re-patches `Draw`/`DrawIndexed` vtable entries at state-binding
  calls because the D3D11 runtime or an overlay restores them after install.
  The re-patch chains to the current entry and is required for interception.
  Original pointers are stored per patched vtable and resolved from each
  context's live vtable, so immediate and deferred contexts cannot consume each
  other's pointers (review H1). Deferred contexts are instrumented from
  `VultraDevice::CreateDeferredContext`; deferred full capture is opt-in and
  synthetic-validated. This is validated on the installed Windows/NVIDIA
  runtime only.
- Swapchain interception is limited to the `IDXGISwapChain` returned by
  `D3D11CreateDeviceAndSwapChain` through the staged proxy. The wrapper
  implements `IDXGISwapChain` and `IDXGISwapChain1`, so `Present` and `Present1`
  are counted. `QueryInterface` for newer interfaces (`IDXGISwapChain2`/3/4)
  forwards to the real object, so all methods called through them —
  `ResizeBuffers`, `GetLastPresentCount`, etc. — bypass the counters and have a
  different COM identity. Swapchains created directly through `dxgi.dll`
  factories are not intercepted, and the proxy must stay loaded while a wrapper
  exists. The probes validate the D3D11 path only.
- Eight games have been run through the opt-in shader-inventory probe with
  app-local proxies (R.E.P.O., 20 Minutes Till Dawn, ENA: Dream BBQ, Schedule I,
  Subnautica, Subnautica: Below Zero, DELTARUNE, Aperture Desk Job); the launcher
  itself still adds profiles and launches executables unmodified, with no
  injection, hooking or translation. The capture is structural/inventory only,
  not a translation or compatibility result, and no DRM/anti-cheat bypass is
  involved. Fallout 4, Dying Light, Generation Zero and Turbo Overkill produced
  no inventory under direct launch.
- The read-only translation probe reports DLL availability/versions/entry
  points; `--translation-adapters` separately enumerates DXGI adapters without
  device creation; `--translation-features` is the separate opt-in mode that
  deliberately creates D3D11/D3D12/OpenGL devices and reports feature levels.
  The read-only probe's `success` field means it completed, not that every API
  is present; inspect `all_available` and each `apis[].available` field.
- The T-048 probe creates a D3D11 device through a temporary proxy copy; T-050
  adds a 256x256 windowed swapchain, clears it, reads it back and presents once.
  Neither probe touches another process, and only D3D11 device-creation exports
  are forwarded. Clear/readback/present run on the real D3D11 objects. No game,
  shader translation or command interception is involved. The proxy is not a
  drop-in `d3d11.dll`; `D3D11CreateDeviceForD3D12` is not exported and
  `D3D11On12CreateDevice` is wrapped but untested. The wrapper implements the
  base `ID3D11Device`; `QueryInterface` for `ID3D11Device1`+ returns the real
  device, so a game using that interface bypasses DXBC capture.
- The opt-in feature probe deliberately creates a D3D11 device, a D3D12 device
  and an OpenGL context. It reports the default adapter's feature levels and
  OpenGL strings, not per-GPU levels, and it does not render. It must not be
  run against a game process.
- Cross-vendor is validated only in the quick 3-GPU run; discrete AMD/Intel,
  4K cross-vendor, eGPU, hybrid and identical-SLI configurations are untested.
- Windows GPU enumeration order can change between runs; benchmarks sort selected
  GPUs by PCI address so the reference and scheduler weights stay stable. The
  archived reports record the reference GPU by name.
- The launcher has no automated UI test; verification is manual screenshots and
  log inspection. The Dashboard quick button and the Benchmark-page full-suite
  button were both exercised end-to-end (child started, report reloaded, exact
  validation). The latest `benchmark-*.json` and `bridge-host-*.json` reports
  are auto-loaded.
- Build IDs are generated at CMake configure time; direct Ninja builds without
  reconfiguring can carry the previous ID (K-021).
- Profile environment variables are stored but not applied when launching games
  (K-022).
- The benchmark planner still models compute throughput only; the T-016
  transfer-aware model is not wired in yet (T-016a).
- The compute workload is synthetic; it is not a game-performance predictor.
