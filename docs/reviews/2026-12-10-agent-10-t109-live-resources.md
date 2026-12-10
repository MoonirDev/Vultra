# Agent 10 review: T-109 second increment (ABI 6 live VB/IB/CB bundle)

Date: 2026-12-10
Reviewer: Agent 10 (independent review subagent)
Scope: commit `51ac11c` (implementation, "Add ABI 6 live VB/IB/CB resource
bundle") and `e387167` (evidence re-pin). HEAD is `e387167`; the source,
test, shader and CMake trees at HEAD are identical to `51ac11c` (verified with
`git diff --stat 51ac11c..HEAD -- src tests shaders CMakeLists.txt`, no output).
Verdict: **request fixes** for H1 and H2 before accepting the ABI 6 increment.
The opt-in path may remain experimentally retained only while the fixes are
pending, with the documentation corrected as described below.
Findings: 0 Critical, 2 High, 7 Medium, 8 Low.

## Files reviewed

- `src/translate/device_wrapper.hpp`: `LiveResourceBundle`,
  `PackLiveResourcesIntoSharedTexture`, `CompileLivePackShader`, the ABI 6
  dispatch in `PreparePostDrawReplacement`, keyed-mutex handling and cleanup.
- `src/translate/shader_probe.cpp`: `LiveBufferOffsets`, live-resource
  import/copy/bind in `RenderCapturedDrawVulkan`,
  `RenderCapturedDrawToSharedFlaggedLiveResources`.
- `src/translate/live_render.cpp`: ABI 6 export and version.
- `src/include/vultra/translate/shader_probe.hpp`.
- `src/benchmark/live_shared_harness.cpp`, `tests/vultra_tests.cpp`,
  `tests/mock_live_render_bad_abi.cpp`.
- Evidence: `docs/benchmarks/2026-12-10-t109-live-resources/`.
- Claims: `TASKS.md` (T-107/T-109), `PROJECT_STATE.md`, `BENCHMARKS.md`,
  `KNOWN_ISSUES.md` K-052c, `COMPATIBILITY.md`, `CHANGELOG.md`,
  `docs/T107_ZERO_READBACK.md`.

## Findings

### Critical

None found. The code does not modify game resources, and the post-draw flag
gate prevents a wrong replacement from reaching the game target in the cases
below.

### High

#### H1 - The first Vulkan transition of the imported D3D11 source images uses `UNDEFINED`, which discards externally written contents by spec

`src/translate/shader_probe.cpp:4588-4601` transitions the bundle image with
`oldLayout = VK_IMAGE_LAYOUT_UNDEFINED`; the ABI 5 before image does the same
at `src/translate/shader_probe.cpp:4644-4656` (`before_barrier.oldLayout`).
The Vulkan spec's "Image Layout Rules with External Memory" (Table 1,
"External Image Implied Layouts") states that an image created with
`VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT` is in
`VK_IMAGE_LAYOUT_GENERAL` when accessed externally, and "can be assumed to be
in that layout when they are accessed in Vulkan after external access." The
first transition must therefore use `oldLayout = VK_IMAGE_LAYOUT_GENERAL` to
preserve the D3D11 bytes. Using `UNDEFINED` is explicitly the transition that
causes the image contents to become poison. `VUID-VkImageCreateInfo-pNext-01443`
requires `initialLayout = VK_IMAGE_LAYOUT_UNDEFINED` at creation, so the
creation setting is correct; the first barrier is not.

The README acknowledges that the transition "may discard contents under the
Vulkan specification" and says the tested NVIDIA driver happens to preserve
them (`README.md:114-117`). That disclosure is accurate about the symptom but
frames it as an inherent limitation. It is not: the spec-correct
`GENERAL -> TRANSFER_SRC_OPTIMAL` transition is available and should be used.
This affects both the ABI 6 bundle and the ABI 5 live-before source. The flag
gate keeps a failure from corrupting the game RTV, but the feature is not
spec-correct as written and is effectively NVIDIA-driver-dependent.

**Required change:** set `bundle_barrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL`
and `before_barrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL`, keep
`initialLayout = UNDEFINED` at image creation, and re-run the validation and
in-game evidence. If the validation layer reports a layout mismatch because it
tracks the creation layout rather than the external implied layout, record
that as a layer limitation; the spec table is authoritative. Update the
README/K-052c wording to say the `GENERAL` transition is the preserving path.

#### H2 - The packing compute dispatch is not bounded by the D3D11 X-dimension limit

