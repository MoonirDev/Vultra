# Multi-GPU and Cross-Adapter Research

**Status:** Research note and design input, not an implementation claim. No multi-GPU hardware was benchmarked for this report.
**Date:** 2026-12-06
**Scope:** Windows-first Vulkan runtime, with D3D12 comparison and an assessment of translation layers.
**Evidence labels:** **[Spec]** normative API text; **[Vendor]** vendor documentation; **[Empirical]** community data or practice requiring hardware validation; **[Assessment]** engineering judgment.

## 1. Executive summary

- Vulkan device groups are driver-formed sets of near-identical physical devices, not a way to combine arbitrary GPUs. Every physical device belongs to exactly one group; a logical device may use a subset of one group; same-group devices must support identical extensions, features and properties. [1][2][3]
- Within a group, peer memory access is optional and direction/heap-specific. Query `vkGetDeviceGroupPeerMemoryFeatures`; never infer peer-to-peer (P2P) capability from "both GPUs are on PCIe." [4][5]
- Vulkan external memory on Windows is an NT-handle interoperability mechanism gated by driver/device UUIDs, not a general cross-GPU fabric. `OPAQUE_WIN32`, `D3D11_TEXTURE`, `D3D12_HEAP` and `D3D12_RESOURCE` handles are for same-driver/same-device interop. [10][13][14]
- D3D12's cross-adapter path is a shared **system-memory** heap (`L0`) with cross-adapter fences, not VRAM-to-VRAM P2P. It removes CPU marshaling but has layout/flag restrictions and is inefficient for discrete/NUMA adapters. [31][32][34]
- P2P DMA and Resizable BAR are topology- and workload-dependent. CUDA peer access is queried per device pair; Resizable BAR lets the CPU see the full framebuffer and NVIDIA reports gains from a few percent to 12%, with some titles regressing. Neither creates a portable Vulkan multi-GPU path. [37][38][39][40]
- Alternate frame rendering (AFR) is easy to schedule but fragile with temporal effects, cross-frame dependencies, mirrored resources and frame pacing. Split-frame rendering (SFR)/render-pass partitioning avoids some temporal issues but adds seams, duplicated work, load imbalance and composition cost. [7][37]
- Multi-GPU must be opt-in, capability-gated, title-profiled and benchmarked against a single-GPU baseline. Silent enablement is a compatibility risk.
- DXVK, VKD3D-Proton and D8VK are API translation layers, not multi-GPU managers. Their documented target is Linux/Wine/Proton, not native Windows; licenses differ (zlib vs LGPL-2.1). [43][45][47]
- Measurement must use calibrated device timestamps, valid-bit checks, warm-up and percentiles. Power/thermal data has no portable Vulkan API; NVML/ADL/IGCL are vendor-specific and out of scope unless explicitly integrated. [20][21][25][27]
- Recommended architecture: single-GPU default, plus a `DeviceGroupManager`, a `ShareGraph` with deterministic fallbacks, and a `FrameScheduler` that treats AFR/SFR as experimental policies.

## 2. Terms and boundaries

| Term | Meaning in this report | Important caveat |
|---|---|---|
| Physical device | A GPU enumerated by Vulkan | May be one sub-device of a driver group |
| Device group | Driver-formed set sharing memory/command submission | Not app-composed; requires near-identical devices |
| Device index/mask | Index assigned by order in `VkDeviceGroupDeviceCreateInfo`; bitmask of devices | Index 0 is the default when no group info is supplied |
| Peer memory | One group device accessing another's memory | Optional; query features per heap and direction |
| External memory | Shareable NT handle (Windows) | UUID-gated; not a cross-vendor bridge |
| D3D12 EMA/LDA | Explicit multi-adapter vs linked display adapter | EMA is app-managed; LDA is driver-managed |
| AFR | Alternate frame rendering: frame N on GPU 0, N+1 on GPU 1 | Temporal state is split across GPUs |
| SFR | Split-frame rendering: each GPU renders a screen region | Composition and seam handling required |
| Sort-first/middle/last | Taxonomy based on where object-to-screen sorting occurs | Useful vocabulary, not an API contract |

Vulkan device groups are **not** SLI/CrossFire. SLI/CrossFire are driver-managed implicit modes; a Vulkan device group is explicitly enumerated by the driver and has strict homogeneity rules. D3D12 calls the app-managed model "explicit multi-adapter" (EMA) and the driver-managed model "linked display adapter" (LDA). [1][31]

## 3. Vulkan multi-device fundamentals

### 3.1 Enumeration and grouping

- `VK_KHR_device_group_creation` (promoted to Vulkan 1.1) adds `vkEnumeratePhysicalDeviceGroupsKHR`. Each `VkPhysicalDeviceGroupProperties` contains `physicalDeviceCount`, `physicalDevices[VK_MAX_DEVICE_GROUP_SIZE]` and `subsetAllocation`. `VK_MAX_DEVICE_GROUP_SIZE` is 32. [1][3]
- Every physical device belongs to exactly one device group. A group can contain one device; that is the common case. [1]
- Same-group devices must support identical extensions, features and properties, and must return the same values for nearly every invariant `vkGetPhysicalDevice*` query. The spec deliberately does not enumerate every exception. [1]
- Consequence: an integrated GPU and a discrete GPU from different vendors are normally separate groups. An application cannot merge them into one `VkDevice`. Mixed-vendor device groups should be treated as unsupported unless the driver actually reports one. [1][2]

### 3.2 Logical device creation and device indices

- Add `VkDeviceGroupDeviceCreateInfo` to `VkDeviceCreateInfo::pNext`; `pPhysicalDevices` must be a subset of a single group. The order defines device indices: element *i* becomes device index *i*. [2]
- A logical device created without this structure, or with `physicalDeviceCount == 0`, behaves as a one-device group with index 0. [2]
- If the group reports `subsetAllocation == VK_FALSE`, all device-memory allocations are made across all physical devices in the group. If true, `VkMemoryAllocateFlagsInfo::deviceMask` can restrict an allocation to a subset; multi-instance heaps may still consume memory on all devices in some implementations. [1][3]
- Device groups do not partition work automatically. The app must record command buffers, assign device masks, mirror resources and synchronize; the driver only provides the mechanisms.

