# Agent 10 review - D3D11/Vulkan shared Texture2D probe (T-101)

- Date: 2026-12-07
- Reviewer: Agent 10 (independent security, compatibility and review)
- Reviewed state: `38cead8` ("Archive D3D11/Vulkan shared texture evidence");
  implementation commit `59560c0` ("Add D3D11/Vulkan shared texture probe").
- Scope reviewed: `src/benchmark/d3d11_texture_share.cpp`,
  `src/include/vultra/benchmark/d3d11_texture_share.hpp`,
  `src/cli/main.cpp` (`--bridge-d3d11-texture`), `src/vulkan/instance.cpp`
  (`DeviceExtensionsFor`), `src/include/vultra/vulkan/loader.hpp`
  (`vkCmdClearColorImage`), `tests/vultra_tests.cpp`, `CMakeLists.txt`, and the
  archived evidence in `docs/benchmarks/2026-12-07-d3d11-vulkan-shared-texture.*`.
- Verdict: **accept as an experimental same-adapter probe. No Critical or High
  findings.** The core claim is independently reproduced: Vulkan clears an
  imported D3D11 NT-shared `Texture2D` allocation and D3D11 reads exactly that
  clear through staging on the RTX 5060, RTX 3050 and AMD Radeon iGPU, with
  `VK_KHR_win32_keyed_mutex` and a dedicated import. This is **not** live
  integration, **not** cross-GPU sharing and **not** a presentation path. The
  live renderer still uses CPU readback and a D3D11 staging upload; T-103 has
  not removed that path.

I did not modify any implementation file. The working tree contained unrelated
concurrent documentation edits (`HANDOFF.md`, `PROJECT_STATE.md`, `README.md`,
`docs/research/MULTIGPU_RESEARCH.md`) while this review ran, so the local build
string was `38cead80476f-dirty`; none of the files under review was modified.
The only file this review adds is this document.

## What the probe does and does not prove

The probe is a genuine same-allocation round trip:

1. D3D11 creates a 1024x1024 `DXGI_FORMAT_R8G8B8A8_UNORM` `Texture2D` with
   `D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE`,
   `D3D11_RESOURCE_MISC_SHARED_NTHANDLE` and, when the Vulkan device exposes
   `VK_KHR_win32_keyed_mutex`, `D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX`.
2. `IDXGIResource1::CreateSharedHandle` produces an unnamed NT handle.
3. Vulkan matches the physical device to the DXGI adapter by LUID, queries
   `vkGetPhysicalDeviceImageFormatProperties2` for the D3D11 handle type,
   imports the NT handle with `VkImportMemoryWin32HandleInfoKHR`, uses a
   `VkMemoryDedicatedAllocateInfo`, binds the image and closes the handle.
4. Vulkan records a `vkCmdClearColorImage` of `(17,34,51,255)` in a single
   one-time submit that acquires keyed-mutex key 0 and releases key 1.
5. D3D11 acquires key 1, `CopyResource`s the shared texture to a staging
   texture, maps it, compares all 1,048,576 pixels, unmaps and releases key 0.
6. The image is destroyed before its memory, the command buffer is freed after
   `vkDeviceWaitIdle`, D3D11 objects are released, and the module is freed last.

The evidence supports the claim that **Vulkan wrote the shared allocation and
D3D11 observed the write**: the only writer in the flow is Vulkan's clear, and a
fresh D3D11 texture matching 1,048,576 pixels of an exact 4-channel value is
effectively conclusive. It does **not** prove:

- a Vulkan render pass / graphics pipeline can render into the imported image
  (the probe uses a transfer clear, not an attachment draw);
- repeated per-frame acquire/release cycles, resize/RTV recreation or long
  lifetimes;
- a GPU-side copy from the shared texture to the game's non-shared RTV;
- the actual game RTV format (the probe uses RGBA8 UNORM only; a live path may
  need BGRA8/sRGB);
- D3D11-write to Vulkan-read visibility (the probe tests only the direction the
  live helper needs);
- cross-GPU sharing, presentation or zero-copy. The NT handle is same-adapter
  by construction. K-051 and ADR-043 state this correctly.

The probe's own readback is still CPU staging/map; that is appropriate for a
verification probe and is not the zero-readback path T-103 must build.

## Independent verification

### Build and tests