`src/translate/device_wrapper.hpp:4434` dispatches
`(texel_count + 255) / 256` groups without checking
`D3D11_CS_DISPATCH_MAX_THREAD_GROUPS_PER_DIMENSION` (65535, confirmed from the
Windows SDK `d3d11.h`). `texel_count = width * height` is computed at
`device_wrapper.hpp:4269-4274`; `width` is capped at 16384, so a bundle larger
than roughly 16.7 MB produces a height of at least 1024 and more than 65535
groups. The pack copies the *entire* `ByteWidth` of the live VB/IB, so a large
vertex or index buffer is realistic. `Dispatch` beyond the limit is invalid
and may be ignored or flagged by the debug layer; the function still sets
`dispatched = true`, waits for the queue, publishes the shared handle and logs
`postdraw-live-resources=prepared`; the helper may then log `applied` with a
zero flag. The flag gate prevents a wrong frame, but the ABI 6 path silently
does not work and the marker is misleading.

**Required change:** compute the group count in 64-bit and either
(a) split the work into multiple dispatches with a base-offset parameter, or
(b) return `false` with a distinct marker (for example
`postdraw-live-resources=too-large`) when
`groups > D3D11_CS_DISPATCH_MAX_THREAD_GROUPS_PER_DIMENSION`, so the ABI 5
fallback is used. Also bound `height <= 16384` and check the
`texel_count`/`packed_size`/`AlignLiveResourceSize` arithmetic for 32-bit
overflow. Add a boundary test.

### Medium

#### M1 - Compute-shader class instances are not saved or restored

`device_wrapper.hpp:4418` calls `CSGetShader(&old_shader, nullptr, nullptr)`
and `:4441` restores with `CSSetShader(old_shader, nullptr, 0)`. This drops any
class instances the game had bound to its compute shader. This is the same
state-restoration class of issue that T-108 fixed for the graphics stages
(prior review M4). The pack runs in the game's command stream before the real
draw; a game using class instances would see corrupted CS state. Save the
instance array and count, restore them, and release the references. If the
state is deliberately not supported, reject the pack when a CS with class
instances is bound rather than silently replacing it.

#### M2 - The pack is not predication-safe

`PreparePostDrawReplacement` issues `UpdateSubresource`, five
`CopySubresourceRegion` calls and a `Dispatch` without saving or disabling the
D3D11 predication state. Microsoft's `SetPredication` documentation lists
Draw, Dispatch, Copy and Update among the affected commands. If the game has a
false predicate active across the hook, the pack commands are not performed;
`WaitForD3D11Queue` still succeeds, the unpacked texture is published, and the
code logs `prepared` while the helper can log `applied` with flag 0. The
visible frame is protected by the flag, but the ABI 6 call is not actually
applied. The post-draw pass already disables predication before its test
poison clear (`device_wrapper.hpp:5060`); the pack should do the same. Save
`GetPredication`, disable it around the pack, and restore it; or fail the pack
when a predicate is active.

#### M3 - Hot-path costs are only partially documented

The new path adds, per post-draw preparation: `D3DCompile` of the pack shader
and D3D11 object creation (`device_wrapper.hpp:4184-4215`, `:4310-4388`), a
full D3D11 queue synchronization (`WaitForD3D11Queue`,
`device_wrapper.hpp:4554-4576`: event query, `Flush`, up to 5 s of `Sleep(1)`
polling), 5 s keyed-mutex acquires on both sides, and a synchronous Vulkan
call that creates a fresh `vk::Instance`/`vk::Device`/pipeline and waits on a
fence with a 5 s timeout (`shader_probe.cpp:3228`, `:3259`, `:4955`). The
README mentions the per-frame shared texture, temporary raw-view buffer,
SRV/UAV, compute shader and constant buffer, and says there is no performance
result, but it does not mention the full queue stall, the per-call Vulkan
device creation, or the 5 s timeouts. The explicit event query forces a full
queue sync; confirm whether the keyed-mutex release already provides the
required ordering before keeping both. **Required change:** document these
costs explicitly in the README, K-052c and BENCHMARKS (no performance claim is
fine; an incomplete cost description is not), and prioritize
precompiling/caching the pack shader and D3D state.

#### M4 - The bundle is packed before the ABI 6 gate

`LiveRenderLiveResourcesEnabled()` at `device_wrapper.hpp:4789` triggers the
full pack, queue wait and handle creation before
`EnsureLiveRendererLoaded`/the ABI 6 export check at `:4832-4838`. With a
stale ABI 5 helper the proxy still packs (and logs `prepared`), then uses ABI
5; with no helper it packs and then fails closed. Either way it pays a full GPU
sync and may print a misleading marker. Load the helper under the existing
mutex first and pack only when `live.abi_version >= 6` and
`live.shared_flagged_live_resources != nullptr`; otherwise skip the pack and
log a distinct reason (for example `postdraw-live-resources=abi-unavailable`).