### 3.3 Work submission and render passes

- `VkDeviceGroupSubmitInfo` supplies per-command-buffer device masks (`pCommandBufferDeviceMasks`), per-wait-semaphore device indices and per-signal-semaphore device indices. Without it, work executes on device index 0. [6]
- `VkDeviceGroupRenderPassBeginInfo` supplies a `deviceMask` and optional per-device render areas. This is the mechanism for restricting a render pass instance to a device or screen region; it is the natural basis for SFR-style partitioning. [7]
- A render pass instance has one device mask. Switching devices mid-pass is not a thing; end the pass and begin another (or use a separate pass per device/region). Plan post-process/composition as explicit cross-device steps.
- `vkCmdSetDeviceMask` changes the mask for subsequent commands; it does not retroactively change already-recorded work. Treat it as a pipeline-state-like boundary and document it. [4]

### 3.4 Peer memory and presentation

- `vkGetDeviceGroupPeerMemoryFeatures(device, heapIndex, localDeviceIndex, remoteDeviceIndex, pFeatures)` returns `COPY_SRC`, `COPY_DST`, `GENERIC_SRC` and/or `GENERIC_DST`. Query both directions and each heap; absence means no direct peer access. [5]
- Peer copies are not guaranteed to be faster than staged copies. They may be implemented by the driver as copies through system memory; measure on the target topology.
- `VkDeviceGroupPresentCapabilitiesKHR` reports `presentMask[i]` (which devices can present images from device *j*) and supported modes. `LOCAL` is always supported; `REMOTE`, `SUM` and `LOCAL_MULTI_DEVICE` are optional. A device without a presentation engine cannot present locally. [8][9]
- `VK_KHR_present_wait` can provide present-completion timing, but it is optional and should not be assumed on every device/driver. [30]

### 3.5 Guarantees and limits

| Guarantee | Limit / caveat |
|---|---|
| Group devices can access each other's memory | Access type is queried per heap/direction; not all heaps support all features |
| A single command buffer can execute on multiple devices | Device masks must be valid; synchronization is the app's job |
| Memory can be allocated across group devices | `subsetAllocation` may be false; allocations may span all devices |
| Presentation can be directed to a device | `presentMask`/modes are queried; remote/sum modes are optional |
| Device indices are stable within a logical device | They are not global GPU ordinals; do not persist them across runs |
| Group creation is explicit | The driver decides group membership; apps cannot synthesize one |

## 4. Windows cross-GPU resource sharing

### 4.1 Vulkan external memory is UUID-gated

`VK_KHR_external_memory_win32` exports/imports memory as Windows NT handles (`vkGetMemoryWin32HandleKHR`, `VkImportMemoryWin32HandleInfoKHR`). `VK_KHR_external_memory_capabilities` provides `vkGetPhysicalDeviceExternalBufferProperties`, which returns `VkExternalMemoryProperties` with `externalMemoryFeatures` (`DEDICATED_ONLY`, `EXPORTABLE`, `IMPORTABLE`) and `compatibleHandleTypes`. [10][13][15][16]

| Handle type | Intended use | Cross-GPU reality |
|---|---|---|
| `OPAQUE_WIN32` | NT handle; duplicate/close with `DuplicateHandle`/`CloseHandle` | Requires matching driver/device UUIDs; not vendor-agnostic |
| `OPAQUE_WIN32_KMT` | Legacy global-share handle | Legacy path; same UUID constraints; avoid for new code |
| `D3D11_TEXTURE` / `_KMT` | D3D11 interop | Same-device/driver interop; not a GPU-to-GPU bridge |
| `D3D12_HEAP` | NT handle from `ID3D12Device::CreateSharedHandle` | Same-device/driver interop; D3D12 resource sharing is separate |
| `D3D12_RESOURCE` | NT handle for a committed resource | Same constraints; layout/description compatibility required |

The spec's handle-compatibility rules require matching `driverUUID` and `deviceUUID` for the Windows NT/D3D handle types relevant here. Two physically different GPUs — even identical models — may report different device UUIDs. Treat a UUID mismatch as a hard "no direct share" result, not a warning. [14][24]

Semaphores and fences follow the same pattern: `VK_KHR_external_semaphore_win32` and `VK_KHR_external_fence_win32` import/export handles, and `vkGetPhysicalDeviceExternalSemaphoreProperties` reports support. `D3D12_FENCE` handles are Windows-specific and have their own compatibility rules. Query before designing a cross-API path; do not assume a handle type exists. [11][12][17]

### 4.2 D3D12 cross-adapter shared heaps

D3D12's explicit cross-adapter mechanism is a shared heap:

- Create with `D3D12_HEAP_FLAG_SHARED | D3D12_HEAP_FLAG_SHARED_CROSS_ADAPTER`; place resources with `D3D12_RESOURCE_FLAG_ALLOW_CROSS_ADAPTER`; coordinate with `D3D12_FENCE_FLAG_SHARED_CROSS_ADAPTER`. [31][32][33][35]
- Cross-adapter resources live in **system memory** (`D3D12_MEMORY_POOL_L0`). They are not a VRAM-to-VRAM peer path. The docs explicitly warn that L0 is inefficient for discrete/NUMA adapters and that the most efficient texture layouts are not always available. [32][34]
- Restrictions: heap tier flags must allow all buffers/textures; `D3D12_HEAP_FLAG_SHARED` must also be set; default or custom L0 with `NOT_AVAILABLE` CPU page property; only `ALLOW_CROSS_ADAPTER` resources; no reserved resources; committed resources only for row-major 2D textures. [32]
- All normal cross-queue rules apply: barriers to make writes visible, cross-adapter fences to order command lists, and no cross-D3D-API-version sharing. [32]
- The Microsoft heterogeneous sample renders on one GPU, shares a render target through a cross-adapter heap, blurs on a second GPU, and presents. If row-major cross-adapter textures are unsupported, it shares a buffer and copies into a local texture. This is the correct pattern: capability-check, then choose texture vs buffer staging. [36]

This is the closest Windows analogue to "share a surface between two different GPUs," but it is app-managed, system-memory-backed and not equivalent to a Vulkan device group.

### 4.3 P2P DMA, Resizable BAR, and what they actually buy