```
powershell -ExecutionPolicy Bypass -File .\scripts\build.ps1 -Configuration Release
  -> success; 49/49 targets, MSVC /W4 /WX; vultra_bench, vultra_tests and
     vultra_live_render rebuilt

.\build\bin\vultra_tests.exe
  -> 67 test(s), 0 failure(s), including d3d11_texture_share_report

<VS>\...\CMake\bin\ctest.exe --test-dir build --output-on-failure
  -> 1/1 passed
```

The build ID in the archived report is `2026-12-07T21:06:42Z 59560c055dc6`,
which matches the implementation commit. My rebuild at `38cead8` passed. The
`-dirty` suffix comes only from the concurrent documentation edits noted above.

### Probe runs

I ran the probe on all three enumerated GPUs, both without and with
`--validation`. Representative validation-enabled results:

| GPU | LUID (Vulkan == DXGI) | Keyed mutex | Importable | Dedicated | Mismatched | Setup ms | Round-trip ms | Exit |
|---|---|---|---|---|---|---|---|---|
| 0 - NVIDIA RTX 5060 | `00000000000104DC` | yes | yes | yes | 0 | 139.02 | 2.47 | 0 |
| 1 - NVIDIA RTX 3050 | `0000000000013D75` | yes | yes | yes | 0 | 125.57 | 3.17 | 0 |
| 2 - AMD Radeon(TM) Graphics | `0000000000016617` | yes | yes | yes | 0 | 40.46 | 3.41 | 0 |

All runs reported `outcome=validated`, `success=true`, `content_match=true`,
`setup_complete=true`, `attempted=true`, `error=""`. The archived report has the
same LUIDs, flags and `mismatched_pixels=0`; its setup/round-trip numbers
(133.96/2.35, 121.68/3.08, 28.50/2.98 ms) differ only by normal timing
variation. The fresh runs used build `38cead80476f-dirty`; the reviewed source
was unchanged.

With `--validation` all three runs printed `Validation: enabled`, the device
extension log listed `VK_KHR_external_memory_win32, VK_KHR_win32_keyed_mutex`,
and no Vulkan validation/VUID message appeared in stdout, stderr or the
benchmark logs. This is stronger than the archived evidence command, which did
not pass `--validation`.

### Negative and error paths

| Case | Result |
|---|---|
| `--gpus 9` (out of range) | exit 2; JSON report written with `outcome=setup-failed`, `error="requested GPU index is not available"`, `attempted=false`, `gpu_index=4294967295` |
| `--bridge-d3d11-texture --bridge-transfer` | exit 2, "--bridge-d3d11-texture cannot be combined with other modes" |
| `--bridge-d3d11-texture --bridge-same-device` | exit 2, same mode-conflict message |
| `--gpus 0,1` | exit 2, "--bridge-d3d11-texture accepts at most one GPU index" |
| `--gpus abc` | exit 2, "invalid --gpus: invalid GPU index 'abc'" |
| `--json <directory>` after a successful probe | exit 2, "Failed to write shared-texture report" |

No residual `vultra_bench` process remained. Every NT handle and Vulkan
image/memory path I inspected either closes/frees on the early return or is
owned by a `ComPtr`/`unique_ptr`. I did not run Application Verifier; the leak
assessment is static plus repeated successful process runs, not a heap/handle
trace.

### JSON and archived evidence

`ConvertFrom-Json` parses the archived file; it has three runs, all with
matching LUID pairs and `mismatched_pixels=0`. Fresh runs match the per-run
schema and values. One evidence caveat: the archived JSON is an aggregate with a
top-level `outcome=validated-all-three-gpus` and a `common` block that the CLI
does not emit. The documented command writes three per-GPU files under `%TEMP%`,
but those raw files are not committed. The aggregate is consistent with my fresh
runs, so the claim stands, but it is not a verbatim tool artifact.

## Code review notes

### Vulkan external-memory import

The import sequence is correct:

- `VkExternalMemoryImageCreateInfo` uses
  `VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT`, matching the NT handle
  rather than the legacy KMT handle.
- `vkGetPhysicalDeviceImageFormatProperties2` is queried with the same format,
  image type, tiling and usage that `vkCreateImage` uses, and the probe requires
  `VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT`
  (`src/benchmark/d3d11_texture_share.cpp:349-388`). The queried format info has
  no extent field; the 1024x1024 extent is validated only by `vkCreateImage`
  succeeding.