#### M5 - The in-game evidence does not differentially prove the packed live bytes were used

The markers (`prepared`, `live-before=applied`, `live-resources=applied`,
`flag=1`, `postdraw-captured`) are present and consistent with the README. The
helper's validation gate would reject the call on validation errors, so
`applied` supports the zero-error claim if `VULTRA_LIVE_RENDER_VALIDATION=1`
was used as documented. The exact target and flag=1 demonstrate that the ABI 6
call produced the correct output for this draw, not that the packed bytes were
sourced from the live buffers: the helper still holds the captured vectors and
will upload them when `use_live_resources` evaluates false
(`shader_probe.cpp:3545-3556`), so a gate bug or silent fallback would produce
the same target. There is no negative control that perturbs a live VB/IB/CB
and requires a mismatch, and no positive ABI 6 harness test. The README admits
"no positive automated ABI 6 harness test or negative control exists yet"
(`README.md:121-123`), so this is not a doc overstatement, but it is a residual
evidence gap. Add a harness test with synthetic packed bytes and a test-only
live-buffer perturbation that must produce flag=0 (or a test-only readback of
the packed bundle). Until then, describe the live-source claim as code
inspection plus one in-game exact match, not a differential test.

#### M6 - `cleanup_check=ok` is not GPU-resource-leak evidence

`target-hash.txt:15` says `cleanup_check=ok`. `scripts/verify-cleanup.ps1`
(`:123-131`) checks staged proxy files, running game/test processes, tracked
DXBC and temporary raw outputs; it does not check D3D11/Vulkan resource
lifetimes or handle leaks. The ABI 6 code paths were inspected and look
balanced (see the lifetime note below), but the archived evidence does not
measure leaks. Also, the ABI 5 regression is only a one-line assertion in
`target-hash.txt`; there is no separate postdraw log, and the 8 MB target and
reference are external. Clarify what `cleanup_check` covers and archive the
regression log or label it as an assertion.

#### M7 - The live IA offsets, stride and index format are fetched but never passed or checked

`device_wrapper.hpp:4793-4798` obtains `stride`, `vb_offset`, `ib_offset` and
`ib_format` from the current IA state, but the ABI 6 call passes only
`vb_desc.ByteWidth` and `ib_desc.ByteWidth`. `PackLiveResourcesIntoSharedTexture`
copies the destinations from byte 0 (`:4412-4416`); the helper binds the bundle
at the *packed* offsets (`shader_probe.cpp:4707-4720`) and always uses
`VK_INDEX_TYPE_UINT16` plus the captured `draw.stride`
(`shader_probe.cpp:4493-4494`). The captured `vb.bin`/`ib.bin` are slices
starting at the capture-time IA offset (`device_wrapper.hpp:1435-1455`), and
`LoadCapturedDraw` ignores the manifest `vb_offset`/`ib_offset`, so the host
path treats the slice as offset 0. The tested draw has both offsets 0 and
stride 88, so the evidence is consistent. A draw with a non-zero live IA
offset (or a changed stride or UINT32 index format) would bind the buffer
prefix instead of the bound slice, render a mismatch (flag 0, so the game
frame is safe) and never apply. **Required change:** pack the bound slice
(`ByteWidth - offset`) so the helper's offset-0 binding matches the capture
slice, and compare the live stride and index format with the capture, failing
closed with a distinct marker when they differ. If dynamic IA state is
intended instead, the offsets/stride/format need to be passed through a new
ABI revision.

### Low

- **L1 - 32-bit size arithmetic.** `AlignLiveResourceSize`
  (`device_wrapper.hpp:3552`), the offset sums at `:4264-4268`, `texel_count`,
  `packed_size` and the `Dispatch` expression can overflow for pathological
  buffer sizes. Use checked 64-bit math and reject sizes that cannot fit the
  texture/buffer limits. This overlaps H2; H2's test should cover the
  boundary.
- **L2 - The generic capture loader ignores the manifest IA offsets.**
  `LoadCapturedDraw` (`shader_probe.cpp:1201`) does not parse
  `vb_offset`/`ib_offset`, while the capture writes `vb.bin`/`ib.bin` from the
  IA offsets (`device_wrapper.hpp:1435-1455`). The host path is correct because
  it treats the slice as offset 0; the live path does not (M7). Document that
  ABI 6 currently assumes zero IA offsets, or implement the slice handling in
  M7.