- CUDA peer access is the clearest documented P2P model: `cudaDeviceCanAccessPeer` decides per device pair; `cudaDeviceEnablePeerAccess` enables it; P2P copies avoid host staging. It depends on PCIe/NVLink topology, and peer-connection limits apply. [39]
- GPUDirect RDMA requires the GPU and peer device to share an upstream PCIe root complex; chipset bugs, switch depth, QPI/HT hops and IOMMU configuration can degrade or break it. The CUDA guide notes the Linux IOMMU caveat and says the Windows IOMMU limitation does not exist. [40][39]
- AMD's Crossfire API exposes this distinction directly: `AFR_TRANSFER_1STEP_P2P` vs `AFR_TRANSFER_2STEP_NO_BROADCAST`/`WITH_BROADCAST` through system memory. It also documents why driver-managed AFR is hard: the driver tracks all resources, transfers whole resources, starts transfers at frame end, and uses heuristics that can fail. [37]
- Resizable BAR lets the CPU address the full framebuffer, so assets can be uploaded without small BAR windows. NVIDIA's own article reports gains from a few percent to 12% and says some titles see a decrease; it is not a GPU-to-GPU copy mechanism. [38]
- **[Assessment]** For a portable Vulkan runtime, plan the general case as staged copies through host-visible memory. Use peer copies only when `vkGetDeviceGroupPeerMemoryFeatures` says so, and use vendor P2P APIs only behind explicit capability checks.

### 4.4 D3D11/Vulkan Texture2D interop (measured)

D3D11 textures can be shared with Vulkan on Windows through an NT handle:

- Create the D3D11 texture with `D3D11_RESOURCE_MISC_SHARED_NTHANDLE`; add
  `D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX` when coordinating access with another
  API. Export the handle with `IDXGIResource1::CreateSharedHandle`. [50][51]
- Import it into Vulkan as `VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT`.
  The image must be created with `VkExternalMemoryImageCreateInfo`; the imported
  allocation normally uses `VkMemoryDedicatedAllocateInfo` and
  `vkGetMemoryWin32HandlePropertiesKHR` to intersect compatible memory types.
  [10][14][15]
- `VK_KHR_win32_keyed_mutex` lets a Vulkan queue acquire and release the D3D11
  keyed mutex as part of `vkQueueSubmit`, so a D3D11 `AcquireSync`/`ReleaseSync`
  pair can serialize access to the same allocation. [52][53]
- The handle type is same-device/same-driver interop. It is not a cross-GPU
  fabric, and the D3D11 texture must remain alive while the import is used.

**[Measured, T-101]** A 1024x1024 R8G8B8A8 UNORM D3D11 texture with
`SHARED_NTHANDLE` + keyed mutex was imported into Vulkan as `D3D11_TEXTURE`,
cleared to `(17,34,51,255)` on a Vulkan queue, and read back through D3D11
staging. The result was byte-exact on the RTX 5060, RTX 3050 and AMD Radeon
integrated GPU (`mismatched_pixels=0`); all three reported importable,
dedicated-only external memory and the keyed-mutex extension. Setup cost was
30-150 ms and the clear/readback round trip was 2.2-3.1 ms for 4 MiB.

This is the appropriate same-adapter zero-readback direction for a Vulkan
replacement path; it does not replace the Bridge probes, which target different
GPUs. Integration into the live renderer still requires an ABI change and a
GPU-side copy to the game's own RTV (T-103).

### 4.5 Shared-texture upload in the live replacement (measured)