- `vkGetMemoryWin32HandlePropertiesKHR` is called after image creation and its
  `memoryTypeBits` is intersected with the image requirements
  (`:416-445`). Device-local memory is preferred, with any compatible type as a
  fallback.
- The dedicated allocation is chained through
  `VkImportMemoryWin32HandleInfoKHR` into `VkMemoryAllocateInfo`, uses the image
  requirements size, and binds at offset 0 (`:447-479`). This satisfies the
  dedicated-only rule used by D3D11 texture handles.
- The NT handle is closed only after successful allocation/bind (`:480`), which
  is valid because Vulkan retains the imported resource; D3D11 keeps its own
  reference through `shared_texture`.

The image is created with `usage = format_info.usage` (the same
TRANSFER_SRC/TRANSFER_DST/COLOR_ATTACHMENT/SAMPLED set that was queried,
`:357-360`, `:404`). That is conservative and matches the D3D11 RTV/SRV bind
flags; the query returning importable on all three GPUs is the relevant
capability proof.

### Synchronization and keyed mutex

The key protocol is correct: D3D11 creates the texture with key 0 initial,
Vulkan acquires key 0 and releases key 1 in the submit, D3D11 acquires key 1,
copies/reads, then releases key 0 (`:537-608`). The Vulkan timeout is 5000 ms;
per the `VK_KHR_win32_keyed_mutex` specification `pAcquireTimeouts` is in
milliseconds, so this matches D3D11's `AcquireSync(1, 5000)`. The
`VkWin32KeyedMutexAcquireReleaseInfoKHR` memory handle is the imported
`VkDeviceMemory`, as required.

`vkDeviceWaitIdle` after the submit (`:564`) makes the Vulkan clear and keyed
mutex release complete before the D3D11 acquire. `CopyResource` + `Flush` +
`Map` on a staging texture then blocks until the D3D11 copy completes; `Map` is
the effective synchronization here. The keyed mutex is held across the copy,
map and compare and released only after unmapping (`:584-608`). This is correct
for the tested path.

If `VK_KHR_win32_keyed_mutex` is absent, the probe creates the D3D11 texture
without the keyed-mutex misc flag and relies on device idle plus the blocking
staging map. That fallback is logically reasonable but **untested**: every GPU
on this machine exposed the extension. The documentation states this limitation
honestly.

### Barriers and layout

The first barrier transitions `UNDEFINED -> TRANSFER_DST_OPTIMAL` with
`TOP_OF_PIPE`/`TRANSFER` and no source access; the clear is legal with
`VK_IMAGE_USAGE_TRANSFER_DST_BIT`. The second barrier moves to `GENERAL` with
`ALL_COMMANDS` and `MEMORY_READ|MEMORY_WRITE` (`:496-522`). This makes the
write visible before the external handoff and is validation-clean. The final
`GENERAL` layout is unnecessary for D3D11 (which has no Vulkan layout state);
it is harmless but a more minimal transition would be `TRANSFER_DST_OPTIMAL`
or no second transition at all. This is a code-hygiene point, not a correctness
defect.

### Object lifetime and destruction order

- VkImage is destroyed before VkDeviceMemory on every path after creation
  (`:423-479`, `:524-531`, `:555-563`, `:610-611`).
- The command buffer is freed after idle or on the failure paths; the command
  pool is owned by `vk::Device`.
- The NT handle is closed exactly once on each reachable path; `D3d11Module`
  frees `d3d11.dll` in its destructor.
- `vk::Device` is a `unique_ptr`; D3D11 objects are `ComPtr`s; the module is
  declared before the D3D11 objects, so it is destroyed after them.
- The D3D11 texture outlives the Vulkan memory free only as long as needed and
  is destroyed at function exit, after the readback.

I found no leak or double-destroy on the reviewed paths. The only unchecked
cleanup calls are `vkDeviceWaitIdle`/`ReleaseSync` return values, covered below.

### D3D11 side