- **L3 - "applied" does not mean flag=1.** The ABI 6 branch logs
  `postdraw-live-resources=applied` on helper success
  (`device_wrapper.hpp:4850-4853`); the flag may be 0. The separate
  `postdraw-flag` line distinguishes the cases only when capture is enabled.
  Document the marker semantics.
- **L4 - Harness ABI message and coverage.** `live_shared_harness.cpp:266`
  now accepts ABI 3-6 but still reports "helper ABI is not 3-5"; the harness
  also does not resolve or call the ABI 6 export, so it cannot exercise this
  increment. Update the message and either add ABI 6 coverage or state
  explicitly that the harness remains ABI 3-4-only.
- **L5 - The helper still allocates the host-visible VB/IB/CB buffers.**
  `shader_probe.cpp:3517-3556` creates `vertex_buffer`, `index_buffer` and
  `uniform0-2` even on the live path and skips only the `memcpy`. The README
  says the host uploads are skipped and the host vectors remain; it could also
  state that the upload buffers are still allocated.
- **L6 - The helper's bundle extent check is tautological.**
  `shader_probe.cpp:11536` sets `bundle_size = bundle_width * bundle_height`,
  so the check at `:3316` cannot detect a short D3D pack. Offsets that land in
  the uninitialized tail would pass `in_bundle`. The proxy is trusted, but a
  real bundle byte size or a `<= width*height` check with a tail guard would
  make the boundary explicit.
- **L7 - Fallback wording.** The docs say ABI 5 live-before is used "only
  when the bundle is unavailable"; with a stale ABI 5 helper and
  `LIVE_RESOURCES=1`, the bundle is prepared but unused, then ABI 5 runs.
  Clarify that the fallback also applies when ABI 6 is not exported.
- **L8 - Failed-alternative claims are not archived.** The single
  shared-buffer `CreateBuffer` `E_INVALIDARG` and the all-zero direct
  buffer-to-texture copy are described in the README, BENCHMARKS and K-052c
  but no error log or artifact is archived. They are plausible and consistent
  with the D3D11 same-type rule, but should be labelled implementation notes
  rather than reproduced evidence.

## Subsystem checks (inspection)

### D3D11 packing path

The raw SRV is `R32_TYPELESS`/`BUFFEREX`/`RAW` with `NumElements =
packed_size / 4`; the UAV is `R8_UINT` on the shared texture; the temporary
buffer is created with `D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS`. The
buffer-to-buffer copies use byte coordinates and 256-byte-aligned destination
offsets, and the compute mapping (`index % width`, `index / width`) is linear
row-major, matching the Vulkan `vkCmdCopyImageToBuffer` with
`bufferRowLength = 0`. The bind flags, descriptors and copy geometry are
internally consistent; no defect was found beyond H2 (dispatch bound), M2
(predication) and M7 (IA offsets). The texture is UAV-only, which the tested
NVIDIA driver accepts for the shared NT handle; cross-vendor usage
compatibility is not validated (residual).

### Vulkan import and binding

The imported format is `VK_FORMAT_R8_UINT`, tiling `OPTIMAL`, usage
`TRANSFER_SRC`, with the memory type derived from both the image requirements
and `vkGetMemoryWin32HandlePropertiesKHR`, a dedicated allocation, and a full
image-to-buffer copy into a device-local buffer with vertex/index/uniform/
transfer-dst usage. UBO ranges are capped to the captured sizes; VB/IB are
bound at the packed offsets; the keyed mutex is acquired with key 1 and
released with key 0 in the same submit. The only import defect found is H1
(first transition layout). The image is created with `initialLayout =
UNDEFINED`, which VUID 01443 requires; the issue is the first barrier, not the
creation descriptor.

### ABI/version gates

`VultraLiveRenderAbiVersion()` returns 6 (`live_render.cpp:17-19`); the loader
rejects 0 and greater than 6 (`device_wrapper.hpp:3694-3699`); the ABI 6 export
is resolved (`:3715-3718`); the dispatch requires `live_resources_ready`,
`live_before_requested`, a before handle, `abi_version >= 6` and a non-null
export (`:4836-4838`). A failed ABI 6 call leaves `helper_ok` false and does
not retry ABI 5 (`:4849-4854`, `:4876-4900`); ABI 5 is used when the bundle was
not prepared or the ABI 6 export is missing. The unit export/null checks and
the mock ABI 7 rejection pass. No gate defect was found; M4 (packing before
the gate) and L7 (fallback wording) are the caveats.

## Resource lifetime and state restoration (inspection)