**[Measured, T-103]** The live helper ABI 2 accepts a proxy-owned D3D11 NT
shared texture. The proxy creates it with `SHARED_NTHANDLE | SHARED_KEYEDMUTEX`
matching the game RTV (the game's texture is `R8G8B8A8_TYPELESS`), passes the
handle and adapter LUID, and the helper imports it as `D3D11_TEXTURE` on the
matching Vulkan GPU, renders the captured draw, and copies its internal color
image into the shared image under `VK_KHR_win32_keyed_mutex`. The proxy gates
the returned checksum, then `CopyResource`s the shared texture to the game RTV
and waits for a D3D11 event query before releasing the key.

This removes the CPU staging upload from the live path. ABI 2 still reads the
full frame back to compute the FNV checksum; ABI 3 replaces that with the GPU
reduction in section 4.6. It remains same-adapter/same-driver, one 1920x1080
RGBA8 draw. Normal checksum matched the offline replay; a magenta control
reached Present and changed samples from (35,31,32) to (35,0,32). The
typeless-27/UNORM-28 import used by the live target is exact on the RTX 5060,
RTX 3050 and AMD iGPU in the standalone probe; the in-game path is currently
RTX 5060 only.

### 4.6 GPU-side reduction for the live checksum

**[Measured, T-105]** The ABI-3 shared path copies the rendered internal image to
a device-local buffer, runs a compute shader that hashes each pixel into four
independent 32-bit sums, and reads back only 16 bytes. The CPU computes the same
reduction over `rtv_after.bin`; normal and control checksums matched exactly, and
the magenta control reached Present. This removes the 8,294,400-byte host
readback from the shared path. It is not literal zero-readback: the 16-byte gate
readback remains and the captured VB/IB/UBO/texture/RTV-before inputs are still
host-uploaded (T-107). The four-sum hash is a correctness gate, not a
cryptographic digest; four independent 32-bit sums make an accidental collision
negligible for rendered-frame validation.

### 4.7 CPU-staged fallback

The portable path is:

1. Render/produce on GPU A into a transfer-source image/buffer.
2. Copy to a host-visible (preferably cached, coherent) staging buffer, or to a shared system-memory allocation.
3. Signal a fence/semaphore; wait on the consumer side.
4. Copy from staging into a GPU B resource (or sample the shared system-memory buffer directly if the API allows it).
5. Recycle buffers; never allocate in the frame loop.

Costs: two copies (device→host, host→device), synchronization latency, and CPU cache pollution. A 4K RGBA8 frame is ~33 MB; at 60 transfers/s that is ~2 GB/s each way before overhead. Transfer only dirty tiles/regions and compressed intermediate formats where correctness allows. Use double/triple buffering so the copy overlaps rendering; use a transfer queue if the implementation supports it, but verify that cross-device copies are legal on that queue.

| Method | Bandwidth | Latency | Portability | Use when |
|---|---|---|---|---|
| Device-group peer copy | Best if native | Low | Same group only | Group exists and feature bit is present |
| External NT handle | Driver-dependent | Low-medium | Same UUID/driver only | D3D/other API interop on same device |
| D3D12 cross-adapter heap | System memory | Medium | Windows D3D12; driver-dependent | D3D12 backend/heterogeneous compose |
| CPU staging | PCIe-limited | High | Universal | Fallback, small/dirty regions |

## 5. Multi-GPU rendering techniques

### 5.1 Taxonomy

The classic sort-first/sort-middle/sort-last taxonomy classifies parallel rendering by where the object-to-screen sort happens. Sort-first partitions screen/geometry early; sort-middle partitions between geometry and rasterization; sort-last renders partial images and composites. [49] AFR is a temporal decomposition; SFR is a spatial sort-first decomposition; sort-last is the natural fit for large scenes and image compositing.

### 5.2 Alternate frame rendering (AFR)

**How:** GPU 0 renders even frames, GPU 1 odd frames; static resources are mirrored, dynamic resources are per-GPU, and frames are presented in order. In Vulkan, AFR can be expressed with per-frame device masks (`VkDeviceGroupSubmitInfo`) on a group, or with separate logical devices and explicit sharing.

**Strengths:** simple scheduling, good utilization for independent frames, works well with identical GPUs and no inter-frame dependencies.

**Failure modes:**
- **Temporal state:** TAA, motion blur, screen-space reflections, ray reconstruction, DLSS/FSR frame generation and exposure adaptation depend on previous frames. If history lives on the other GPU, you get ghosting, shimmer or outright corruption. Keep per-GPU history or disable AFR.
- **Cross-frame dependencies:** GPU readbacks, occlusion queries, physics, UI composition and "previous frame" buffers can force a wait, collapsing parallelism.
- **Resource mirroring:** static textures/geometry must be replicated; dynamic buffers may need transfer every frame. AMD's Crossfire write-up documents driver heuristics that transfer whole stale resources at the end of a frame and can still produce artifacts. [37]
- **Pacing:** alternating GPUs can produce alternating frame times and microstutter even when average FPS rises. Measure frame-interval percentiles, not just average FPS.
- **Load imbalance:** a faster GPU waits for the slower one; AFR does not fix asymmetric performance.

**Gate:** enable only for a title profile that has been validated without temporal dependencies, with similar GPUs, and with a measured win over single-GPU.

### 5.3 Split-frame rendering (SFR)

**How:** divide the screen into regions (horizontal strips, tiles, or per-eye views); each GPU renders its region; composite the regions into the final image. In Vulkan device groups, `VkDeviceGroupRenderPassBeginInfo` can assign a device mask and per-device render area. [7]

**Strengths:** each GPU keeps a stable spatial region, so temporal history can remain local; good fit for VR per-eye and for workloads with heavy per-pixel shading.

**Failure modes:**
- **Seams:** derivatives, screen-space effects, bloom, depth of field and TAA can show discontinuities at region boundaries.
- **Duplicated work:** geometry, shadow maps and lighting may be processed per region; culling and instancing can become less efficient.
- **Load imbalance:** a region with more overdraw or expensive materials finishes later; static splits waste the faster GPU. Dynamic splits need hysteresis to avoid oscillation.
- **Composition:** the final image must be assembled on one GPU or presented from multiple devices; this adds a copy or a present-mode dependency.
- **Post-process:** full-screen effects often need the whole frame; either run them after composition on one GPU or make them tile-aware.

### 5.4 Render-pass/device-mask partitioning

- Use one render pass per device mask/region. `VkDeviceGroupRenderPassBeginInfo::deviceMask` selects devices; `deviceRenderAreaCount`/`pDeviceRenderAreas` can give each device a distinct area. [7]
- Keep tiles large enough to amortize fixed costs, but small enough to balance load. Align to a multiple of the implementation's render-pass granularity; query `minImageTransferGranularity` for copies, and test seam behavior rather than assuming a universal tile size.
- Use `VkDeviceGroupSubmitInfo` for per-device command buffers and semaphore indices; use external semaphores/fences only when crossing logical devices. [6][11]
- D3D12's node model is analogous: per-node queues, cross-adapter resources/fences, app-managed barriers. [31][32]

### 5.5 Asymmetric / heterogeneous rendering

- **iGPU + dGPU:** render the scene on the dGPU, composite/UI/post-process on the iGPU, or vice versa. This can reduce dGPU pressure and use the iGPU's display path, but every hand-off is a cross-adapter copy.
- **Workload split:** offload compute/post-process/AI upscaling to the second GPU only if the transfer cost is less than the work saved. Avoid fine-grained per-frame dependencies; batch and pipeline.
- **Memory:** cross-adapter shared heaps are system-memory-backed on D3D12; Vulkan external memory is UUID-gated. Neither gives the iGPU zero-copy access to dGPU VRAM in the general case.
- **Power/thermal:** hybrid laptops may route presentation through the iGPU and power-gate the dGPU; measure the actual active GPU and display path, not the adapter list.

### 5.6 VR / multi-view

Per-eye AFR or SFR is attractive because the two eyes are independent images, but latency and pose prediction are critical. Device-group present modes and multiview can help, but headset runtimes often own scheduling. **[Assessment]** Treat VR multi-GPU as out of scope for the first runtime; do not fight the runtime's compositor.

### 5.7 Failure-mode matrix

| Technique | Typical best case | Primary failure | Detection | Fallback |
|---|---|---|---|---|
| AFR | Independent frames, similar GPUs | Temporal ghosting, pacing | Frame compare, p99 interval | Single GPU or SFR |
| SFR | Stable spatial regions, VR | Seams, imbalance | Seam diff, per-tile timings | Single GPU or dynamic tiles |
| Render-pass mask | Tight integration with group | Mid-pass switch impossible | Validation, pass boundaries | Separate passes |
| Asymmetric | Cheap post-process offload | Transfer dominates | Transfer/render time ratio | Single GPU |
| CPU staging | Universal | Bandwidth/latency | Effective GB/s, fence wait | Smaller/dirty regions |

## 6. Capability detection and device selection

### 6.1 Enumeration pipeline

1. Create instance; enable `VK_KHR_get_physical_device_properties2` if needed for extension property queries.
2. `vkEnumeratePhysicalDevices` for the flat list.
3. `vkEnumeratePhysicalDeviceGroups` for grouping; never infer grouping from the flat list.
4. For each device: `VkPhysicalDeviceProperties`, `VkPhysicalDeviceIDProperties` (`deviceUUID`, `driverUUID`), memory properties, queue families, extension list. [23][24]
5. For each candidate pair: external buffer/semaphore/fence properties, peer memory features (if same group), present capabilities (if same surface).
6. Score and select; create logical device(s); re-validate the chosen configuration.
7. Cache the result keyed by vendor/device/driver UUIDs and driver version; invalidate on driver change.

### 6.2 Group and topology checks

- Record `physicalDeviceCount` and `subsetAllocation` per group. A group of one means no zero-copy multi-device path; use sharing or single-GPU.
- For groups larger than one, compare `deviceUUID`/`driverUUID`, extension lists, feature structs and property values. If they differ, do not create a group device; log the mismatch.
- `VK_EXT_pci_bus_info` exposes `pciDomain`, `pciBus`, `pciDevice`, `pciFunction`. Use it to prefer devices behind the same root complex/switch. Coverage is not universal: the Vulkan Hardware Database reports 44.91% of Windows submissions expose it (community data, not a vendor guarantee). [18][19][42]
- If PCI bus info is missing, fall back to vendor/device IDs, driver UUID and user configuration. Do not guess topology from adapter order.
- **[Empirical]** Vulkan Hardware Database coverage for `VK_KHR_external_memory_win32` on Windows is 89.06% of submitted devices; this does not prove a specific NVIDIA/AMD/Intel driver exposes it on the target machine. Query at runtime. [41]

### 6.3 Memory and queues

- `VkPhysicalDeviceMemoryProperties`: heap count/size/flags; memory types with `DEVICE_LOCAL`, `HOST_VISIBLE`, `HOST_COHERENT`, `HOST_CACHED`. At least one device-local heap is required. [22]
- Do not assume Resizable BAR means "all VRAM is host-visible"; query the memory types and test a staging allocation.
- `VkQueueFamilyProperties`: `queueFlags` (`GRAPHICS`, `COMPUTE`, `TRANSFER`, `SPARSE_BINDING`, `PROTECTED`, video bits), `queueCount`, `timestampValidBits`, `minImageTransferGranularity`. A dedicated transfer queue may not support graphics; a cross-device copy may need a graphics/compute queue. [21]
- `timestampValidBits == 0` means the queue family cannot write timestamps. `timestampPeriod` is nanoseconds per tick; `timestampComputeAndGraphics` indicates all graphics/compute queues support timestamps. [20][21]

### 6.4 External handle and presentation capabilities

- Buffer: call `vkGetPhysicalDeviceExternalBufferProperties` with each candidate handle type; require `EXPORTABLE`/`IMPORTABLE` as needed and check `compatibleHandleTypes`. [16]
- Semaphore: `vkGetPhysicalDeviceExternalSemaphoreProperties`; fence: query the corresponding external-fence properties. If the handle type is absent, the path is unavailable. [17]
- Presentation: `vkGetDeviceGroupPresentCapabilitiesKHR` (`presentMask`, `modes`) and `vkGetDeviceGroupSurfacePresentModesKHR` for the actual surface. Do not assume the render GPU can present. [8][9]
- Timing: `VK_KHR_calibrated_timestamps` for host/device correlation; `VK_KHR_present_wait` for present completion; `VK_KHR_performance_query` for optional counters. All are opt-in and may be absent. [27][30][29]

### 6.5 Selection policy

| Criterion | Hard gate? | Preference |
|---|---|---|
| Required extensions/features | Yes | Reject device if missing |
| Graphics + present support | Yes | Device attached to target display |
| Device group with peer features | No | Prefer for zero-copy |
| Matching driver/device UUID | For external handles | Prefer identical UUIDs |
| VRAM for scene | Yes (per profile) | Larger device-local heap |
| Transfer queue / async compute | No | Prefer for overlap |
| Timestamp support | For benchmarking | Require valid bits > 0 |
| PCI topology | No | Same root complex/switch |

**[Assessment]** Prefer a single device unless a profile-specific benchmark shows a win. A second GPU that is slower, on a narrow link, or behind a different root complex often makes AFR/SFR worse.

### 6.6 Data model sketch

```cpp
struct GpuInfo {
  VkPhysicalDevice physical;
  uint32_t vendorID, deviceID;
  std::array<uint8_t, VK_UUID_SIZE> deviceUUID, driverUUID;
  VkPhysicalDeviceType type;
  VkPhysicalDeviceMemoryProperties memory;
  std::vector<VkQueueFamilyProperties> queues;
  bool pciBusInfoValid;
  VkPhysicalDevicePCIBusInfoPropertiesEXT pci;
};

struct DeviceGroupInfo {
  std::vector<GpuInfo*> devices;
  bool subsetAllocation;
  // peerFeatures[local][remote][heap] cached at init
};

struct SharePath {
  enum Kind { PeerCopy, ExternalHandle, D3D12SharedHeap, Staged } kind;
  bool exportable, importable;
  VkExternalMemoryHandleTypeFlagBits handleType;
  // measured cost, last validation result
};
```

## 7. Performance measurement methodology

### 7.1 Metrics and runs

- Report frame interval (ms), GPU busy time, CPU submit time, present time, transfer time and queue wait separately. Average FPS hides pacing problems.
- Report median, p95, p99 and 1% low; include min/max and a histogram. Use at least several hundred frames after warm-up; run each configuration multiple times and report variance.
- Warm up shaders, pipeline caches, allocators and GPU clocks. Discard the first N frames (N depends on the title; record it). Lock clocks with a vendor tool if available, or at least record clocks/temperature.

### 7.2 Timestamp queries

- `vkCmdWriteTimestamp` records into a query pool at a pipeline stage; it is not a CPU-visible event. Read it with `vkGetQueryPoolResults`, preferably after a fence, and use `VK_QUERY_RESULT_WITH_AVAILABILITY_BIT` rather than `WAIT` in the hot loop. [25][26]
- Check `timestampValidBits` for the queue family and `timestampPeriod` for the device. If valid bits are zero, do not report GPU times for that queue. [20][21]
- Convert ticks to nanoseconds with `timestampPeriod`; do not subtract raw ticks from different devices. Use `VK_KHR_calibrated_timestamps` / `vkGetCalibratedTimestampsKHR` to map each device's timestamps to host time when comparing devices. [27][28]
- Timestamps measure GPU work, not display scan-out. Pair them with `VK_KHR_present_wait` or an OS present API for end-to-end latency. [30]

### 7.3 Avoiding measurement perturbation

- Disable validation layers, debug markers and GPU capture in performance runs.
- No `vkDeviceWaitIdle` or blocking readbacks in the measured loop; use fences/semaphores and pipeline N frames.
- No per-frame allocations, pipeline compilations or shader hot reloads during measurement.
- Keep resolution, settings, driver, OS and power plan fixed; record them in the report.
- Measure transfer paths separately: time the copy commands and the fence wait, and compute effective bytes/second. If the copy engine lacks timestamps, use host timers around a fence and state that in the report.

### 7.4 Power and thermals

There is no portable Vulkan power API. NVIDIA NVML, AMD ADL and Intel IGCL are vendor-specific, may require privileges, and are not implemented in this research. Do not claim power efficiency, thermal headroom or "watts per frame" without measured data and a stated tool. If such data is unavailable, mark it **untested**. Monitor clocks/temperature during long runs to detect throttling that invalidates comparisons.

### 7.5 Report template

| Field | Example |
|---|---|
| Test / build | `afr-smoke`, commit, date |
| GPU set | 2× same model, driver version, PCIe link |
| Mode | single / AFR / SFR / asymmetric |
| Resolution / settings | 2560×1440, preset, vsync/present mode |
| Frames | warm-up + measured count |
| Frame time | median / p95 / p99 / 1% low (ms) |
| Transfer | MB/frame, effective GB/s, fence wait (ms) |
| Correctness | reference image diff / checksum |
| Notes | throttling, driver warnings, visual artifacts |

## 8. Translation layers on native Windows

### 8.1 What they do

DXVK translates D3D8/9/10/11 to Vulkan; VKD3D-Proton translates D3D12 to Vulkan; D8VK was a D3D8-to-Vulkan layer now merged into DXVK. They are API translators, not multi-GPU schedulers. They may create one Vulkan device and are not documented as mapping D3D11 CrossFire, D3D12 EMA/LDA, or vendor multi-GPU modes onto Vulkan device groups. Multi-GPU behavior must be tested per title; do not assume translation preserves it.

### 8.2 Support, licensing, caveats

| Project | API | Documented target | License | Native Windows status | Multi-GPU caveat |
|---|---|---|---|---|---|
| DXVK | D3D8/9/10/11 → Vulkan | Linux/Wine | zlib/libpng [44] | Not documented; DLL replacement | No general multi-GPU mapping documented |
| D8VK | D3D8 → Vulkan | Merged into DXVK | zlib/libpng [48] | Same as DXVK | Same |
| VKD3D-Proton | D3D12 → Vulkan | Linux/Proton | LGPL-2.1 [46] | Not documented | No documented EMA→device-group mapping |

- DXVK's README says it allows running D3D8/9/10/11 applications "on Linux using Wine." It does not claim native Windows support. [43]
- VKD3D-Proton's README says it "aims to implement the full Direct3D 12 API on top of Vulkan" and targets Proton, prioritizing performance/game compatibility over older drivers. Its hard requirements include Vulkan 1.3, descriptor indexing with at least 1,000,000 UpdateAfterBind descriptors for most types, `samplerMirrorClampToEdge`, `shaderDrawParameters` and `VK_EXT_robustness2`. [45]
- VKD3D-Proton is LGPL-2.1; incorporating or linking it into a proprietary runtime requires legal review, source/relinking obligations, and a distribution plan. DXVK/D8VK are zlib, which is permissive but still requires notice retention. [44][46][48]

### 8.3 Anti-cheat and protected games

**[Assessment / policy]** Replacing `d3d11.dll`, `dxgi.dll` or `d3d12.dll`, or injecting a Vulkan layer into a protected game, is likely to conflict with anti-cheat integrity checks. Vultra's rules prohibit bypassing anti-cheat or modifying protected games. Treat protected titles as single-GPU/normal-mode only unless the vendor explicitly supports the configuration; do not ship a bypass, and document the limitation in the launcher.

### 8.4 Claims vs evidence

| Claim | Evidence | Verdict |
|---|---|---|
| "AFR scales linearly" | AMD's own write-up describes driver tracking, whole-resource transfers and heuristic failures; app-level work is required. [37] | Not supported as a general claim |
| "Resizable BAR gives up to 12%" | NVIDIA reports a few percent to 12%, and says some titles decrease. [38] | Workload-dependent vendor claim |
| "DXVK runs on Windows" | DXVK README documents Linux/Wine only. [43] | Not supported by upstream docs |
| "VKD3D-Proton implements full D3D12" | README says "aims to"; lists hard driver requirements. [45] | Aspirational, not a conformance guarantee |
| "Vulkan device group = SLI" | Spec requires driver-formed, near-identical devices; app cannot merge arbitrary GPUs. [1] | False equivalence |

## 9. Design implications for Vultra

1. **Single-GPU default, multi-GPU opt-in.** Detect and report multi-GPU capability, but do not enable AFR/SFR silently. The launcher should label modes "Experimental" until a title-specific benchmark passes.
2. **Never synthesize a device group.** Use `vkEnumeratePhysicalDeviceGroups`; create a group device only for a reported group with compatible properties. If a group is absent or heterogeneous, use separate devices + `ShareGraph` or single-GPU.
3. **Build a `ShareGraph` abstraction.** Each edge is one of: peer copy, external NT handle, D3D12 shared heap (only if a D3D12 backend exists), or CPU staging. Choose deterministically from capability queries, log the reason, and test the fallback.
4. **Gate AFR on temporal dependency.** Profile titles for TAA, motion blur, SSR, ray reconstruction, frame generation and previous-frame readbacks. If present, disable AFR or keep per-GPU history; prefer SFR/single-GPU.
5. **Use render-pass masks for SFR.** Implement SFR with `VkDeviceGroupRenderPassBeginInfo` device masks/render areas and explicit composition. Do not attempt to switch device masks inside a render pass.
6. **Budget transfers explicitly.** Track bytes per frame, use double/triple-buffered staging, overlap copies with rendering, and never allocate in the hot path. If the transfer exceeds the measured win, fall back.
7. **Measure pacing, not just FPS.** Record p99/1% low frame intervals, present timing and cross-device fence waits. A higher average FPS with worse pacing is a regression.
8. **Cache capabilities by UUID/driver.** Key on `(vendorID, deviceID, driverUUID, deviceUUID, driverVersion)`; invalidate on driver update. Do not persist device indices across runs.
9. **Require timestamp support for benchmarks.** If `timestampValidBits == 0`, mark GPU timings unavailable rather than substituting wall-clock estimates. Use calibrated timestamps for cross-device comparisons.
10. **Treat translation layers as optional compatibility paths.** Do not ship DXVK/VKD3D-Proton as the core multi-GPU solution or claim native Windows support. Review LGPL obligations before any VKD3D-Proton integration; keep zlib notices for DXVK/D8VK.
11. **Do not inject into protected games.** No DLL replacement, no anti-cheat bypass, no unsigned kernel driver. Detect protected titles and run them unmodified; show the limitation in the launcher.
12. **Make failure explainable.** The UI should say why multi-GPU is unavailable: no group, UUID mismatch, no peer copy, no present support, no timestamp support, protected title, or benchmark regression.

## 10. Open questions and unverified items

- No multi-GPU hardware was available for this report; no AFR/SFR/peer-copy numbers are reported. The methodology above is a plan, not a result.
- Vendor extension exposure (NVIDIA/AMD/Intel) is empirical. The gpuinfo percentages are community submissions, not a guarantee for a specific driver/OS build. Query at runtime. [41][42]
- P2P DMA on Windows Vulkan is not established by the sources reviewed. CUDA documents peer access on Windows, but Vulkan's portable mechanism is device-group peer memory; do not generalize CUDA behavior to Vulkan.
- Resizable BAR's effect is title-dependent; NVIDIA's article reports both gains and regressions. [38]
- D3D12 cross-adapter sharing was measured in T-042 on this machine: a copy-only row-major Texture2D worked on all six directions, with median effective rates of 1,544-4,068 MiB/s. Microsoft documents cross-adapter resources as system-memory-backed, so this is not peer VRAM; SRV/UAV/RTV support and true peer-VRAM/vendor P2P remain untested. [32]
- Native-Windows behavior of DXVK/VKD3D-Proton and anti-cheat interactions were not tested; upstream docs target Linux/Wine/Proton. [43][45]
- Power/thermal measurement requires vendor SDKs (NVML/ADL/IGCL) and was not implemented.
- The Molnar et al. publisher page returned HTTP 403 during verification; bibliographic data was confirmed via the search index, and no quantitative claim depends on it. [49]

## 11. References

All URLs accessed 2026-12-06 unless noted. Vulkan references are the Khronos registry reference pages; Microsoft references are Microsoft Learn.

1. Khronos, `VK_KHR_device_group_creation`, https://registry.khronos.org/vulkan/specs/latest/man/html/VK_KHR_device_group_creation.html
2. Khronos, `VkDeviceGroupDeviceCreateInfo`, https://registry.khronos.org/vulkan/specs/latest/man/html/VkDeviceGroupDeviceCreateInfo.html
3. Khronos, `VkPhysicalDeviceGroupProperties`, https://registry.khronos.org/vulkan/specs/latest/man/html/VkPhysicalDeviceGroupProperties.html
4. Khronos, `VK_KHR_device_group`, https://registry.khronos.org/vulkan/specs/latest/man/html/VK_KHR_device_group.html
5. Khronos, `vkGetDeviceGroupPeerMemoryFeatures`, https://registry.khronos.org/vulkan/specs/latest/man/html/vkGetDeviceGroupPeerMemoryFeatures.html
6. Khronos, `VkDeviceGroupSubmitInfo`, https://registry.khronos.org/vulkan/specs/latest/man/html/VkDeviceGroupSubmitInfo.html
7. Khronos, `VkDeviceGroupRenderPassBeginInfo`, https://registry.khronos.org/vulkan/specs/latest/man/html/VkDeviceGroupRenderPassBeginInfo.html
8. Khronos, `VkDeviceGroupPresentCapabilitiesKHR`, https://registry.khronos.org/vulkan/specs/latest/man/html/VkDeviceGroupPresentCapabilitiesKHR.html
9. Khronos, `VkDeviceGroupPresentModeFlagBitsKHR`, https://registry.khronos.org/vulkan/specs/latest/man/html/VkDeviceGroupPresentModeFlagBitsKHR.html
10. Khronos, `VK_KHR_external_memory_win32`, https://registry.khronos.org/vulkan/specs/latest/man/html/VK_KHR_external_memory_win32.html
11. Khronos, `VK_KHR_external_semaphore_win32`, https://registry.khronos.org/vulkan/specs/latest/man/html/VK_KHR_external_semaphore_win32.html
12. Khronos, `VK_KHR_external_fence_win32`, https://registry.khronos.org/vulkan/specs/latest/man/html/VK_KHR_external_fence_win32.html
13. Khronos, `VK_KHR_external_memory_capabilities`, https://registry.khronos.org/vulkan/specs/latest/man/html/VK_KHR_external_memory_capabilities.html
14. Khronos, `VkExternalMemoryHandleTypeFlagBits`, https://registry.khronos.org/vulkan/specs/latest/man/html/VkExternalMemoryHandleTypeFlagBits.html
15. Khronos, `VkExternalMemoryProperties`, https://registry.khronos.org/vulkan/specs/latest/man/html/VkExternalMemoryProperties.html
16. Khronos, `vkGetPhysicalDeviceExternalBufferProperties`, https://registry.khronos.org/vulkan/specs/latest/man/html/vkGetPhysicalDeviceExternalBufferProperties.html
17. Khronos, `vkGetPhysicalDeviceExternalSemaphoreProperties`, https://registry.khronos.org/vulkan/specs/latest/man/html/vkGetPhysicalDeviceExternalSemaphoreProperties.html
18. Khronos, `VK_EXT_pci_bus_info`, https://registry.khronos.org/vulkan/specs/latest/man/html/VK_EXT_pci_bus_info.html
19. Khronos, `VkPhysicalDevicePCIBusInfoPropertiesEXT`, https://registry.khronos.org/vulkan/specs/latest/man/html/VkPhysicalDevicePCIBusInfoPropertiesEXT.html
20. Khronos, `VkPhysicalDeviceLimits`, https://registry.khronos.org/vulkan/specs/latest/man/html/VkPhysicalDeviceLimits.html
21. Khronos, `VkQueueFamilyProperties`, https://registry.khronos.org/vulkan/specs/latest/man/html/VkQueueFamilyProperties.html
22. Khronos, `VkPhysicalDeviceMemoryProperties`, https://registry.khronos.org/vulkan/specs/latest/man/html/VkPhysicalDeviceMemoryProperties.html
23. Khronos, `VkPhysicalDeviceProperties`, https://registry.khronos.org/vulkan/specs/latest/man/html/VkPhysicalDeviceProperties.html
24. Khronos, `VkPhysicalDeviceIDProperties`, https://registry.khronos.org/vulkan/specs/latest/man/html/VkPhysicalDeviceIDProperties.html
25. Khronos, `vkCmdWriteTimestamp`, https://registry.khronos.org/vulkan/specs/latest/man/html/vkCmdWriteTimestamp.html
26. Khronos, `vkGetQueryPoolResults`, https://registry.khronos.org/vulkan/specs/latest/man/html/vkGetQueryPoolResults.html
27. Khronos, `VK_KHR_calibrated_timestamps`, https://registry.khronos.org/vulkan/specs/latest/man/html/VK_KHR_calibrated_timestamps.html
28. Khronos, `vkGetCalibratedTimestampsKHR`, https://registry.khronos.org/vulkan/specs/latest/man/html/vkGetCalibratedTimestampsKHR.html
29. Khronos, `VK_KHR_performance_query`, https://registry.khronos.org/vulkan/specs/latest/man/html/VK_KHR_performance_query.html
30. Khronos, `VK_KHR_present_wait`, https://registry.khronos.org/vulkan/specs/latest/man/html/VK_KHR_present_wait.html
31. Microsoft, "Multi-adapter systems", https://learn.microsoft.com/en-us/windows/win32/direct3d12/multi-engine
32. Microsoft, "Shared heaps", https://learn.microsoft.com/en-us/windows/win32/direct3d12/shared-heaps
33. Microsoft, `D3D12_FENCE_FLAGS`, https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ne-d3d12-d3d12_fence_flags
34. Microsoft, `D3D12_MEMORY_POOL`, https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ne-d3d12-d3d12_memory_pool
35. Microsoft, `D3D12_HEAP_FLAGS`, https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ne-d3d12-d3d12_heap_flags
36. Microsoft, "Direct3D 12 heterogeneous multiadapter sample", https://learn.microsoft.com/en-us/samples/microsoft/directx-graphics-samples/d3d12-heterogeneous-multiadapter-sample-win32/
37. GPUOpen (AMD), "Using AMD Crossfire API", https://gpuopen.com/learn/amd-crossfire-api/
38. NVIDIA, "GeForce RTX 30 Series Performance Accelerates With Resizable BAR Support", https://www.nvidia.com/en-us/geforce/news/geforce-rtx-30-series-resizable-bar-support/
39. NVIDIA, "Programming Systems with Multiple GPUs" (CUDA Programming Guide), https://docs.nvidia.com/cuda/cuda-programming-guide/03-advanced/multi-gpu-systems.html
40. NVIDIA, "GPUDirect RDMA" (CUDA documentation), https://docs.nvidia.com/cuda/gpudirect-rdma/
41. Vulkan Hardware Database, `VK_KHR_external_memory_win32` coverage (Windows), https://vulkan.gpuinfo.org/displayextensiondetail.php?extension=VK_KHR_external_memory_win32&platform=windows
42. Vulkan Hardware Database, `VK_EXT_pci_bus_info` coverage (Windows), https://vulkan.gpuinfo.org/displayextensiondetail.php?extension=VK_EXT_pci_bus_info&platform=windows
43. DXVK README, https://raw.githubusercontent.com/doitsujin/dxvk/master/README.md
44. DXVK LICENSE (zlib/libpng), https://raw.githubusercontent.com/doitsujin/dxvk/master/LICENSE
45. VKD3D-Proton README, https://raw.githubusercontent.com/HansKristian-Work/vkd3d-proton/master/README.md
46. VKD3D-Proton LICENSE (LGPL-2.1), https://raw.githubusercontent.com/HansKristian-Work/vkd3d-proton/master/LICENSE
47. D8VK repository (merged into DXVK), https://github.com/AlpyneDreams/d8vk
48. D8VK LICENSE (zlib/libpng), https://raw.githubusercontent.com/AlpyneDreams/d8vk/main/LICENSE
49. S. Molnar, M. Cox, D. Ellsworth, H. Fuchs, "A Sorting Classification of Parallel Rendering", IEEE Computer Graphics and Applications 14(4), 1994, DOI https://doi.org/10.1109/38.291528 — publisher page returned HTTP 403; bibliographic data verified via search index.
50. Microsoft, `D3D11_RESOURCE_MISC_FLAG`, https://learn.microsoft.com/en-us/windows/win32/api/d3d11/ne-d3d11-d3d11_resource_misc_flag
51. Microsoft, `IDXGIResource1::CreateSharedHandle`, https://learn.microsoft.com/en-us/windows/win32/api/dxgi1_2/nf-dxgi1_2-idxgiresource1-createsharedhandle
52. Khronos, `VK_KHR_win32_keyed_mutex`, https://registry.khronos.org/vulkan/specs/latest/man/html/VK_KHR_win32_keyed_mutex.html
53. Microsoft, `IDXGIKeyedMutex`, https://learn.microsoft.com/en-us/windows/win32/api/dxgi/nn-dxgi-idxgikeyedmutex