`D3D11CreateDevice` uses the matched `IDXGIAdapter1` with
`D3D_DRIVER_TYPE_UNKNOWN`, feature levels 11_1/11_0/10_1 and BGRA support
(`:272-289`); that is the correct combination for an explicit adapter.
`D3D11_RESOURCE_MISC_SHARED_NTHANDLE` is paired with
`D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX` only when the Vulkan side will use the
mutex; `CreateSharedHandle` requests read/write access and no name, so no global
namespace is created. The staging texture preserves format, dimensions, mip and
array counts and switches to `STAGING` with `CPU_ACCESS_READ` and no misc flags
(`:285-305`, `:585-605`). `CompareRows` respects `RowPitch` and compares four
channels per pixel (`:179-203`).

The adapter match uses the DXGI LUID and independently rejects a mismatch when
Vulkan reported a valid LUID (`:68-107`, `:259-270`). The name fallback is used
only when no adapter matched the LUID and is then rejected whenever Vulkan
reported a valid LUID; see L4.

### CLI integration

The mode is parsed, listed in both usage forms, and included in every relevant
mutual-exclusion check (`src/cli/main.cpp:1-3`, `:54`, `:91`, `:271`, `:339-340`,
`:588-594`, `:990-996`, `:1281-1311`). The probe block runs after GPU
enumeration, writes a JSON report even on failure, and maps outcomes to exit
codes consistently with the other bridge probes: success 0,
`setup-failed`/`unsupported` 2, `failed` 3 (`:1337-1363`). A missing `--gpus`
defaults to index 0, which is what the test above verified. An out-of-range
index produces a usable failure report rather than a crash.

### Security and compatibility

- `d3d11.dll` is loaded dynamically with
  `LOAD_LIBRARY_SEARCH_SYSTEM32` first (`:121-134`); there is no hard link-time
  dependency on D3D11 in the probe. The plain-name fallback is a hardening
  point (L9), not a system-modification risk.
- The probe creates one unnamed shared texture on the selected adapter and
  destroys it. It does not install drivers, hook a game, alter the registry,
  create named kernel objects, or touch DRM/anti-cheat state. It is a
  standalone benchmark process, and it runs games nowhere.
- Same-adapter/same-driver is enforced by the LUID match and is inherent in the
  D3D11 NT-handle mechanism. Cross-GPU sharing is out of scope and is not
  attempted. Windows 10/11 x64 already implies the D3D11.1 runtime needed for
  NT handles.
- The only shared-state change outside the new file is enabling
  `VK_KHR_win32_keyed_mutex` in `Instance::DeviceExtensionsFor` whenever
  external memory is requested (`src/vulkan/instance.cpp:178-186`). That is
  required for this probe, but it is a global change for all external-memory
  device creations; see L3.

### Documentation and evidence honesty

The documentation is accurate and unusually explicit about scope:

- `BENCHMARKS.md:573-603` describes the same-adapter probe, the byte-exact
  result, and states that the live renderer still uses CPU readback and that
  integration is T-103.
- `docs/benchmarks/2026-12-07-d3d11-vulkan-shared-texture.txt:53-69` says the
  probe proves Vulkan wrote the shared allocation and D3D11 observed it, that
  it does not remove the live readback, that only one RGBA8 mip/slice is
  covered, and that the keyed-mutex-less path is untested.
- ADR-043, K-051, TASKS T-101/T-103, COMPATIBILITY.md, PROJECT_STATE.md,
  GOAL_STATUS.md and HANDOFF.md all repeat the limits: same-adapter,
  same-driver, probe-only, not cross-GPU, not presentation, live path still
  CPU-readback.
- I found no claim that the live path is zero-readback. The phrase
  "zero-readback interop" appears only as the title of the remaining T-101/T-103
  work, with explicit statements that it is not yet integrated.

The archived aggregate is consistent with fresh runs. The only evidence
weaknesses are that it is not a raw tool artifact and that it has no negative
control (L6).

## Findings

No **Critical** or **High** findings. I also found no Medium correctness
defect; the items below are Low-severity diagnostics, robustness, coverage or
evidence-strength gaps. The larger T-103 risks are scope gaps, not defects in
this commit.