- `PackLiveResourcesIntoSharedTexture` releases the texture/UAV/buffer/SRV/
  shader/params/mutex on every creation failure and on the success path
  transfers the texture/resource/handle to `LiveResourceBundle`
  (`device_wrapper.hpp:4295-4308`, `:4471-4473`).
- `PreparePostDrawReplacement` releases `live_bundle`, the before texture/
  resource/handle, and the color/flag handles/resources on every path after
  creation (`:4889-4896`).
- The helper's `cleanup` frees the bundle image/memory and the device buffer
  (`shader_probe.cpp:3395-3403`); every early return after those allocations
  calls `cleanup`.
- The pack restores the CS shader, SRV slot 0, UAV slot 0 and CB slot 0
  (`device_wrapper.hpp:4437-4444`), but not class instances (M1) and not
  predication (M2).
- The D3D11 keyed-mutex protocol is internally consistent: producer acquire 0
  / release 1 (`:4392`, `:4445`), Vulkan acquire 1 / release 0
  (`shader_probe.cpp:4916-4926`), color/flag producer is Vulkan acquire 0 /
  release 1 and D3D consumer acquire 1 / release 0. The D3D side waits for the
  queue before publishing the handle; the helper waits for its fence before
  returning; the proxy keeps the NT handles open until the synchronous helper
  returns. No protocol violation was found.
- No GPU resource-leak measurement exists (M6); the inspection above is not a
  substitute for a leak test.

## Evidence checked

- `git status --short`: clean. `git log --oneline -8`: HEAD `e387167`,
  implementation `51ac11c`.
- `git show --stat e387167 51ac11c`: `e387167` only re-pins the evidence to
  the `51ac11c` build; `51ac11c` contains the implementation and docs.
- `git diff --stat 51ac11c..HEAD -- src tests shaders CMakeLists.txt`: empty,
  so the reviewed source is the committed source.
- Ran `build\bin\vultra_tests.exe`: **141 test(s), 0 failure(s)**. The binary
  is from the 2026-12-09 21:44:31 build, matching the evidence build window.
- `ctest` is not on `PATH` in this environment. The archived
  `build/Testing/Temporary/LastTest.log` records `vultra_tests`,
  `vultra_launcher_smoke` and `vultra_addon_host_smoke` as `Test Passed`
  (3/3). I did not rerun ctest.
- Read `ingame-postdraw-live-resources.txt`: the README markers are present,
  including `postdraw-live-resources=prepared`, `postdraw-live-before=applied`,
  `postdraw-live-resources=applied`, `postdraw-prepared`, `postdraw-flag=1`,
  `postdraw-captured`, `postdraw-applied`.
- Read `ingame-vulkan-log.txt`: 11 initialization lines, no `ERROR` or `VUID`
  lines. The log has no explicit "validation enabled" line; the zero-error
  claim is supported by the helper's validation gate only if the documented
  `VULTRA_LIVE_RENDER_VALIDATION=1` was used.
- Read `target-hash.txt`: `exact_match=True`, `mismatched_bytes=0`, build
  `2026-12-10T03:44:11Z 51ac11cbe638`, `vulkan_errors=0`,
  `cleanup_check=ok`, `tests=141 unit tests, 0 failures; CTest 3/3`.
- Read the Vulkan spec pages for
  `VUID-VkImageCreateInfo-pNext-01443` and the external-image implied-layout
  table to confirm H1.
- I did **not** rerun the in-game capture, the ABI 6 helper, the Vulkan
  validation path, the D3D11 debug layer, or `scripts/verify-cleanup.ps1`.
  The 8 MB T-109 capture/reference files are not in the repository, so their
  SHA-256 values could not be independently recomputed here. No ABI 6 harness
  or negative control exists to run.

## Residual limitations

- One game (`20 Minutes Till Dawn`), one `DrawIndexed` (index 1), one UNORM
  target, RTX 5060 only. No sRGB, no cross-vendor import, no multi-GPU.
- The live buffers are read once before the real draw; no test covers a game
  changing VB/IB/CB content between capture and the replacement draw, or
  non-zero IA offsets, a non-16-bit index format, or a different stride.
- The compute pack is not checked by the D3D11 debug layer; correctness rests
  on the exact target and the GPU flag for this one draw (H1 means the source
  bytes are spec-undefined even there; H2 is the missing large-buffer bound).
- No persistent GPU resource cache; the D3D object set and, per call, the
  Vulkan instance/device/pipeline are recreated. No performance measurement.
- The 64-byte texture upload, the disk read and the host `vb.bin`/`ib.bin`/
  `vs_cb*.bin` vectors remain; the host-visible upload buffers are still
  allocated (L5).
- No ABI 6 harness, no imported-bundle negative control, no GPU leak
  measurement, no archived ABI 5 regression log, and the target/reference
  files are external.
- The ABI 5 live-before image shares H1; the fix should cover both source
  images, not only the bundle.

## Verdict and required changes

**Request fixes before accepting the ABI 6 increment.** The opt-in path may
remain experimentally retained only while the fixes are pending, with the
README/K-052c/TASKS/BENCHMARKS claims corrected to state that the current
`UNDEFINED` transition is a driver-dependent code choice, not a spec-preserving
import, and that large bundles currently exceed the D3D11 dispatch limit.

Minimum before acceptance:

1. **H1:** use `VK_IMAGE_LAYOUT_GENERAL` as the old layout for the first
   transition of the bundle image and the ABI 5 before image; keep
   `initialLayout = UNDEFINED`; re-run validation and the in-game target.
2. **H2:** bound the dispatch groups to 65535 (or chunk the dispatch), add a
   distinct failure/fallback marker, and add a boundary test.
3. **M1/M2:** save and restore CS class instances and predication around the
   pack dispatch, or fail closed with a clear marker when those states are
   active.
4. **M7:** pass or explicitly compare the live IA offsets, stride and index
   format, and fail closed when they differ from the capture; the tested draw
   has zero offsets, so this must not remain an undocumented assumption.
5. **M3-M6:** correct the hot-path and evidence documentation, and add at
   least one differential live-resource check before the claim "the live
   VB/IB/CB bytes are used" is treated as tested rather than code-inspected.

The Low findings can be accepted as documented residuals for the experimental
retention, but they should be recorded in K-052c and the evidence README.

## Re-review addendum (2026-12-10, HEAD 55084a7)

This addendum supersedes the pre-fix verdict above.

Scope: `d0c35f5` (fixes for H1/H2/M1/M2/M4/M7 plus the layout unit test),
`7d4c233` (follow-up code comment and evidence/docs), `73876d4` (interim logs)
and `55084a7` (evidence pin). `git diff --stat 7d4c233..HEAD -- src tests
shaders CMakeLists.txt` is empty, so the reviewed source is the
`7d4c233`/`d0c35f5` code.

I ran `build\bin\vultra_tests.exe`: **142 test(s), 0 failure(s)**. `ctest` is
not on `PATH`; the archived `build/Testing/Temporary/LastTest.log` records
`vultra_tests`, `vultra_launcher_smoke` and `vultra_addon_host_smoke` as
`Test Passed` (3/3, 22:31 build); I did not rerun ctest. I read the archived
positive, poison and ABI 5 regression logs. I did **not** rerun the in-game
capture, Vulkan validation, the D3D11 debug layer or `verify-cleanup.ps1`; the
8 MB targets remain external and their hashes were not recomputed.

### Resolution status

| Finding | Status after fixes |
|---|---|
| H1 | **Resolved** in code; spec-correct; archived logs show no VUID/ERROR and the validation gate passed (not rerun). |
| H2 | **Resolved** in code; 64-bit layout bound and `too-large` fallback are correct. The unit test is over-limit/overflow/empty, not an exact-threshold test (Low). |
| M1 | **Resolved by inspection**; CS class instances are saved/restored/released. No dedicated test. |
| M2 | **Resolved by inspection**; predication is saved, disabled around `UpdateSubresource`/copies/dispatch, and restored. No dedicated test. |
| M3 | **Resolved as documentation**; hot-path costs are now stated in the README/K-052c. Performance remains unmeasured. |
| M4 | **Resolved for ABI/export**; pack is gated on ABI 6 and the export. The pack gate does not also require live-before/before-handle (Low). |
| M5 | **Resolved for the claim made** by the poison control; no automated ABI 6 harness or live-source provenance test remains (Low). |
| M6 | **Resolved as documentation**; `cleanup_check` scope is stated. No GPU-handle-leak measurement remains (Low). |
| M7 | **Resolved for the zero-offset restriction**; IA stride/offset/format are parsed and matched, with `ia-mismatch`. No mismatch test. |
| L1-L8 | L1 covered by H2; L2 handled for ABI 6 by M7; L3/L5/L7/L8 fixed in docs; L4 message fixed but no ABI 6 harness; L6 remains (Low). |

### H1 - GENERAL old layout with UNDEFINED creation