| ID | Severity | Finding | Recommendation |
|----|----------|---------|----------------|
| L1 | Low | Setup-failure reporting is imprecise. `attempted` is set only after the image is bound, and `setup_ms` only after the command buffer is allocated (`src/benchmark/d3d11_texture_share.cpp:475-494`). A failure after D3D11 device/texture creation can report `attempted=false` and `setup_ms=0`. This differs from `d3d12_peer.cpp:502`, which sets `attempted` after GPU selection. | Set `attempted=true` once the probe commits to a GPU, and record elapsed setup time on every post-selection return; keep `setup_complete` for the full import. |
| L2 | Low | `vkDeviceWaitIdle` (and `IDXGIKeyedMutex::ReleaseSync`) return values are ignored (`src/benchmark/d3d11_texture_share.cpp:564`, `:608`). On device loss the code frees the command buffer and proceeds to D3D11 acquire, which then times out rather than reporting the wait error. | Check the wait result, record the `VkResult`, and destroy the command buffer/resource only through the normal idle path or a deliberate device-loss teardown. Treat a failed release as a probe failure. |
| L3 | Low | Keyed mutex is assumed whenever the Vulkan physical device advertises `VK_KHR_win32_keyed_mutex` (`:241-242`, `:303-305`). If `CreateTexture2D` with `D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX` fails, there is no retry without the mutex even though the non-keyed path exists. `keyed_mutex` also remains true if the `IDXGIKeyedMutex` query/acquire fails (`:569-581`). Enabling the extension in `DeviceExtensionsFor` (`src/vulkan/instance.cpp:183-185`) affects every external-memory device, not just this probe. | Try the keyed-mutex texture first and retry without it on failure (or report a distinct `setup-failed` reason), and set a separate `keyed_mutex_used` field. Consider an explicit `Device::Create` opt-in if a driver regression is suspected. |
| L4 | Low | Adapter selection falls back to an exact name match when Vulkan has no LUID, and the same-adapter check is skipped in that case (`src/benchmark/d3d11_texture_share.cpp:88-95`, `:266-270`). The `EnumAdapters1` loop only checks `DXGI_ERROR_NOT_FOUND`; any other failure leaves `candidate` null and `GetDesc1` would dereference it (`:73-77`). The same pattern exists in `d3d12_peer.cpp:79`. | Use `FAILED(hr)` to break with an error and check `candidate`; reject the name fallback when multiple adapters share the name, or require a LUID for the probe. |
| L5 | Low | The unit test is a hand-built success-report smoke test (`tests/vultra_tests.cpp:2431-2462`). It checks a few substrings but not failure/unsupported JSON, defaults, `first_mismatch`/mismatch reporting, the `UINT32_MAX` GPU-index default, numeric serialization of `bytes`/`mismatched_pixels`, or the comparison/LUID logic. Other probes have explicit `*_failure_json` tests. | Add a failure-path JSON test and a mismatch/`first_mismatch` test; if practical, move `CompareRows` (and LUID formatting) into a testable helper and cover it. |
| L6 | Low | Evidence strength: the probe is a single positive clear/readback per GPU with no poison/negative control. The proof is strong because the expected color is distinctive and covers every pixel, but it is not an adversarial test. The archived `runs` file is an aggregate with a top-level `outcome=validated-all-three-gpus` and `common` block that the CLI does not emit; the raw per-run files from the `.txt` command are not committed (`docs/benchmarks/2026-12-07-d3d11-vulkan-shared-texture.json:24-25`, `.txt:8-13`). | For T-103, add a negative control (D3D11 poison pre-clear or a deliberately wrong expected color that must fail) and archive the raw per-run JSONs or a reproducible aggregation script. Keep the positive result as-is. |
| L7 | Low | The final barrier transitions the image to `GENERAL` with `MEMORY_READ / MEMORY_WRITE` even though D3D11 does not consume Vulkan layouts (`src/benchmark/d3d11_texture_share.cpp:516-521`). Harmless, but not a minimal transition. | Either stop at `TRANSFER_DST_OPTIMAL` or document why `GENERAL` is chosen. |
| L8 | Low | CLI help says `--gpus` defaults to "the first two usable" (`src/cli/main.cpp:131`), while this mode defaults to index 0 regardless of usability and accepts at most one index. The exit-code paragraph does not mention a failed shared-texture probe (`:141-144`). | Add a mode-specific note ("one index, default 0") and include the probe in the exit-code text. |
| L9 | Low | `D3d11Module::Load` falls back to `LoadLibraryW(L"d3d11.dll")` if the `LOAD_LIBRARY_SEARCH_SYSTEM32` load fails (`src/benchmark/d3d11_texture_share.cpp:122-123`). On a normal Windows install System32 wins, but the fallback can resolve from the application directory. | Prefer failing closed with a diagnostic instead of the plain-name fallback, or use an absolute System32 path. |
| L10 | Low | `--validation` enables the Vulkan validation layer but not the D3D11 debug layer; the D3D11 probe's `D3D11CreateDevice` does not request `D3D11_CREATE_DEVICE_DEBUG` (`:280-284`). The docs do not claim D3D11 debug, but a validation-enabled diagnostic run only proves the Vulkan side clean. | Document the asymmetry, or add an opt-in D3D11 debug device when the debug layer is available (without making it a hard requirement). |