`shader_probe.cpp:4590` now sets `bundle_barrier.oldLayout =
VK_IMAGE_LAYOUT_GENERAL`, and `:4645` does the same for the ABI 5 before
image. The creation descriptors still use `initialLayout =
VK_IMAGE_LAYOUT_UNDEFINED` (`:4199` bundle, `:4092` before). This is
spec-correct: `VUID-VkImageCreateInfo-pNext-01443` requires `UNDEFINED` at
creation for an external image, while the Vulkan "Image Layout Rules with
External Memory" table says a `D3D11_TEXTURE_BIT` image is in `GENERAL` when
accessed externally and can be assumed to be in that layout when accessed in
Vulkan after external access. `GENERAL -> TRANSFER_SRC_OPTIMAL` is therefore
the preserving first transition, not a discard.

The archived `ingame-vulkan-log.txt`, `ingame-vulkan-poison-log.txt` and
`ingame-vulkan-abi5-log.txt` are 11-line initialization logs with no `ERROR`
or `VUID` lines. The successful `postdraw-live-resources=applied` and
`postdraw-live-before=applied` markers require the helper validation gate
(`shader_probe.cpp:11562-11570` and `:11478-11486`) to pass when
`VULTRA_LIVE_RENDER_VALIDATION=1` is set as documented (`README.md:92`), so
the archived evidence is consistent with validation-clean. The logs do not
contain an explicit "validation enabled" line, and I did not rerun the
validation path; this is an inference from the gate plus the archived
environment, not a fresh validation run.

### H2 - 64-bit layout/dispatch bound and the unit test

`device_wrapper.hpp:3602-3632` computes the layout in `uint64_t`, rejects
`bundle_size > UINT32_MAX`, `height > 16384`, `texel_count > UINT32_MAX`,
`packed_size > UINT32_MAX` and `dispatch_groups > 65535`, and the pack call
uses the returned `dispatch_groups` (`:4343-4346`, `:4543`) with the
`postdraw-live-resources=too-large` marker. The production bound is correct
by inspection.

`tests/vultra_tests.cpp:6642-6656` covers a normal ~1.2 MB layout (checks
`vb_offset`, `ib_offset`, `width` and `packed_size`), a 20 MB over-limit
layout, `UINT32_MAX` overflow and an all-zero layout. It does **not** exercise
the exact 65535/65536 dispatch-group transition or the 16384/16385 height
transition, and it does not assert `layout.dispatch_groups` on the success
case. The code covers the boundary; the test does not pin the exact boundary.
This is a **Low** test-coverage gap, not a code defect. README/BENCHMARKS/
K-052c call it a "boundary" test; that wording is slightly stronger than the
test's actual coverage.

### M1/M2 - class instances and predication

`device_wrapper.hpp:4498` now calls
`CSGetShader(&old_shader, old_instances, &old_instance_count)`, and
`:4552-4555` restores with the saved array/count. `:4382-4393` releases the
instances and shader on cleanup. The 256-entry array matches the D3D11 class
instance limit, and the restore handles a null shader/count.

`device_wrapper.hpp:4507-4508` calls `GetPredication` and
`SetPredication(nullptr, FALSE)` before the `UpdateSubresource`, copies and
dispatch; `:4556` restores the predicate, and `:4382-4387` restores it again
from the cleanup path if a later step fails. Microsoft's `SetPredication`
documentation lists Draw, Dispatch, Copy and Update among the affected
commands, so disabling it around the whole pack is correct.

Both fixes are complete by code inspection. No unit test or in-game state
exercises a compute shader with class instances or an active predicate; these
remain **Low** verification gaps.

### M4 - ABI 6 gating

`device_wrapper.hpp:4902-4912` loads the helper under `live.mutex` and only
packs when `abi_version >= 6` and `shared_flagged_live_resources` is non-null;
otherwise it logs `postdraw-live-resources=abi-unavailable` and the ABI 5 path
remains. The positive log shows `live-render-abi=6` before
`postdraw-live-resources=prepared`, and the ABI 5 regression with
`LIVE_RESOURCES=0` does not pack. The ABI/export gate is complete.

Residual **Low**: the pack gate does not also require
`live_before_requested && before_handle != nullptr`, which the ABI 6 call
condition at `:4971-4973` does require. With `LIVE_RESOURCES=1` but
`LIVE_BEFORE=0`, or after a failed before copy, the proxy still performs the
full pack and then does not use it. The `load_error` from the gate is also
discarded; the later generic error can obscure the actual load failure.

### M7 - IA metadata

`LoadReplacementCapture` now parses `stride`, `vb_offset`, `ib_format` and
`ib_offset` when the manifest provides them (`device_wrapper.hpp:3213-3266`).
The ABI 6 pack requires `state->ia_metadata`, exact live/captured stride and
IB format, matching offsets, and zero `vb_offset`/`ib_offset`
(`:4932-4937`); otherwise it logs `postdraw-live-resources=ia-mismatch`. The
positive log's draw has stride 88 and zero offsets, and the pack prepared.
This resolves M7 for the documented zero-offset restriction.

Residual **Low**: the `ia-mismatch`, `abi-unavailable` and `too-large` paths
have no unit or in-game exercise; the check is code-inspected. Non-zero IA
offsets are rejected rather than packed as a slice, which is documented but
remains untested.

### Poison control and ABI 5 regression

The poison control is real differential evidence for the claim the README
makes: `VULTRA_LIVE_RENDER_LIVE_RESOURCES_POISON=1` flips the high byte of the
first used index during the pack (`device_wrapper.hpp:4511-4514`; shader
`:4280-4285`), and `ingame-postdraw-live-resources-poison.txt` logs
`postdraw-live-resources=poison`, `prepared`, `live-before=applied`,
`live-resources=applied`, `postdraw-flag=0`, `postdraw-captured` and
`postdraw-applied`. The positive run logs `flag=1`. A helper that ignored the
packed bundle and used the captured host vectors would not see the poison and
should still produce flag=1, so the poison run supports "the packed live index
bytes feed the replay and a mismatch is contained."

It does not prove the pack's source was the live D3D buffer rather than an
identical captured byte stream; the README's caveat says this, and the source
provenance remains code inspection. The poison target "unchanged" claim is
only in `target-hash.txt:15`, not a per-run SHA-256 artifact. The poison offset
(`ib_offset + 13`) is specific to this capture's `start_index=6`; it is
test-only and documented as such.

The ABI 5 regression log is archived: `live-render-abi=6`,
`postdraw-live-before=applied`, `postdraw-prepared`, `postdraw-flag=1`,
`postdraw-captured`, `postdraw-applied`, with no live-resources markers, which
is consistent with `LIVE_RESOURCES=0`. The exact target is asserted in
`target-hash.txt:16`, not in a separate per-run hash. This is sufficient as an
archived regression marker, but not independently recomputable here.

### Remaining findings and verdict

No remaining **Critical** or **High** code findings. I do not consider any
remaining item a code **Medium**; the residuals are documentation and test/
evidence coverage:

- **Low - ABI 5 documentation is stale about the shared H1 fix.** `K-052b`
  (`KNOWN_ISSUES.md:555-558`), the first-increment text in `TASKS.md:183`,
  `PROJECT_STATE.md:175`, `BENCHMARKS.md:1403`, `COMPATIBILITY.md:48` and
  `CHANGELOG.md:1324` still describe the ABI 5 before image as `UNDEFINED`
  layout. The code now uses `GENERAL` for the before image; the ABI 5
  regression in this evidence set exercises it. The live-before README
  (`docs/benchmarks/2026-12-10-t109-live-before/README.md:64-68`) is updated;
  the summary docs should follow.
- **Low - Exact H2 boundary not tested.** Add 65535/65536 dispatch-group and
  16384/16385 height cases, and assert `dispatch_groups` on a success case.
- **Low - Poison/ABI 5 target hashes.** The poison target-unchanged and ABI 5
  exact-target claims are summarized in `target-hash.txt`, not archived as
  per-run hashes.
- **Low - H1 validation evidence line.** The Vulkan logs contain no VUIDs but
  no explicit validation-enabled line; the gate plus README environment is the
  basis for "validation-clean."
- **Low - Residual test gaps.** No dedicated tests for CS class instances,
  predication, `ia-mismatch`, `abi-unavailable`, `too-large` or the poison
  offset; no automated ABI 6 harness; no GPU-handle-leak measurement.
- **Low - Residual code hygiene.** `AlignLiveResourceSize` at
  `device_wrapper.hpp:3580` is now unused; the helper's `bundle_size =
  width * height` at `shader_probe.cpp:11536` still makes the extent check at
  `:3316` tautological; the pack gate could also include live-before/before
  handle; the M4 `load_error` is discarded.

**New verdict: accept experimental retention.** The H1/H2/M1/M2/M4/M7 code
fixes are present and correct by inspection and unit execution, the 142-test
suite passes, the positive and poison runs are archived, and the ABI 5
regression is archived. The remaining Lows are documentation, exact-boundary
test coverage and evidence hygiene, not blockers for the opt-in experimental
path. The ABI 5 summary docs should be corrected before the shared H1 fix is
described as fully documented.