## Recommendation for T-103 integration

The probe is a valid prerequisite, not a completed zero-readback path. Before
T-103 claims removal of CPU readback, it should:

1. **Extend the ABI carefully.** Pass the caller-owned shared NT handle (or let
   the proxy create it on the game's D3D11 device) plus the adapter LUID,
   format, extent, keyed-mutex flag and a protocol/ABI version. Validate every
   field in the helper; reject LUID/format/extent mismatches and fall back to
   the existing CPU path. Close the handle only after the Vulkan import
   succeeds.
2. **Exercise the real path, not just a transfer clear.** Render the captured
   draw with the graphics pipeline into the imported image, then have the proxy
   `CopyResource` the shared texture to the game RTV on the GPU. The probe's
   `vkCmdClearColorImage` does not prove render-pass/attachment compatibility.
3. **Cover the live format.** Test `B8G8R8A8_UNORM` and any sRGB variant the
   game RTV uses, plus the actual extent, mip/array counts and bind flags. The
   current probe covers only 1024x1024 RGBA8 UNORM, one mip, one slice.
4. **Keep the checksum gate and fallback.** Zero-readback removes the CPU
   checksum; preserve a verification mechanism: a debug readback mode, a
   GPU-side reduction/checksum, or a first-frame gate with an explicit
   "unverified" status for later frames. Never silently drop
   `live-render-status=fallback` or claim checksum validation without a path
   that computes it.
5. **Use frame-appropriate synchronization.** Replace `vkDeviceWaitIdle` with
   fences/timeline semaphores in the live hot path; acquire/release the keyed
   mutex per frame; handle timeouts, abandoned mutexes and device loss; keep the
   destruction order image -> memory, handle closed after import.
6. **Test negative and fallback paths.** Add a poison/incorrect-color control,
   a keyed-mutex-absent run (force the fallback), import/allocation failure,
   RTV recreation/resize, repeated frames, and validation-enabled runs on all
   supported GPUs.
7. **Keep the scope statements.** T-103 remains same-adapter/same-driver only,
   not cross-GPU, not presentation, and not a zero-copy guarantee; the game RTV
   copy is still a GPU copy. Update K-051 and TASKS only after the live path is
   measured and independently reviewed.

## Appendix: commands and artifacts

```
# Build and tests
powershell -ExecutionPolicy Bypass -File .\scripts\build.ps1 -Configuration Release
.\build\bin\vultra_tests.exe
<VS>\...\CMake\bin\ctest.exe --test-dir build --output-on-failure

# Probe, each GPU, with and without validation
.\build\bin\vultra_bench.exe --bridge-d3d11-texture --gpus 0 --json <temp>\gpu0.json
.\build\bin\vultra_bench.exe --bridge-d3d11-texture --gpus 0 --validation --json <temp>\val-0.json
# ... repeated for 1 and 2

# Negative/error paths
.\build\bin\vultra_bench.exe --bridge-d3d11-texture --gpus 9 --json <temp>\invalid.json
.\build\bin\vultra_bench.exe --bridge-d3d11-texture --bridge-transfer
.\build\bin\vultra_bench.exe --bridge-d3d11-texture --gpus 0,1
.\build\bin\vultra_bench.exe --bridge-d3d11-texture --gpus abc
.\build\bin\vultra_bench.exe --bridge-d3d11-texture --gpus 0 --json <directory>
```

Temporary run artifacts are under
`C:\Users\LocalAcnt\AppData\Local\Temp\opencode\vultra-review-t101\`; they are
outside the repository and are not part of the change. The archived evidence is
`docs/benchmarks/2026-12-07-d3d11-vulkan-shared-texture.{json,txt}`.
