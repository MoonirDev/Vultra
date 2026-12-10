# Agent 10 review: T-109 fifth increment (live depth-target capability preflight)

Date: 2026-12-10
Reviewer: Agent 10 (independent Security/Compatibility/Review subagent)
Scope: `d678c46` (implementation) and `683f788` (pinned evidence); HEAD is `683f788`.
The reviewed source is `d678c46`; `git diff --stat d678c46..HEAD -- src tests` is
empty, so the pinned evidence corresponds to the reviewed source. No
implementation files were modified by this review.

Verdict: **request fixes before acceptance.** The depth preflight itself is a
reasonable test-only, fail-closed capability slice: it runs only on the captured
depth pair, returns before the shared color/flag/before objects are created, and
the caller executes the real draw. However, H1 is a concrete KMT handle-lifetime
and API-contract defect, and H2 is an unsupported "re-review accepted" claim in
project state. I would accept experimental retention after H1/H2 and the Medium
documentation corrections; I do not accept this increment as evidence for a
wired depth renderer.

Findings: 0 Critical, 2 High, 7 Medium, 7 Low.

## What I ran / did not run

- Ran `build\bin\vultra_tests.exe` at HEAD: **144 tests, 0 failures**, including
  `live_depth_bundle_layout`.
- Read the pinned proxy/Vulkan logs and the T-109/T-107 claims.
- Did **not** rerun the in-game capture, CTest, Vulkan validation, the D3D11
  debug layer, or `verify-cleanup.ps1`. Nothing below should be read as a
  validation-clean or GPU-handle-leak-clean result.

## 1. Legacy shared depth creation

The implementation follows the path documented in the evidence:

- The evidenced source is the game DSV texture, format 19
  (`R32G8X24_TYPELESS`) with a format-20 (`D32_FLOAT_S8X24_UINT`) view.
  `CreateSharedDepthTarget` requires the view format to be 20 and checks
  non-zero dimensions, single-sample, 1-mip/1-array input; it does not check a
  specific extent (`src/translate/device_wrapper.hpp:4643-4656`).
- The copy destination is created with `Usage=DEFAULT`, `BindFlags=0`,
  `CPUAccessFlags=0`, and `MiscFlags=D3D11_RESOURCE_MISC_SHARED`
  (`:4657-4663`), followed by `CopyResource` and `WaitForD3D11Queue`
  (`:4673-4678`), then `IDXGIResource::GetSharedHandle` (`:4679-4689`).
- This is the legacy KMT route, not `SHARED_NTHANDLE`. The direct NT route is
  reported as `E_INVALIDARG`; the code does not use it.
- `D3D11_RESOURCE_MISC_SHARED` and `D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX` are
  mutually exclusive, and the code correctly uses only `SHARED`; there is no
  keyed mutex. The D3D11 queue wait is one-way: it orders the copy before the
  Vulkan import (`README.md:24`).

Within that route, the format/dimension checks, `CopyResource`, queue wait and
KMT handle lookup are correct for the tested capture. The lifetime handling is
not: **H1**. The route is also runtime-unvalidated and single-vendor: **M1**.
The comment and unused fields describe a different (keyed-mutex/NT-handle)
design: **M2**. There is no reverse synchronization or handle-lifetime plan for
the future renderer: **M5**.

## 2. Vulkan KMT probe

`ProbeLiveDepthKmtImport` (`src/translate/shader_probe.cpp:11574-11716`) selects
the matching LUID, creates a fresh Vulkan 1.2 instance/device with external
memory enabled, queries `VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_KMT_BIT`
for `VK_FORMAT_D32_SFLOAT_S8_UINT` with `TRANSFER_SRC`, creates an external
image, queries KMT memory-handle properties, selects a compatible memory type,
imports with a dedicated allocation, binds, frees and destroys (`:11605-11716`).
The handle type matches the KMT handle and the Vulkan format matches the
format-20 depth view; the probe keeps the D3D11 texture alive while the handle
is used.

What it actually proves is narrower than "the depth import works": it proves
that **this fresh device** can query importability and bind the KMT handle. It
does not transition the image from the D3D11-implied `GENERAL` layout (it uses
`initialLayout=UNDEFINED` and never submits a transition, `:11636-11650`), copy
the depth aspect, render, read back, sample, use the image as a depth attachment,
or validate the stencil aspect of the combined D32S8 image. It also runs with
validation disabled (`:11584-11587`). Those are **M4**; the fresh-device and
one-way-wait costs/lifetime are **M5**.

## 3. Preflight behavior

The branch is correctly scoped:

- It is entered only when the caller has already matched the captured draw
  (`ReplacementMatchesDraw` checks args, viewport, topology, scissor and the
  captured VS/PS pair) and only when
  `VULTRA_LIVE_RENDER_LIVE_DEPTH_PREFLIGHT=1` and the state hashes are the depth
  pair (`src/translate/device_wrapper.hpp:5189-5192`).
- It reads the current DSV and depth texture, calls
  `CreateSharedDepthTarget`, optionally calls the helper probe, then returns
  `false` (`:5192-5245`). This is **before** the shared color texture, flag
  texture, shared handles, live-before object and live-resource bundle are
  created (`:5247-5370`).
- The caller releases the partially initialized `PostDrawReplacement` and
  executes the original draw (`:2910-2934`); `postdraw_prepared` remains false,
  so `ApplyPostDrawReplacement` is not called.

This supports the "no replacement / real draw intact" claim by code inspection.
The pinned log shows the matching depth pair recurring and 10 `prepared` lines
with 9 observed imports; the 10th probe has no result because the process was
killed. The log has no frame-reset/candidate markers, so the "frame ordinal 1"
claim is not directly visible in this artifact; it relies on the prior per-frame
increment. The 10th `prepared` also has no `postdraw-error` line, so "each
prepare returned false" is not literally in the log. See **M6**.

The failure reporting is misleading: if `EnsureLiveRendererLoaded` fails or the
KMT probe returns 0, `preflight_ok` is still true and the caller is given
`"live depth renderer not wired"` (`:5218-5244`), masking the actual helper/
probe failure. See **M3**.

## 4. Depth bundle layout

`ComputeLiveDepthBundleLayout` matches the captured depth draw's VGIR resources:
VB sizes 48/32/20, IB 12, CB sizes 48/176/368/32
(`docs/benchmarks/2026-12-08-depth-background-vgir.json`). The computed offsets
are 0/256/512 for the VBs, 768 for the IB, 1024/1280/1536/2048 for the CBs, with
a 2304-byte bundle, 2304x1 packing, and 9 dispatch groups. The unit test uses
those exact values and checks the null/huge rejection paths
(`tests/vultra_tests.cpp:6654-6676`); the test passes.

The layout is correct for this capture, but it is **not wired into the
preflight**; only the test exercises it. That is acceptable if documented as a
layout helper, but it must not be read as evidence that the live three-VB/
four-CB bundle path has been exercised. The test also lacks 4-CB overflow,
zero-size IB, and null-`out` boundary cases. See **L4/L5**.

## 5. Docs and claims

The central claim is accurate: README (`:3-5`, `:29-33`), COMPATIBILITY
(`COMPATIBILITY.md:51`), K-052f (`KNOWN_ISSUES.md:671-685`), BENCHMARKS
(`BENCHMARKS.md:1536-1555`), CHANGELOG (`CHANGELOG.md:1425-1438`) and
`docs/T107_ZERO_READBACK.md:80-83` all say the specialized depth renderer is
not wired, the preflight returns false, and the real draw runs. They do not
claim a replacement or cross-frame depth cache hit.

The overstatement is elsewhere: TASKS (`TASKS.md:183`) and PROJECT_STATE
(`PROJECT_STATE.md:176`) append "the review noted ... re-review accepted
experimental retention (residual Lows in K-052e)" to the fifth increment.
K-052e is the fourth increment (`KNOWN_ISSUES.md:642`), and K-052f explicitly
says "review requested" (`:671-685`). This note is the independent review
requested there; no prior fifth-increment review note exists. See **H2**.

Secondary evidence wording is loose: `0 failures` counts observed failures, not
the unknown 10th probe; "each prepare returned false" is 9/10 in the log; and
the "frame ordinal 1" claim lacks frame markers. See **M6**. The renderer and
compatibility limits are also incomplete in the summary docs. See **M7**.

## Findings

### High H1 - KMT shared handle is closed with `CloseHandle`

`LiveDepthTarget::Release` calls `CloseHandle(handle)`
(`src/translate/device_wrapper.hpp:4609-4613`). The handle is returned by
`IDXGIResource::GetSharedHandle` (`:4679-4689`) and is a **KMT handle, not an NT
handle**. Microsoft's `GetSharedHandle` documentation states that this handle is
not an NT handle and must not be used with `CloseHandle`, `DuplicateHandle`, etc.
`live_depth.Release()` is called on every successful preflight (`:5238`).

Impact: API-contract violation and an unsafe lifetime operation. No failure was
observed in the pinned run, but the operation is not valid for this handle
type; if the value collides with a real handle, it could close an unrelated
object. It also prevents a correct ownership model for the future renderer.

Required fix: treat the KMT handle as borrowed/non-owning. Remove `CloseHandle`;
keep the D3D11 texture alive for as long as the handle or imported
`VkDeviceMemory` is used. If an NT-handle path is added later, use
`IDXGIResource1::CreateSharedHandle` and give that handle its own `CloseHandle`
owner. Do not populate `LiveDepthTarget::resource`/`mutex` unless those objects
are actually used.

### High H2 - Project state claims a fifth-increment review acceptance that did not happen

`TASKS.md:183` and `PROJECT_STATE.md:176` place "re-review accepted experimental
retention (residual Lows in K-052e)" after the fifth-increment description.
K-052f says "review requested" and describes this increment as unreviewed;
K-052e is the fourth increment. This is a false/misleading project-state claim
and conflicts with the independent-review rule.

Required fix: mark the fifth increment "under review" / "review requested", move
the fourth-increment acceptance text to the K-052e paragraph, and cite this
review only after the findings are closed. Do not claim acceptance on behalf of
a review that has not happened.

### Medium M1 - Legacy depth sharing is runtime-unvalidated and single-vendor

The code relies on `D3D11_RESOURCE_MISC_SHARED` without `SHARED_NTHANDLE`
(`device_wrapper.hpp:4657-4661`). Microsoft's `D3D11_RESOURCE_MISC_SHARED_NTHANDLE`
documentation warns that without that flag the runtime does not strictly
validate shared resource parameters, so behavior is undefined and may vary by
driver. The evidence is one RTX 5060/NVIDIA (Vulkan 1.4.357) run; there is no
AMD, Intel or WARP coverage. The docs say "legacy ... works" without that scope
(`README.md:20`, `COMPATIBILITY.md:51`).

Required fix: scope the claim to the tested adapter/driver, add a compatibility
caveat in README/K-052f/COMPATIBILITY, and do not promote the legacy depth route
to a general fallback until AMD/Intel/WARP (or at least the RTX 3050/AMD iGPU)
have been tested.

### Medium M2 - Comment and struct describe a keyed-mutex NT-handle path that does not exist

The comment at `device_wrapper.hpp:4632-4633` says "keyed-mutex shared NT-handle
texture", and `LiveDepthTarget` contains `IDXGIResource1* resource` and
`IDXGIKeyedMutex* mutex` (`:4602-4603`). The implementation actually queries
`IDXGIResource` and uses the legacy KMT handle; neither field is ever populated.
A future renderer could reasonably try `AcquireSync` on a null mutex or assume
the handle is an NT handle.

Required fix: describe the real design (legacy `D3D11_RESOURCE_MISC_SHARED` KMT
handle, no keyed mutex, handle tied to the texture), and remove or clearly mark
the unused `resource`/`mutex` fields. If a keyed-mutex path is added, make it a
separate owning type with the correct flags and cleanup.

### Medium M3 - Probe/helper failure is reported as "renderer not wired"

`preflight_ok` only records that the D3D11 shared texture was created, copied
and given a handle (`device_wrapper.hpp:5210-5211`). If
`EnsureLiveRendererLoaded` fails or `probe_depth_kmt` returns 0, the code still
sets `*error` to `"live depth renderer not wired"` (`:5218-5244`). The caller
then logs `postdraw-error=live depth renderer not wired`, which hides the actual
load/probe failure from the mandatory error line.

Required fix: distinguish "preflight D3D11 path failed", "helper unavailable",
"probe failed" and "renderer not wired". Preserve the load/probe error string
and log a distinct `postdraw-live-depth=preflight-*` result.

### Medium M4 - Probe proves import/bind only; the docs understate the unproven steps

`ProbeLiveDepthKmtImport` uses a fresh Vulkan device with validation disabled
(`shader_probe.cpp:11584-11587`), `TRANSFER_SRC` only, `initialLayout=UNDEFINED`
(`:11610-11650`), and imports/binds with a dedicated allocation (`:11691-11716`).
It does not transition from the D3D11-implied `GENERAL` layout, copy the depth
aspect, render, read back, sample, use the image as a depth attachment, validate
the combined D32S8 stencil aspect, or use the helper's actual device. On the
D3D11 side, `CopyResource` is void and the D3D11 debug layer is off, so a
silently dropped or incorrect copy would not be detected either. The README
says it does not render or read back (`README.md:33`), which is honest, but
"What remains" (`:76-83`) does not list these missing proof steps, and
`kmt-import-ok` can too easily be read as "the depth import is ready for the
renderer".

Required fix: add an explicit "proves/does not prove" block to the README and
K-052f: import/bind succeeds on a fresh device; no layout transition, no
`vkCmdCopyImage`, no content check, no stencil check, no render, no validation,
not the helper device.

### Medium M5 - No reverse synchronization or handle-lifetime plan for a wired renderer

The legacy `SHARED` route cannot be combined with `SHARED_KEYEDMUTEX`
(mutually exclusive), so the code has no keyed mutex. `WaitForD3D11Queue` only
orders the D3D11 copy before the probe; it does not synchronize a future Vulkan
read against the next D3D11 write. The KMT handle is tied to the D3D11 texture,
and Vulkan's non-NT import does not add a reference; the preflight releases the
texture immediately after the probe (`:5238`). A wired renderer must keep the
texture alive or duplicate/own the resource and use a fence/double-buffer (or
another cross-API synchronization plan).

The queue wait also blocks up to 5000 ms (`:5075-5097`) and runs on every
matched depth draw; the preflight creates a new texture, copies about 16.6 MB
(1920x1080 D32S8) and creates a Vulkan instance/device each time. That is acceptable for a test-only
capability probe but must be documented as such. Add reverse-sync/lifetime and
cost to "What remains".

### Medium M6 - Pinned evidence is overstated in minor but repeatable ways

The proxy log has 10 `postdraw-live-depth=prepared`, 9 `kmt-import-ok` and only
9 `postdraw-error=live depth renderer not wired` lines
(`docs/benchmarks/2026-12-10-t109-depth-preflight/ingame-depth-preflight.txt`).
The final `prepared` has no probe or error result, so "0 failures" is an
observed-failure count, not a statement about all 10. `README.md:59-64` says
"Each prepare then logged `postdraw-error` ...", which is 9/10. The same log has
no `postdraw-frame-reset`/`postdraw-candidate` markers, so "frame ordinal 1"
(`README.md:66-68`) is not directly visible; it relies on the prior per-frame
increment. The claim that the real draw ran is code-inspected, not frame-capture
evidence.

Required fix: say "9/9 observed imports succeeded; the 10th prepare's probe
outcome is unknown", "9/10 logged the error", and either add frame-log markers
or cite the prior evidence for the ordinal claim. Do not describe the frame as
visually intact without a capture or debug-layer check.

### Medium M7 - Renderer/compatibility limits are incomplete in the summary docs

README and K-052f mention the missing renderer, but the compatibility/TASKS
summary should also record: D32S8 only; single-sample; 1 mip/1 array; 1920x1080;
one RTX 5060/NVIDIA adapter (Vulkan 1.4.357); no AMD/Intel/WARP; probe uses a
fresh device with validation off; no D3D11 debug layer; no GPU handle-leak
measurement; no layout-transition/copy/render; no keyed mutex; no reverse sync; per-frame
texture copy plus Vulkan instance/device creation. Some of these are implied by
`README.md:74-83`, but they are not in `COMPATIBILITY.md:51` or K-052f and are
easy to miss. Add a compact limits block and link it from TASKS.

### Low L1 - Early format-unsupported return leaves `*out` untouched

`CreateSharedDepthTarget` returns at `device_wrapper.hpp:4645-4656` without
calling `out->Release()` or clearing `*out`. The current caller uses a fresh
`LiveDepthTarget`, so there is no observed leak, but reuse of the helper would
leak or retain a stale handle. Reset `*out` at entry or release on every failure.

### Low L2 - No positive automated test for the preflight or probe

The only new unit test covers the layout. There is no automated positive test
for `CreateSharedDepthTarget`, `ProbeLiveDepthKmtImport` or the helper export;
the 10-prepare evidence is manual in-game evidence. Add a GPU-gated harness test
(or a test-only D3D11 handle fixture) when practical, and record the lack of one
in the docs until then.

### Low L3 - Probe does not null-check the instance format query

`instance->loader().functions().vkGetPhysicalDeviceImageFormatProperties2` is
called without a null check (`shader_probe.cpp:11627-11629`). `Instance::Create`
already requires a 1.1-or-newer loader, so the practical risk is low, but a
loader/driver that omits the pointer would crash rather than fail closed. The
existing live paths have the same pattern; add a guard in this new entry point.

### Low L4 - The depth layout helper is not used by the preflight

`ComputeLiveDepthBundleLayout` is only exercised by
`live_depth_bundle_layout`. That is consistent with "unit-tested" but not with
an implemented live bundle path. State explicitly that the layout is a helper
for the future renderer, not part of the current preflight.

### Low L5 - Layout boundary coverage is incomplete

The test covers null input and one huge-size case, but not a 4-CB overflow,
zero IB, or null `out`. Add those cases if the helper becomes load-bearing.

### Low L6 - Probe validation is disabled despite the validation env

The evidence environment sets `VULTRA_LIVE_RENDER_VALIDATION=1`
(`README.md:48`), but `ProbeLiveDepthKmtImport` sets
`options.enable_validation = false` (`shader_probe.cpp:11584-11587`). No
validation-clean claim is made, so this is not a false claim, but the docs
should say the KMT probe is not validation-checked and the log's lack of
validation messages is not evidence of API correctness.

### Low L7 - ABI cap 6 versus the planned ABI 7

`EnsureLiveRendererLoaded` rejects ABI versions above 6
(`device_wrapper.hpp:3948-3951`), while the docs call the next step an "ABI 7
depth renderer". The probe export is an optional ABI 6 addition, which is fine
for this slice, but a future ABI 7 bump must also update the proxy cap and the
stale-DLL tests. Record that in the ABI 7 task.

## Residual limitations

- One game/draw: 20MTD depth-background draw, 1920x1080, D32S8, single-sample,
  1 mip/1 array, one immediate context/swapchain; no MSAA, other depth formats,
  array slices, deferred contexts or a second game.
- One adapter/driver: RTX 5060/NVIDIA (Vulkan 1.4.357); no RTX 3050, AMD iGPU,
  Intel, WARP or cross-vendor run. The legacy KMT depth route is
  runtime-unvalidated.
- The probe is a fresh Vulkan device with validation off; it does not prove
  layout transition, copy, content, stencil, sampling/depth-attachment usage or
  the helper's device.
- No keyed mutex and no reverse D3D11/Vulkan synchronization plan; the KMT
  handle is tied to the D3D11 texture, which the preflight releases after the
  probe.
- No D3D11 debug layer, no Vulkan validation, no GPU-handle-leak measurement;
  `verify-cleanup.ps1` covers proxies/processes/temp outputs only.
- The preflight is not wired to a depth renderer, performs an approximately
  16.6 MB copy and a Vulkan instance/device creation per matched frame, and does
  not cache the depth target or its handle.
- The 10th prepared draw's probe outcome is unknown; evidence is 10 prepared,
  9 observed imports, 9 error lines.
- Cross-frame depth cache hits, repeated KMT imports for the actual renderer,
  and an exact depth-draw replacement remain unexercised.

## Recommendation

1. Fix H1 (remove `CloseHandle` for the KMT handle; define the borrowing/
   lifetime contract) and H2 (correct the project-state acceptance claim).
2. Apply the Medium documentation fixes: scope the legacy path to the tested
   adapter/driver, correct the comment/fields, distinguish preflight/helper/
   probe failures, list the probe's unproven steps, document reverse sync and
   handle lifetime, correct the 9/10 evidence wording, and add the renderer
   limits block.
3. Then accept experimental retention of the test-only preflight. Do not treat
   it as acceptance of the ABI 7 depth renderer; that requires the layout
   transition/copy/render path, content/correctness checks, cross-vendor
   coverage, and a synchronization/lifetime design.

---

## Re-review (2026-12-10)

Scope: `6a5dc06` (fixes) and `8b9e843` (re-pinned evidence); HEAD is `8b9e843`.
`git diff --stat 6a5dc06..HEAD -- src tests` is empty, so the reviewed source is
`6a5dc06`; the evidence build is `2026-12-10T08:06:32Z 6a5dc06778ac`.

Worktree note: at review time, `src/translate/device_wrapper.hpp` and
`src/translate/shader_probe.cpp` also had uncommitted changes beyond HEAD
(including `kmt-copy-ok`, a transition/copy probe and validation-env wiring).
This addendum covers HEAD `8b9e843` only; those uncommitted changes were not
reviewed or modified.

Tests: ran `build\bin\vultra_tests.exe` at HEAD: **144 tests, 0 failures**;
`live_depth_bundle_layout` passed with the added boundary cases. I did not rerun
the in-game capture, CTest, Vulkan validation, the D3D11 debug layer or
`verify-cleanup.ps1`; the re-pinned logs were read only.

Verdict: **accept experimental retention of the test-only preflight.** This
addendum supersedes the original "request fixes" verdict. H1, H2, M1-M7 and
L1-L7 are fixed or adequately documented; no Critical, High or Medium finding
remains. One Low diagnostic residual and the documented residual limitations
remain.

### Prior findings

- **H1 fixed.** `LiveDepthTarget` now holds only the texture, borrowed handle and
  dimensions; `Release` nulls the KMT handle without `CloseHandle`
  (`device_wrapper.hpp:4600-4621`). The comments explicitly say the handle must
  not be passed to `CloseHandle`/`DuplicateHandle` and is tied to the texture
  lifetime (`:4602-4604`, `:4624-4626`). `CreateSharedDepthTarget` calls
  `out->Release()` at `:4636`; no depth-handle `CloseHandle` remains.
- **H2 fixed.** `TASKS.md:183` and `PROJECT_STATE.md:176` now say the **fourth**
  increment's re-review accepted experimental retention and that fifth-increment
  fixes are applied with re-review requested. K-052f says "review fixes applied,
  re-review requested" (`KNOWN_ISSUES.md:699-700`). No fifth-increment acceptance
  claim remains.
- **M1 fixed.** The legacy KMT claim is scoped to the RTX 5060/NVIDIA Vulkan
  1.4.357 run and explicitly marked not strictly runtime-validated, with no
  AMD/Intel/WARP coverage, in `README.md:30-33`, K-052f (`:687-688`),
  `COMPATIBILITY.md:51`, `BENCHMARKS.md:1541-1543`, `TASKS.md:183` and
  `PROJECT_STATE.md:176`.
- **M2 fixed.** The unused `resource`/`mutex` fields are gone; the struct and
  `CreateSharedDepthTarget` comments describe a legacy `D3D11_RESOURCE_MISC_SHARED`
  KMT borrowed handle with no keyed mutex (`device_wrapper.hpp:4600-4626`). The
  lookup uses `IDXGIResource` (`:4673-4683`).
- **M3 fixed in `*error`.** The exact strings are now:
  `"live depth helper unavailable"` (`:5215`),
  `"live depth KMT probe export unavailable"` (`:5218`),
  `"live depth KMT import failed: <probe error>"` (`:5228-5229`),
  `"live depth renderer not wired"` (`:5236`) and
  `"live depth preflight failed"` (`:5239`). The caller logs the value as
  `postdraw-error=` (`:2919`), so the log line carries the distinction. The
  re-pinned evidence only exercises the success path; see the Low residual below.
- **M4 fixed.** `README.md:41-60` now has a "What the probe proves and does not
  prove" block covering the D3D11-implied layout transition, copy/content,
  depth attachment/sampling/stencil, the fresh validation-disabled device,
  reverse synchronization and handle ownership. K-052f covers the same points in
  its Limits paragraph (`KNOWN_ISSUES.md:687-695`); "depth-attachment use" is
  the render-use statement there.
- **M5 fixed.** The cost/lifetime/reverse-sync limits are documented in
  `README.md:105-114`, K-052f (`:691-695`), `COMPATIBILITY.md:51` and
  TASKS/PROJECT_STATE: ~16.6 MB copy, up to 5000 ms queue wait, fresh Vulkan
  instance/device, borrowed handle released after the probe, no keyed mutex or
  reverse sync and no depth cache.
- **M6 fixed.** `README.md:86-98` and `verification.txt` now record 10 prepared,
  9 observed imports, 9 error lines, an unknown 10th outcome, and a
  code-inspected real-draw/no-replacement claim with no frame-capture claim.
  `BENCHMARKS.md:1551-1557`, `CHANGELOG.md:1437-1440`, `COMPATIBILITY.md:51`,
  K-052f (`:681-683`) and TASKS/PROJECT_STATE align. The re-pinned log confirms
  10 prepared, 9 `kmt-import-ok`, 9 `postdraw-error` lines and 0 failure lines.
- **M7 fixed.** `COMPATIBILITY.md:51` and K-052f (`:687-700`) carry the compact
  limits; `TASKS.md:183` points to K-052f. README/verification also record no
  positive automated preflight test, the future-ABI-7 layout helper, the
  validation-off probe and the ABI 6->7 cap/stale-DLL work.
- **L1 fixed.** `CreateSharedDepthTarget` resets `*out` via `out->Release()` at
  `:4636`; the format-unsupported and all later failure paths leave no stale
  handle or texture. The reset occurs after the null-argument guard, which is
  harmless for the only caller.
- **L2 fixed/documentation.** `README.md:140-142`, `verification.txt`
  (`automated_preflight_test=none`) and `COMPATIBILITY.md:51` state there is no
  positive automated test for the preflight/probe; the evidence remains manual
  in-game evidence. No automated test was added.
- **L3 fixed.** The format-query pointer is null-checked and fails closed
  (`shader_probe.cpp:11627-11633`). There is no test for the guard, but it is a
  simple fail-closed path.
- **L4 fixed/documentation.** `README.md:100-103`, K-052f (`:684-685`) and
  `BENCHMARKS.md:1558-1559` state the 3-VB/4-CB layout is a future ABI 7
  renderer helper and is not used by the preflight.
- **L5 fixed.** `tests/vultra_tests.cpp:6672-6691` adds null-CB/null-out,
  zero-total, 4-CB overflow, a 16,760,832-byte pass case (16,384x1,023,
  65,472 groups) and a 16,777,216-byte fail case (65,536 groups). The full run
  passed 144/0. The "largest" case is correct: 16,777,216 rounds to height 1,024
  and would exceed the 65,535-group dispatch limit.
- **L6 fixed/documentation.** `README.md:56-57`, K-052f (`:689`),
  `verification.txt` and `BENCHMARKS.md:1548-1549` state the probe uses a fresh
  validation-disabled device; no validation-clean claim is made.
- **L7 fixed/documentation.** `README.md:128-129`, K-052f (`:697-698`),
  `COMPATIBILITY.md:51` and TASKS/PROJECT_STATE record the future ABI cap and
  stale-DLL test move from 6 to 7; the current code still caps at 6
  (`device_wrapper.hpp:3948-3951`), as expected.

### Remaining findings

- **Low R1 (diagnostics only):** the dedicated `postdraw-live-depth` line for
  both helper-load failure and missing probe export is the same
  `kmt-probe-unavailable` (`device_wrapper.hpp:5216`, `:5219`); the exact
  distinction is only in the subsequent `postdraw-error=` line. In addition,
  `EnsureLiveRendererLoaded`'s detailed error is overwritten by the generic
  `"live depth helper unavailable"` (`:5214-5215`), and the helper/probe failure
  branches are code-inspected only because the re-pinned run exercised the
  success path. This does not affect the fail-closed behavior or the real draw;
  it only makes future failure diagnosis less specific.

No Critical, High or Medium findings remain.

### Residual limitations

These are documented in README/K-052f/COMPATIBILITY and are not new review
findings: one RTX 5060/NVIDIA adapter and one 20MTD depth draw; no AMD/Intel/
WARP; legacy KMT is not strictly runtime-validated; the probe proves import/bind
only on a fresh validation-disabled device, not layout transition/copy/content/
stencil/render on the helper device; no keyed mutex or reverse synchronization;
the borrowed KMT handle is released after the probe; no depth-target cache;
~16.6 MB copy plus Vulkan instance/device and up to 5000 ms wait per matched
draw; no D3D11 debug layer, Vulkan validation or GPU handle-leak measurement;
no positive automated preflight test; ABI cap/stale-DLL tests remain at 6; the
10th prepared draw's outcome is unknown; the real-draw/no-replacement claim is
code-inspected, not frame-captured.

### Re-review verdict

**Accept experimental retention of the test-only preflight.** Update
TASKS/PROJECT_STATE/K-052f from "re-review requested" to "re-review accepted
with residual Lows" and cite this note. Do not treat this acceptance as
validation of a wired ABI 7 depth renderer; that still requires the layout
transition/copy/render path, content/stencil checks, cross-vendor evidence,
handle lifetime/reverse sync, and the ABI 6->7 cap/stale-DLL updates.

---

## Copy-probe review (2026-12-10)

Scope: `e0c1d24` (implementation) and `fd22187` (pinned evidence); HEAD is
`fd22187`. `git diff --stat e0c1d24..HEAD -- src tests` is empty, so the reviewed
source is `e0c1d24`; the evidence build is
`2026-12-10T08:19:23Z e0c1d241a238`.

Worktree note: at review time the worktree had uncommitted source/test changes
beyond HEAD, including `shader_probe.cpp`/`.hpp`, `device_wrapper.hpp`,
`live_render.cpp` and tests (an external-image import helper and a live
depth-replay refactor). This review covers HEAD only; those changes were not
reviewed or modified.

Tests: ran `build\bin\vultra_tests.exe` at HEAD: **144 tests, 0 failures**. I did
not rerun the in-game capture, CTest, Vulkan validation, the D3D11 debug layer or
`verify-cleanup.ps1`; the pinned logs were read only.

Verdict: **accept experimental retention of the transition/copy capability.**
The 2/2 prepared/copy evidence is accepted for the tested adapter, with the
validation caveat in M1. Request M1 and M2 fixes before any ABI 7 renderer
wiring; do not treat the "0 validation errors" result as full validation proof
until M1 is fixed. No Critical or High finding; 2 Medium, 5 Low.

### 1. Transition and copy correctness

The barrier chain matches the intended resource states:

- imported image: `GENERAL` -> `TRANSFER_SRC_OPTIMAL`, aspect
  `DEPTH|STENCIL`, queue families ignored (`shader_probe.cpp:11805-11816`);
- internal image: `UNDEFINED` -> `TRANSFER_DST_OPTIMAL` (`:11817-11828`), then
  `TRANSFER_DST_OPTIMAL` -> `DEPTH_STENCIL_ATTACHMENT_OPTIMAL` (`:11839-11853`);
- copy: `DEPTH|STENCIL`, mip 0, layer 0/1, extent `{width,height,1}`
  (`:11829-11838`).

The copy is submitted and waited on the graphics queue; on success the command
buffer, fence and images are released after `vkWaitForFences`
(`:11858-11865`). The imported memory and image remain alive through the copy;
`release_images` is not called until after the fence. The same holds for the
internal image. The KMT texture is kept alive by the caller through the probe.
The memory-before-image destruction order used by `release_images` is legal for
Vulkan; no current lifetime defect was found on the success path.

The source barrier uses `srcAccessMask = 0` and `TOP_OF_PIPE`, relying on the
proxy's D3D11 queue wait to complete the shared-texture copy. That is consistent
with the earlier live-before path, but it is not a Vulkan memory dependency on
D3D11 writes; the external-image layout/visibility remains a driver-validated
assumption rather than a portable guarantee. The external image is left in
`TRANSFER_SRC_OPTIMAL` and then destroyed; the current preflight releases the
D3D11 texture afterwards, so this is not a current bug, but a wired renderer
must transition back to `GENERAL` (or otherwise synchronize) before the next
D3D11 use.

### 2. Is `vkCmdCopyImage` with `DEPTH|STENCIL` valid here?

For `VK_FORMAT_D32_SFLOAT_S8_UINT`, both aspects are present; both images are
single-sample, same format and extent, and are created with the required
transfer usages (`TRANSFER_SRC` source, `DEPTH_STENCIL_ATTACHMENT|TRANSFER_DST`
destination). The copy uses valid source/destination layouts and one layer. The
API-level operation is valid; the evidence's validation run reports no errors
on the tested adapter. It does not prove that the KMT allocation exposes valid
stencil content, nor that the copied depth/stencil values match the D3D11
source; the README/K-052f correctly list those as unproven.

### 3. Validation

The probe reads `VULTRA_LIVE_RENDER_VALIDATION`, enables validation and debug
messages on its own instance/device (`shader_probe.cpp:11584-11591`,
`:11610-11611`), and checks after the submit/wait and after image release:

```
validation && (!instance->validation_enabled() ||
               instance->validation_error_count() != 0)
```

(`:11870-11878`). The check is placed after the copy commands and wait, so
errors emitted during recording/submission/copy are counted if the validation
messenger exists. It fails when the layer is not enabled or a counted error is
nonzero.

It does **not** prove that the validation messenger exists. `Instance::Create`
sets `validation_enabled_` when the layer is available
(`src/vulkan/instance.cpp:97-101`, `:125`) but creates the debug messenger only
when `VK_EXT_debug_utils` and `vkCreateDebugUtilsMessengerEXT` are available
(`:144-160`); on messenger failure it logs a warning and continues. If the
extension is unavailable or messenger creation fails, `validation_error_count`
stays zero and the probe can report `kmt-copy-ok` with a vacuous "0 validation
errors". The 16-line `ingame-depth-copy-vulkan.log` contains no validation
layer/messenger line and no error/warning lines; `copy-ok` proves the layer was
enabled, not that errors were observable. See **M1**.

The check also runs before `device`/`instance` destruction, so cleanup errors
after the check and asynchronous validation messages are not covered. The
README's "submit/wait completes with zero validation errors" wording is scoped
to the check, but the evidence should state that it is "0 counted errors through
image release", not a complete validation-clean lifetime. See **L1**.

### 4. Evidence

The pinned proxy log has 2 `prepared`, 2 `kmt-copy-ok`, 2
`postdraw-error=live depth renderer not wired` and 0 `kmt-copy-failed` /
create/copy failure lines (`ingame-depth-copy.txt:12,15,16,20,21,22`). The
Vulkan log has 2 loader/instance/device sequences and no validation messages.
This supports **2 prepared / 2 observed copies / 0 observed failures**, and
supports "0 validation errors" only as 0 counted errors (M1).

The `ingame-depth-copy.txt` has 26 draw lines and no frame-reset/candidate
markers; the `copy_frames_captured=10` claim in `verification.txt:8` and
README:113 is not independently visible in this log. The "2 reached the draw"
part is supported by the two prepared/copy lines. No content/checksum, no
depth-attachment draw, no helper-render-device import, and no reverse
synchronization are exercised; the docs say so. The copy sample is only 2
draws on one adapter.

### 5. Lifetime/safety after the fence

On the success path the imported image/memory and internal image/memory are
released only after `vkWaitForFences`; the command buffer and fence are also
processed after the wait. The KMT handle remains borrowed from the D3D11 texture,
which the proxy releases after the probe. I found no success-path lifetime
defect.

On the failure path, the code computes `wait_result`, then frees the command
buffer, destroys the fence and releases both images **before** checking the
result (`shader_probe.cpp:11858-11868`). If `vkWaitForFences` fails for a reason
other than success (the infinite timeout means this is normally device lost),
freeing the imported KMT memory/images without a confirmed completion is not a
sound lifetime sequence. See **M2**.

### Findings

- **Medium M1 - "0 validation errors" can be vacuous without an active debug
  messenger.** `Instance::Create` can leave `validation_enabled_` true while
  creating no `VkDebugUtilsMessengerEXT` (`src/vulkan/instance.cpp:144-160`);
  `validation_error_count_` then stays zero, and the probe's check
  (`shader_probe.cpp:11870-11878`) passes. The evidence log has no messenger or
  validation-enabled line, so the result proves only that no counted errors
  were observed. Fix: expose/require the messenger as active and fail closed
  when validation is requested but messages cannot be captured; log the state.
- **Medium M2 - Cleanup runs before the fence-wait result is checked.** On
  `vkWaitForFences` failure, `FreeCommandBuffer`, `vkDestroyFence` and
  `release_images` already ran (`shader_probe.cpp:11858-11868`). A failed wait
  does not guarantee the copy has completed; freeing the imported KMT
  image/memory is unsafe outside the success path. Fix: check `submit_result`
  and `wait_result` before cleanup; on failure call `vkDeviceWaitIdle` or leave
  the resources for process teardown.
- **Low L1 - Validation scope is limited to the check point.** The check is
  after image release but before device/instance destruction; cleanup errors and
  asynchronous messages after the check are not counted. The docs should say
  "0 counted validation errors through image release", not imply a full
  validation-clean lifetime.
- **Low L2 - The "10 frames captured" claim is not visible in the pinned log.**
  `ingame-depth-copy.txt` has 26 draw lines and no frame markers; 2 prepared/copy
  lines support only "2 reached the draw". Add frame markers/capture metadata or
  remove the 10-frame count from README:113 and `verification.txt:8`.
- **Low L3 - The README top evidence build is stale for the copy run.**
  `README.md:64` still says build `6a5dc06` (the import-only run); the copy
  section uses `e0c1d24` (`:112-114`). `verification.txt` separates
  `import_only_build` and `copy_build`, but the README should label the top
  section import-only to avoid confusion.
- **Low L4 - Command-buffer begin/end failures are not checked.**
  `vkBeginCommandBuffer` and `vkEndCommandBuffer` return values are ignored
  (`shader_probe.cpp:11802`, `:11854`); a recording failure would be deferred to
  submit/validation. Check them before submitting.
- **Low L5 - The external image is not returned to `GENERAL` before
  destruction.** The current preflight releases the D3D11 texture, so there is no
  current use-after-layout bug, but a wired renderer must restore/coordinate the
  external layout before the next D3D11 write. The docs mention reverse
  synchronization but not this layout hand-back. This is a future-renderer
  requirement, not a defect in this test-only probe.

### Residual limitations

The 2/2 sample is one RTX 5060/NVIDIA adapter (Vulkan 1.4.357), one depth draw,
1920x1080 D32S8; no AMD/Intel/WARP, no other depth formats/samples/layers. No
content/checksum or stencil-value comparison; no depth-attachment draw; no
helper-render-device import; no reverse synchronization or layout hand-back; no
keyed mutex; no depth cache; ~16.6 MB copy plus internal image and Vulkan
instance/device per matched draw; no D3D11 debug layer, no GPU handle-leak
measurement; no positive automated copy test; the 10th import-only probe outcome
remains unknown. These are documented in README/K-052f/COMPATIBILITY and are not
new acceptance blockers for the experimental slice.

### Copy-probe verdict

**Accept experimental retention of the transition/copy capability.** The 2/2
copies and 0 observed failures are accepted for the tested adapter. **Request M1
and M2 fixes before the ABI 7 renderer**: M1 because the validation-clean claim
is not reliable without a guaranteed debug messenger, and M2 because cleanup
must not precede a confirmed fence wait. After those fixes, the remaining Lows
are documentation/robustness items, not blockers for this test-only slice. This
acceptance does not cover copied content, depth-attachment rendering, helper-
device import, reverse synchronization, or cross-vendor behavior.

---

## ABI 7 review (2026-12-10)

Scope: `7c83410` (implementation) and `1e030ac` (evidence/docs); HEAD is
`1e030ac`. `git diff --stat 7c83410..HEAD -- src tests` is empty; evidence build
is `2026-12-10T08:45:19Z 4b0a111cb8f5` (the review-note commit after the
implementation). The copy-probe M1/M2 fixes are present in
`ProbeLiveDepthKmtImport` (`7c83410`); the live path still lacks them (M1/M2).

Tests: ran `build\bin\vultra_tests.exe` at HEAD: **144 tests, 0 failures**. I did
not rerun the in-game capture, CTest, Vulkan validation, the D3D11 debug layer or
`verify-cleanup.ps1`; the pinned logs were read only. The worktree was clean and
no implementation files were modified.

Verdict: **request fixes before accepting the ABI 7 wrapper as experimental
retention.** The tested adapter produced a strong 8/8 `flag=1` result and the
import/copy/keys/ownership design is largely correct, but the live helper misses
the validation-messenger and fence-failure safeguards that the copy probe just
added, does not verify the keyed-mutex extension, and an ABI 6 test tool remains
stale. No Critical or High finding; 4 Medium, 6 Low.

### What is correct

- **Imports/usages/layouts.** Shared color/flag use `TRANSFER_DST`, before/depth
  use `TRANSFER_SRC`; the KMT depth is transitioned `GENERAL` ->
  `TRANSFER_SRC_OPTIMAL` and copied (`DEPTH|STENCIL`) into the internal
  attachment, then the internal image proceeds
  `UNDEFINED` -> `TRANSFER_DST` -> `DEPTH_STENCIL_ATTACHMENT`. The render pass,
  BC3 chain, three VBs/IB/four VS CBs and blend/depth state match the captured
  draw. The live before image is copied into the internal color before the
  draw; the internal color is copied to the shared color and back to `GENERAL`.
- **Keyed-mutex keys/order.** Helper: color acquire 0/release 1, flag 0/1,
  before 1/0 (`shader_probe.cpp:8618-8629`). Proxy: before acquire 0/release 1
  (`device_wrapper.hpp:5292-5295`), flag readback acquire 1/release 1
  (`:5333-5336`), Apply acquires color/flag 1 (`:5787-5794`) and releases both
  with 0 (`:5939-5940`). This is consistent; I found no deadlock or key-order
  defect.
- **Ownership.** `post->color`/`post->flag` are created directly into `post`;
  helper resources/handles are released after the synchronous helper call;
  `before_texture` is released; the borrowed KMT depth is released after the
  helper; `post->target`/`target_rtv` are set before the branch. On helper or
  shared-texture failure the caller's `postdraw.Release()` cleans the partial
  objects. `MakePostDrawObjects` creates the SRVs/states and `post->active` is
  set only after success; Apply releases `post` at the end.
- **Checksum/flag.** The checksum source is the rendered internal color, copied
  to a buffer sized `draw.before.size()`; the expected values are
  `state->expected_gpu_checksum` computed from `rtv_after.bin` (same
  8,294,400-byte extent in this capture). The flag shader compares the four
  sums and writes the 1x1 flag. I found no stale-data path: checksum, flag copy,
  keyed submission and wait are ordered in one command buffer. `flag=1` proves
  the 4x32-bit checksum match, not byte-exact pixels or the final presented
  frame.
- **ABI.** `VultraLiveRenderAbiVersion` returns 7; the proxy cap is 7; the ABI
  test expects version 7, the new export and null rejection; the bad-ABI mock
  returns 8. An ABI 6 DLL without the export fails closed through the
  helper-unavailable path. The preflight and proxy error strings are distinct.
- **Evidence counts.** `ingame-depth-live.txt` has 8 `prepared`, 8
  `postdraw-live-depth=applied flag=1`, 8 `postdraw-frame=1` and 8
  `postdraw-applied`, with no helper/depth failure lines. `run.json` records 11
  captured frames, 8 of which reached the depth draw; the docs correctly say
  8/11 reached and all 8 applied. The Vulkan log has 8 device sequences.
  "0 validation errors" is accepted only as 0 counted errors (M1).

### Findings

- **Medium M1 - The live helper does not require an active validation
  messenger.** `RenderCapturedDepthBackgroundToSharedLive` checks
  `render.validation_enabled` and `render.validation_error_count`
  (`shader_probe.cpp:12358-12366`) but not
  `Instance::debug_messenger_active()`. `Instance::Create` can leave the layer
  enabled while creating no debug messenger
  (`src/vulkan/instance.cpp:144-160`); `validation_error_count` then stays zero.
  The copy probe already uses `debug_messenger_active()`
  (`shader_probe.cpp:12672-12675`), but the live path does not. The 64-line
  in-game Vulkan log has no validation-layer/messenger line, so the "0
  validation errors" claim in README/K-052f/BENCHMARKS/COMPATIBILITY/TASKS/
  PROJECT_STATE/CHANGELOG/T107 is not fully proven. Fix: require
  `debug_messenger_active()` when validation is requested and fail closed
  otherwise.
- **Medium M2 - The live helper releases imported images after a failed fence
  wait without `vkDeviceWaitIdle`.** On submit/wait failure it destroys the
  fence, frees the command buffer and calls `cleanup()` immediately
  (`shader_probe.cpp:8639-8647`). A failed wait does not establish that the
  imported color/before/flag/depth memory is no longer in use. The copy probe
  now calls `vkDeviceWaitIdle` before cleanup (`:12659-12668`); the live helper
  should do the same (or leave the resources for process teardown). This is a
  failure-path lifetime issue, not observed in the successful 8/8 run.
- **Medium M3 - Keyed-mutex extension support is not checked.** The helper
  creates its device with external memory and keyed mutex enabled
  (`shader_probe.cpp:7516-7518`) and unconditionally attaches
  `VkWin32KeyedMutexAcquireReleaseInfoKHR` for color/flag/before
  (`:8615-8637`). `Instance::DeviceExtensionsFor` only adds
  `VK_KHR_win32_keyed_mutex` when the physical device supports it
  (`src/vulkan/instance.cpp:198-206`); if it is unsupported, the submit still
  carries the structure and synchronization is invalid. Check
  `selected->SupportsExtension(VK_KHR_WIN32_KEYED_MUTEX_EXTENSION_NAME)` and
  fail before importing. This also needs a documented keyed-mutex-extension
  limit.
- **Medium M4 - The ABI 3 live-shared harness still rejects ABI 7.**
  `src/benchmark/live_shared_harness.cpp:265-267` rejects
  `version() < 3 || version() > 6` with "helper ABI is not 3-6". The ABI 7 bump
  therefore breaks the existing `--translation-live-shared` harness against the
  new DLL even though the ABI 3/4/5 exports remain. Update the range/feature
  checks and add ABI 7 coverage.
- **Low L1 - There is no live flag=0/negative control.** The helper returns
  success regardless of the flag value (`shader_probe.cpp:8652-8654`); the
  proxy logs `postdraw-live-depth=applied flag=%u` and calls
  `MakePostDrawObjects`/Apply whenever the helper succeeds
  (`device_wrapper.hpp:5348-5365`). The fullscreen shader does discard on flag 0
  (`:4432`), and the ABI 4 poison controls cover that shader, but this live path
  has no flag=0 run. Add a live poison/flag=0 control or state that the gate is
  code-inspected/reused.
- **Low L2 - `flag=1` is a checksum result, not a final-frame comparison.** It
  proves the four GPU checksum sums of the helper color match the captured
  `rtv_after`; it does not prove byte-exact color, the final overwritten RTV, or
  the presented frame. README:68-72 correctly says no visual/frame capture, but
  the "through the already-validated post-draw pass" wording should not be read
  as a final live-frame validation.
- **Low L3 - Preflight docs are stale now that ABI 7 is wired.**
  `COMPATIBILITY.md:52` still says "ABI 7 depth renderer/cross-frame replacement
  remain; ABI cap and stale-DLL tests must move 6->7";
  `BENCHMARKS.md:1564-1566` still lists the ABI 7 renderer/6->7 move as
  remaining; `PROJECT_STATE.md:3` says last updated after the ABI 5/6
  increments. Update the historical preflight rows/header to point at the ABI 7
  row.
- **Low L4 - `run.json` reports `exit_code: 1` with `success: true`.**
  `docs/benchmarks/2026-12-10-t109-depth-live/run.json:15` conflicts with
  `:52`; the harness note does not explain the game exit code. The proxy log is
  a separate capture, but the evidence should state why the process exit code
  is 1.
- **Low L5 - `vkBeginCommandBuffer`/`vkEndCommandBuffer` returns are ignored.**
  `shader_probe.cpp:8314` and `:8605` do not check the result; a recording
  failure is deferred to submit/validation. Fail early.
- **Low L6 - The external before/depth images are not transitioned back to
  `GENERAL`.** They are destroyed after the helper in this path, so there is no
  current use-after-layout bug; a future persistent renderer must hand the
  layouts back or otherwise synchronize.

### Residual limitations

The documented limits are accurate: one RTX 5060/NVIDIA adapter (Vulkan
1.4.357), one 20MTD depth draw, 8/11 frames reached, captured invariant
BC3/3VB/IB/4CB data rather than the live 3-VB/4-CB bundle, no cross-frame depth
cache or reverse synchronization, no final visual/frame capture, no stencil/
content check, no AMD/Intel/WARP, no D3D11 debug layer, no GPU handle-leak
measurement, and no positive automated ABI 7 harness test. The flag gate and
8/8 result are accepted for the tested adapter only; the live path is a
post-draw overwrite and the real D3D11 draw still runs.

### ABI 7 verdict

**Request fixes for M1-M4 before accepting the ABI 7 wrapper as experimental
retention.** The import/copy/key/ownership design and the 8/8 `flag=1` evidence
are accepted for the tested adapter, but the live path should not be accepted
while the validation-messenger check is missing (M1), the failed-fence cleanup
can release in-use imported memory (M2), keyed-mutex support is unchecked (M3),
and the ABI 3 harness still rejects ABI 7 (M4). After those fixes and the Low
documentation corrections, experimental retention is reasonable; this review
does not accept the final-frame/visual claim, flag=0 behavior, cross-vendor
behavior, or the live 3-VB/4-CB/cache path.

## Fix response (2026-12-10)

Applied in `b62490e` (source/tests) and re-pinned in the evidence directory:

- M1: `CapturedDrawReplayResult::validation_messenger_active` is set from
  `debug_messenger_active()`; `RenderCapturedDepthBackgroundToSharedLive` fails
  when validation is requested without an active messenger.
- M2: the failed submit/fence-wait path calls `vkDeviceWaitIdle` before
  destroying the fence, freeing the command buffer or releasing imported images.
- M3: the live depth path fails closed unless the selected GPU supports
  `VK_KHR_win32_keyed_mutex`.
- M4: `src/benchmark/live_shared_harness.cpp` accepts ABI 3-7.
- Low: added a test-only wrong-checksum control; imported before/depth images
  return to `GENERAL`; evidence notes that `run.json exit_code=1` is the
  capture-threshold termination and that `flag=1` is a four-word checksum, not
  byte-exact pixels or the final presented RTV; stale "not wired"/ABI-cap docs
  corrected.

Clean build `2026-12-10T09:10:42Z 4885049e91e5`: normal run 12 frames, 9/9
reached depth draws applied with `flag=1`, 9 `postdraw-applied`, 0 validation
errors. Wrong-checksum control: 10 frames, 7/7 reached draws `flag=0`,
7 `postdraw-flag=0`, 0 `flag=1`. 144 tests, CTest 3/3. Re-review requested.

---

## ABI 7 re-review (2026-12-10)

Scope: current HEAD is `d5c380d` (the stated `8354222` plus a one-line README
reach-count correction from 8/11 to 9/12); source/tests are from `b62490e`,
docs/review from `4885049`, evidence from `8354222`. `git diff --stat
b62490e..HEAD -- src tests` is empty, so the fixes under review are exactly the
`b62490e` source. Evidence build is `2026-12-10T09:10:42Z 4885049e91e5`.

Tests: ran `build\bin\vultra_tests.exe` at HEAD: **144 tests, 0 failures**. I
did not rerun the in-game capture, CTest, Vulkan validation, the D3D11 debug
layer or `verify-cleanup.ps1`; the pinned logs were read only. The worktree was
clean and no implementation files were modified.

Verdict: **accept experimental retention for the tested adapter.** M1-M4 are
fixed and the normal/negative-control evidence is internally consistent. No new
Critical, High or Medium finding. Remaining items are Low robustness/docs gaps:
ignored begin/end command-buffer results, a stale `PROJECT_STATE.md` header, and
the already-documented lack of a positive automated ABI 7 harness test, a
final-frame comparison and cross-vendor/depth-content coverage.

### M1-M4 verification

- **M1 fixed and reachable.** `RunCapturedDepthBackgroundReplay` sets
  `validation_messenger_active` from `instance->debug_messenger_active()`
  (`shader_probe.cpp:7488`). The live wrapper reads
  `VULTRA_LIVE_RENDER_VALIDATION` (`:12372-12376`), passes it into the replay
  (`:12388`), and fails when validation was requested but the messenger is not
  active or the final error count is nonzero (`:12398-12408`). The success path
  refreshes the count after the fence wait and cleanup (`:8708`), so the check
  is not reading only the pre-render value. `Instance::Create` requests a debug
  messenger when validation is on (`src/vulkan/instance.cpp:144-160`), and the
  failure returns before the proxy applies the pass. The 9/9 normal run used
  the documented `VULTRA_LIVE_RENDER_VALIDATION=1` recipe, so its success
  implies an active messenger and 0 counted errors. The pinned log does not
  echo the environment variable; that part of the claim remains tied to the
  documented run recipe and `verification.txt`, not to an independent log line.
- **M2 fixed.** On submit or fence-wait failure the live helper now calls
  `vkDeviceWaitIdle` (`:8680`) before `vkDestroyFence` (`:8682`),
  `FreeCommandBuffer` (`:8683`) and `cleanup()` (`:8686`). `cleanup()` is the
  only path that frees the imported color/before/flag/depth `VkDeviceMemory`
  and images, so none is released before the device is idle. The success path
  also waits on the fence before freeing the command buffer and calling
  `cleanup()` (`:8705-8708`). The wait-idle result is not checked, which is
  acceptable on a device-loss failure but worth remembering.
- **M3 fixed and correctly placed.** The live path checks
  `selected->SupportsExtension(VK_KHR_WIN32_KEYED_MUTEX_EXTENSION_NAME)` and
  returns `setup-failed` with a specific error (`:7527-7532`). The check is
  after `Device::Create` but before the external images are imported
  (`:7696-7723`) and before the keyed submit (`:8675`). `DeviceExtensionsFor`
  only enables the extension when supported (`instance.cpp:203-206`), so an
  unsupported device cannot receive a keyed submit. The keyed-mutex-extension
  limitation is now explicitly guarded, and the normal Vulkan log lists
  `VK_KHR_win32_keyed_mutex` on all 9 device sequences.
- **M4 fixed.** `src/benchmark/live_shared_harness.cpp:265-267` accepts
  `version() >= 3 && version() <= 7` and reports "helper ABI is not 3-7". The
  ABI 7 export/version/null test and the bad-ABI 8 mock still pass. A positive
  harness run that actually calls the ABI 7 export is still absent; the docs
  list that as remaining work, so this is a coverage gap, not a regression.

### Low-item verification

- **Wrong-checksum control works.** `LiveRenderPostDrawWrongEnabled` reads only
  `VULTRA_LIVE_RENDER_POSTDRAW_WRONG` (`device_wrapper.hpp:3619-3624`) and flips
  one expected checksum word for the depth call (`:5305-5307`). Normal run:
  12 frames, 9 prepared, 9 `applied flag=1`, 9 `postdraw-applied`, 9
  `postdraw-frame=1`, 0 `expected=wrong`, 0 failure lines. Control: 10 frames,
  7 prepared, 7 `applied flag=0`, 7 `postdraw-flag=0`, 7 `postdraw-applied`,
  0 `flag=1`, 0 failure lines. The control is env-gated and inert when unset.
  It proves the flag path and the shader's flag gate at the flag level; it is
  still not a final-frame pixel comparison.
- **Before/depth images return to `GENERAL`.** The before image goes
  `GENERAL -> TRANSFER_SRC_OPTIMAL` (`:8341-8358`) and back
  `TRANSFER_SRC_OPTIMAL -> GENERAL` (`:8607-8620`); the KMT depth goes
  `GENERAL -> TRANSFER_SRC_OPTIMAL` (`:8417-8438`) and back
  `TRANSFER_SRC_OPTIMAL -> GENERAL` (`:8621-8635`). Both hand-backs are recorded
  before `vkEndCommandBuffer`. The shared color and flag end in `GENERAL`.
- **Docs now distinguish checksum from final output.** README, `verification.txt`,
  `COMPATIBILITY.md` and `BENCHMARKS.md` state that `flag=1` is the four 32-bit
  GPU checksum matching captured `rtv_after`, not byte-exact pixels or the
  final presented RTV. README/verification explain `run.json` `exit_code=1` as
  the harness `frame-threshold` termination, not a helper failure. Current
  claims no longer say the renderer is not wired or that the ABI cap must move
  6->7; the preflight row and BENCHMARKS point at the ABI 7 wrapper. One stale
  line remains: `PROJECT_STATE.md:3` still says last updated after the ABI 5/6
  increments, although its T-109 row is current.
- **Low L5 remains.** `vkBeginCommandBuffer` and `vkEndCommandBuffer` results
  are still ignored (`shader_probe.cpp:8321`, `:8641`). A recording failure is
  deferred to submit/fence failure, so the path fails closed, but checking the
  results directly is still the better fix.
- **L2 remains by design.** No visual or final-RTV capture; `flag=1` covers the
  helper color checksum only. The docs say so.
- **Positive ABI 7 harness coverage remains absent.** The docs list it under
  remaining work; the in-game 9/9 run is the positive execution evidence.

### Evidence check

Normal pinned run: 12 frames captured, 9 device sequences, 9 prepared, 9
`applied flag=1`, 9 `postdraw-applied`, 9 `postdraw-frame=1`, 0 failure lines.
The Vulkan log has 9 `created logical device` sequences and no validation
messages. The 9/9 figure is 9 reached-and-applied draws, not all 12 frames;
README now says 9/12. The wrong control has 10 frames, 7 device sequences,
7 prepared, 7 `applied flag=0`, 7 `postdraw-flag=0`, 0 `flag=1`, 0 failures.
`run.json` and `run-wrong.json` both report build
`2026-12-10T09:10:42Z 4885049e91e5`, `capture_end_reason=frame-threshold`,
`success=true` and `exit_code=1`, with the documented threshold explanation.
The "0 validation errors" result is accepted for this run on the strength of
the documented validation env plus the new messenger gate; the pinned log
itself does not echo the env.

### Re-review verdict

**Accept experimental retention of the ABI 7 live depth wrapper for the tested
adapter.** The validation-messenger gate is real, the failed-submit path waits
for device idle before reclaiming imported memory, keyed-mutex support is
checked before import/submit, and the live-shared harness accepts ABI 3-7.
The clean-build normal run and the wrong-checksum control support the 9/9
`flag=1` and 7/7 `flag=0` claims, with `postdraw-applied` still meaning the
pass ran rather than a proven final-frame overwrite. This acceptance does not
cover byte-exact or final presented pixels, depth content/stencil, the live
3-VB/4-CB bundle, cross-frame depth caching, reverse synchronization,
AMD/Intel/WARP, GPU handle leaks or the D3D11 debug layer. Non-blocking
follow-ups: check the begin/end command-buffer results, update the
`PROJECT_STATE.md` header, and add a positive automated ABI 7 harness test and
a final-frame reference comparison.

Final Low-item re-pin: build `2026-12-10T09:26:08Z 7cc4f9ab1a33`; normal
11 frames / 8 reached `flag=1` / 8 `postdraw-applied` / 0 validation errors;
wrong-checksum control 10 frames / 7 `flag=0` / 7 `postdraw-flag=0`. The
independent re-review accepted experimental retention for the tested adapter;
the remaining items are Low and non-blocking (positive ABI 7 harness test, final
frame comparison, ignored begin/end results were then checked, and the
`PROJECT_STATE` header was corrected).

---

## ABI 8 review (2026-12-10)

Scope: HEAD `0c2f652` (evidence/docs) over implementation `56602a1`.
`git diff --stat 56602a1..HEAD -- src tests` is empty, so the source under
review is exactly the ABI 8 implementation. Evidence build is
`2026-12-10T09:44:38Z 56602a1565b4` (clean Release).

Tests: ran `build\bin\vultra_tests.exe` at HEAD: **144 tests, 0 failures**. I
did not rerun the in-game capture, CTest, Vulkan validation, the D3D11 debug
layer or `verify-cleanup.ps1`; the pinned logs were read only. No implementation
files were modified.

Verdict: **request fixes for M1-M3 before accepting the opt-in ABI 8 live
bundle as experimental retention; accept the cross-frame depth cache for the
tested adapter.** There is no Critical or High finding; 3 Medium and 7 Low.
The cache is the part
used by the default ABI 7 path and it passes 8/8 `flag=1` with 7 hits/1 miss.
The opt-in bundle is correctly fail-closed (9/9 prepared, 9/9 `flag=0`) and is
not a live replacement, but its IA-layout validation, helper-failure cache
invalidation and validation-enabled evidence are not acceptance-quality. No
live-bundle replacement claim is accepted; the ABI 7 captured replay remains the
only accepted path.

### What is correct

- **Packer layout and copies.** `ComputeLiveDepthBundleLayout` produces
  vb offsets 0/256/512, ib 768, cb 1024/1280/1536/2048, a 2304x1 bundle,
  `packed_size=2304`, nine dispatch groups for the evidence inputs, and rejects
  zero/overflow/limit cases; `live_depth_bundle_layout` covers the exact values
  and boundaries. The packer copies all three VBs, the IB and four CBs with the
  live `ByteWidth`s, then dispatches the compute pack. The copy/dispatch order is
  correct; the only defect in that area is the test-only poison offset (L1).
- **Cache key/ownership.** The depth pack cache is separate from the ABI 6
  generic cache (`device_wrapper.hpp:4653-4657`). Its key is width, height and
  `packed_size`, keyed to the device pointer; that is sufficient for resource
  reuse because the per-call layout offsets/sizes are passed to the helper and
  the packed buffer/texture are repacked every call. The cache owns the shared
  texture, UAV/SRV, packed buffer, keyed mutex, resource and NT handle;
  `ReleaseSizeDependent` closes the handle and releases the objects. The bundle
  returned to the caller owns AddRef'd texture/resource and a duplicated handle,
  and `LiveDepthResourceBundle::Release` closes only the duplicate. Acquire 0 /
  release 1 is consistent with the helper's 1 / 0.
- **Helper bundle binding.** The helper imports the bundle as `R8_UINT` external
  memory (`TRANSFER_SRC`), transitions `GENERAL -> TRANSFER_SRC_OPTIMAL`, copies
  the whole image to one device-local buffer, and barriers it for vertex, index
  and uniform reads. UBO descriptors use the bundle offsets/ranges; the three
  vertex streams use the bundle offsets; the index buffer is UINT16 at the
  bundle offset. The helper submits the bundle with keyed mutex 1 -> 0 and
  releases it after the fence wait. `use_live_bundle` selects the bundle for
  UBO/vertex/index and suppresses creation/memcpy of the captured buffers, so
  there is no accidental captured VB/IB/CB binding when the bundle is present.
  The captured pipeline input layout and draw arguments are still used (see M1
  and the residual limits).
- **Depth target cache.** `LiveDepthTargetCache` keys on device pointer, width,
  height, source format and DSV format, holds an AddRef'd device and texture,
  and borrows the legacy KMT handle from the texture (no `CloseHandle`). A hit
  copies the live depth into the cached texture and waits for the D3D11 queue
  before the helper imports it. The caller receives an AddRef'd texture and the
  borrowed handle; `live_depth.Release()` drops the caller's reference while the
  cache retains the texture. The default run logs 7 hits/1 miss and the live
  bundle run 8 hits/1 miss with no copy failures.
- **Proxy flow.** `VULTRA_LIVE_RENDER_LIVE_DEPTH_RESOURCES` is off by default;
  when off, the established ABI 7 call is used (8/8 `flag=1` in the default
  evidence). Pack failure or an unavailable ABI 8 export falls back to ABI 7.
  The IA VB0-2/IB/VS CB0-3 COM references are released, partial shared-resource
  failures are cleaned by the existing release path, and the `flag=0` result is
  left for the fullscreen shader, which discards (`device_wrapper.hpp:4452`).
  The real draw still runs and no RTV pixel capture is claimed.
- **ABI/versioning/tests.** `VultraLiveRenderAbiVersion` returns 8; the ABI 8
  export, null/argument rejection, proxy cap 8, live-shared harness cap 3-8,
  ABI 7 preservation and bad-ABI 9 fixture are present. The unit test expects 8
  and checks both depth exports; 144/0 passes.
- **Evidence counts.** The default log has 11 frames, 8 prepared, 8
  `applied flag=1`, 8 `postdraw-applied`, 7 depth-cache hits/1 miss and no
  failure lines. The live-bundle log has 12 frames, 9 prepared, 9
  `applied flag=0`, 8 resource-cache hits/1 miss, 8 depth-cache hits/1 miss, 9
  `postdraw-applied` and no failure lines. The logs show 8/9 device sequences
  and no validation messages (subject to M3). `run-cache.json` and
  `run-live-bundle.json` report the expected build and frame counts.
- **Stale-reference conclusion.** The `flag=0` result is observed and is the
  correct safety behavior: the helper must not overwrite the live RTV when the
  captured checksum is stale. The specific explanation that VB0-2/IB/CB1/CB3
  are identical and CB0/CB2 differ is recorded in `verification.txt`, but the
  raw one-shot dump is not pinned (L2). The conclusion that the next step is a
  live reference gate is sound.

### Findings

- **Medium M1 - Live IA strides are read but not validated against the captured
  pipeline.** The proxy reads `strides[3]` (`device_wrapper.hpp:5745-5749`) and
  `available` checks offsets are zero, sizes are nonzero and the IB format is
  `R16_UINT` (`:5757-5770`), but it never compares the live strides to the
  captured depth draw. The helper builds its pipeline with the captured
  `draw.vertex_bindings[i].stride` (`shader_probe.cpp:8120-8125`) and binds the
  live bundle at the offsets (`:8611-8620`); only sizes are checked
  (`:7487-7496`). A live stride/layout change would therefore be rendered with
  the captured stride and only the checksum flag would reject it. The ABI 6
  generic path already has the `ia_matches` model
  (`device_wrapper.hpp:6058-6063`, comparing stride, offsets and IB format).
  Add the equivalent depth
  validation (or pass the live strides to the helper) and fail closed/fall back
  on mismatch before the bundle is promoted.
- **Medium M2 - ABI 8 helper failure does not invalidate the depth pack
  cache.** After the ABI 8 call, `depth_bundle.Release()` runs at
  `device_wrapper.hpp:5834`, but there is no depth-cache invalidation analogous
  to the generic `InvalidateLivePackResources` call at `:6161`. If the helper
  fails before its keyed submit (validation/import/buffer/pipeline failure), the
  packer has already released key 1; the next frame calls
  `PackLiveDepthResources` and `AcquireSync(0,5000)` at `:5323`, which can block
  for five seconds before the timeout releases the entry and the proxy falls
  back to ABI 7. Add an `InvalidateLiveDepthPackResources` (or release the depth
  entry/key) on ABI 8 helper failure and cover the failure path.
- **Medium M3 - The validation-enabled claim is not pinned for the ABI 8
  runs.** The helper reads `VULTRA_LIVE_RENDER_VALIDATION` and only then requires
  an active messenger and a zero error count (`shader_probe.cpp:12537-12541`,
  `:12564-12575`). The new README evidence section does not record that variable,
  and neither `ingame-cache-vulkan.log` nor `ingame-live-bundle-vulkan.log` has a
  validation/messenger line. The "0 validation errors" claims in README,
  BENCHMARKS, COMPATIBILITY, KNOWN_ISSUES, TASKS, CHANGELOG and T107 are
  therefore vacuous unless the run recipe had validation enabled; unlike the
  ABI 7 evidence README, the ABI 8 README does not show it. Add the env/recipe
  and a pinned validation-enabled line, or mark these runs validation-disabled.
- **Low L1 - The depth poison offset targets padding.** With `ib_offset=768`
  and `ib_size=12`, `effective_poison_offset = layout.ib_offset + 13u`
  (`device_wrapper.hpp:5345-5346`) lands beyond the 12-byte index region, in the
  alignment gap before CB0; the compute shader flips that byte
  (`:4478-4489`), but the helper only reads the 12-byte index range. A depth
  poison run would therefore not prove live-byte consumption. Poison a used
  index byte (for example `ib_offset + 1`) and add a depth poison control.
- **Low L2 - The CB0/CB2 stale-reference explanation is a summary, not pinned
  raw evidence.** README:63-78, BENCHMARKS:1605-1608, KNOWN_ISSUES:724-728,
  COMPATIBILITY:51 and `verification.txt:24-25` state the identity/difference
  table, but no raw dump/command is pinned. The live-bundle log contains sizes,
  cache lines and `flag=0`, not the compared bytes. Pin the one-shot dump or
  narrow the claim to "live inputs differ; the captured checksum is stale"
  without the exact identity table.
- **Low L3 - "Matches the captured reference exactly" overstates the default
  path.** README:44 says the default ABI 7 path "still matches the captured
  reference exactly"; `flag=1` is the four 32-bit GPU checksum
  (`docs/benchmarks/2026-12-10-t109-depth-live/verification.txt:26`; the ABI 8
  README omits that caveat), not byte-exact
  pixels or the final presented RTV. Use "matches the captured checksum" and
  carry the ABI 7 flag-meaning note forward.
- **Low L4 - Stale/contradictory docs remain.** `docs/T107_ZERO_READBACK.md:98`
  says cross-frame cache hits and the live 3VB/4CB bundle "remain unexercised";
  both are now exercised. `COMPATIBILITY.md:52` says the ABI 7 row has no
  cross-frame cache even though the ABI 7 path now uses the depth cache.
  `PROJECT_STATE.md:176` and `TASKS.md:183` retain the sixth-increment sentence
  that the bundle/cache are "not used yet" immediately before the seventh
  increment says they are. The new README also omits the prior
  `exit_code=1`/frame-threshold note and the second `...LIVE_DEPTH_PREFLIGHT=1`
  gate (the code requires both that and `...RESOURCES=1`). Correct these
  historical/current rows and the recipe.
- **Low L5 - The depth cache mutex does not cover helper lifetime.** The cache
  lock covers the copy and queue wait in `CreateSharedDepthTarget`
  (`device_wrapper.hpp:4756-4824`), but the helper uses the returned
  texture/handle after the lock is released. On a second immediate context or
  thread, a cache-hit copy could overwrite the cached depth while another
  helper is reading it. The live path is currently `!deferred`/one immediate
  context (`:2907`); document that single-context limitation or add an in-use
  guard. The pack cache is safer because its keyed mutex protects the bundle.
- **Low L6 - No runtime ABI 7 fallback on ABI 8 helper failure.** Only a pack
  failure or missing export falls back (`:5786-5794`); if the ABI 8 helper
  returns 0 (`:5812-5828`), the postdraw is skipped for that frame. This is
  fail-closed and the real draw still runs, but the README should say "fallback
  on pack/export failure" rather than imply every failure falls back.
- **Low L7 - Remaining evidence/robustness gaps.** `CreateSharedDepthTarget`
  validates the DSV format and dimensions but not the source texture format
  before creating/caching (`:4743-4754`); the helper then fails closed on an
  incompatible import. Failure paths that release the cached texture or pack
  entry after a failed queue wait do so without a confirmed idle (`:4806-4811`,
  `:5400-5405`); the prior review accepted the same pattern, but it remains a
  Low. The bundle image is not returned to `GENERAL` (`:8430-8450`); the current
  caller reimports a new image and D3D11 rewrites it, so this is a future
  persistent-renderer concern, not a current bug.

### Residual limits

The documented limits are accurate: one RTX 5060/NVIDIA adapter, one 20MTD
depth draw, one immediate context, captured BC3/depth/before plus live
VB0-2/IB/CB0-3 only, no live draw arguments/strides validation, no positive ABI
8 `flag=1` or live reference gate, no second game, no AMD/Intel/WARP, no D3D11
debug layer, no GPU handle-leak measurement, no final visual/frame capture and
no depth-content/stencil check. The helper still creates a Vulkan
instance/device/pipeline per call; the depth/pack caches are D3D11-side and
process-lifetime. The default ABI 7 path remains the accepted captured replay;
the ABI 8 bundle is opt-in and currently only demonstrates fail-closed
rejection (9/9 `flag=0`), not live replacement.

### ABI 8 verdict

**Request fixes for M1-M3 before accepting the opt-in ABI 8 live bundle as
experimental retention. Accept the cross-frame depth cache for the tested
adapter.** The cache's key, borrowed KMT handle, AddRef/lifetime, copy/wait and
7/1 hit evidence are sound for the tested single immediate context, and the
default ABI 7 path still passes 8/8 `flag=1`. The bundle's 9/9 `flag=0` is the
correct safety result, but the missing IA stride validation (M1), the missing
depth-pack-cache invalidation on helper failure (M2) and the unpinned
validation-enabled evidence (M3) leave correctness/failure/claim gaps. Do not
accept a live-bundle replacement claim or a positive ABI 8 `flag=1` claim; the
live reference gate remains the right next step. After M1-M3 and the Lows,
experimental retention of the bundle is reasonable, subject to the same
single-adapter, no-cross-vendor limits.

---

## ABI 8 re-review (2026-12-10)

Scope: HEAD `858381d` (evidence/docs) over fixes `0b1a67a` (source/tests/docs)
and `1e4586a` (review record). `git diff --stat 0b1a67a..HEAD -- src tests` is
empty, so the source under review is exactly the fixed implementation. Evidence
build is `2026-12-10T10:16:18Z 1e4586ac7a13`; the clean-build re-pin is
`858381d`.

Tests: ran `build\bin\vultra_tests.exe` at HEAD: **144 tests, 0 failures**. I
did not rerun the in-game capture, CTest, Vulkan validation, the D3D11 debug
layer or `verify-cleanup.ps1`; I read the pinned logs and re-hashed the pinned
temp dump files. No implementation files were modified.

Verdict: **accept experimental retention of the cross-frame depth cache and the
opt-in ABI 8 bundle; do not accept a live-bundle replacement claim.** M1-M3 are
fixed: the stride metadata is carried and validated, the depth pack cache is
invalidated on ABI 8 failure, and the validation-enabled/messenger evidence is
pinned. The cache/default path is 9/9 `flag=1` with 8 hits/1 miss and 0
validation errors; the opt-in bundle is 8/8 prepared, 7 pack hits/1 miss and
8/8 `flag=0` with 0 validation errors. It is prepared and fail-closed, not a
positive live replacement; the live reference gate remains next. Remaining
items are Low docs/test-coverage/ABI-hygiene notes, not blockers for retention.

### M1-M3 verification

- **M1 fixed in code and fail-closed before binding.** The proxy fills
  `depth_strides[3]` from the live IA state and passes it in the ABI 8 call
  (`device_wrapper.hpp:5758`, `:5851`). The helper copies it into
  `LiveDepthBundle::vb_stride` (`shader_probe.cpp:12637`) and rejects any
  mismatch with `draw.vertex_bindings[i].stride` before importing or binding
  (`:7487-7491`). A mismatch returns `unsupported-live`, so no keyed submit or
  post-draw overwrite occurs. The pinned run's live strides (12/8/0) match;
  the mismatch path itself was not exercised (L3).
- **M2 fixed; the invalidated path is wired but not observed.** The new
  `InvalidateLiveDepthPackResources` releases the depth pack cache's
  size-dependent texture/UAV/SRV/packed buffer/mutex/resource/NT handle
  (`device_wrapper.hpp:4666-4670`), and the proxy calls it when the ABI 8 helper
  returns 0 (`:5856-5859`) before releasing the caller's bundle. The next pack
  sees `entry.texture == nullptr`, recreates the texture/handle, and acquires
  key 0; the stuck-key stall from the previous review is removed. The pinned
  run has `live_bundle_invalidations=0` and no
  `postdraw-live-depth-resources=invalidated` line, so the failure/next-frame
  path is code-inspected rather than runtime-exercised (L3).
- **M3 fixed and the 0-error claim is supportable.** The helper logs
  `live depth validation enabled=1 messenger=1` for each live instance
  (`shader_probe.cpp:7541`); the pinned Vulkan logs contain 9 lines for the
  default run and 8 for the live-bundle run. The final check still rejects
  `validation_enabled == false`, an inactive messenger or a nonzero final error
  count (`:12591-12602`). The README pins
  `VULTRA_LIVE_RENDER_VALIDATION=1` and both depth opt-ins, and the evidence
  reports 0 validation errors. The line is emitted at instance creation, but
  the final count gate and the successful runs make the 0-error claim
  supportable.

### Low-item verification

- **Poison offset fixed.** The depth pack now uses
  `effective_poison_offset = layout.ib_offset` (`device_wrapper.hpp:5352-5353`),
  the first live index byte, instead of the old `ib_offset + 13` padding. A
  depth poison run was not pinned, so the control is code-correct but not
  runtime-exercised.
- **Bundle image returns to `GENERAL`.** The helper records
  `TRANSFER_SRC_OPTIMAL -> GENERAL` for `live_bundle_image` before ending the
  command buffer (`shader_probe.cpp:8798-8812`). The depth/before hand-backs
  remain, and color/flag still end in `GENERAL`.
- **Raw live-vs-capture evidence is pinned and reproducible.** I recomputed
  SHA-256 from `%TEMP%\vultra-depth-live` and
  `%TEMP%\vultra-20mtd-draw2-depth3` for the sampled streams: `vb0`, `ib`,
  `cb0` vs `vs_cb0`, and `cb2` vs `vs_cb2` match the pinned
  `live-vs-capture.txt` hashes (identical for VB/IB, different for CB0/CB2).
  The README gives the one-shot `VULTRA_LIVE_RENDER_DEPTH_DUMP=1` command and
  maps `cb*.bin` to the capture's `vs_cb*.bin` files.
- **README scope checks pass.** The README now distinguishes the four-word GPU
  checksum from byte-exact/final pixels (line 65), explains `exit_code=1` as
  frame-threshold termination (line 66), and pins the environment including
  both `...LIVE_DEPTH_PREFLIGHT=1` and the opt-in `...LIVE_DEPTH_RESOURCES=1`.
  The raw SHA file, build stamp and counts are consistent.
- **Most stale claims are corrected.** `COMPATIBILITY.md` row 52 points to the
  ABI 8 cache row, and the sixth-increment prose in `PROJECT_STATE.md`/`TASKS.md`
  now says the bundle/cache were added in the seventh increment. `T107` no
  longer says the cache/live bundle are unexercised. Two stale count/build
  claims remain (L1).

### Remaining Low findings

- **Low L1 - `BENCHMARKS.md` and `T107` still carry pre-re-pin counts/build.**
  `BENCHMARKS.md:1602-1610` says the default run is 11 frames and the live run
  12 frames/9 resources with build `56602a1`; the pinned evidence is default
  12 frames/9 draws, live 11 frames/8 draws/8 resources, build `1e4586a`.
  `docs/T107_ZERO_READBACK.md:89-99` still says the default is 8/8 with 7 cache
  hits and the live bundle 9/9; the current evidence is 9/9 with 8 hits and
  8/8. `COMPATIBILITY.md`, `PROJECT_STATE.md`, `TASKS.md`, `KNOWN_ISSUES.md`
  and `CHANGELOG.md` have the corrected counts.
- **Low L2 - The ABI 8 export signature changed without a version bump.** The
  new `vb_stride` parameter changes
  `VultraLiveRenderSharedFlaggedLiveDepthResources`, but
  `VultraLiveRenderAbiVersion` remains 8, the proxy cap remains 8 and the
  harness accepts 3-8. A stale ABI 8 DLL built before `0b1a67a` would pass the
  version gate and be called with the new signature. The proxy and DLL are
  built together and ABI 8 is still experimental, so this is acceptable for
  retention; before any external/stale-DLL use, bump to ABI 9 or add a
  signature/version check and a stale-ABI-8 fixture.
- **Low L3 - The two new negative paths are code-inspected only.** There is no
  pinned stride-mismatch run and no helper-failure run; `live_bundle_invalidations=0`
  and no `invalidated` line. Add a test-only mismatched-stride case and a
  helper-failure injection that observes `postdraw-live-depth-resources=invalidated`
  and the next frame's re-created key-0 acquisition.
- **Low L4 - The stride-mismatch error text is still generic.** A mismatch
  reports "the live depth bundle is smaller than the capture"
  (`shader_probe.cpp:7503`), which is misleading for a stride failure. Split
  the error text.
- **Low L5 - The depth cache mutex still does not cover helper lifetime.** The
  cache lock covers the copy/wait, but the helper uses the returned
  texture/handle after the lock is released; the tested path is one immediate
  context. Document the single-context limit or add an in-use guard.
- **Low L6 - No runtime ABI 7 fallback on ABI 8 helper failure.** Pack/export
  failure falls back; a helper return of 0 skips the postdraw for that frame
  and now invalidates the cache. This is fail-closed; the docs should say
  "fallback on pack/export failure" rather than imply every failure falls back.
- **Low L7 - The depth poison control is not pinned.** The offset is correct,
  but no `...LIVE_RESOURCES_POISON=1` depth run is recorded; the first-index
  poison behavior remains code-inspected.
- **Low L8 - No positive ABI 8 `flag=1`, live reference gate or ABI 8 harness
  test.** The bundle is prepared/fail-closed only; the cache/default ABI 7 path
  is the accepted one. This is documented and remains the next step, not a new
  blocker.

### Evidence check

Default run: 12 frames, 9 depth draws, 9 prepared/applied `flag=1`, 8 depth
cache hits/1 miss, 9 validation-enabled/messenger lines, 0 validation errors,
0 failure lines. Live-bundle run: 11 frames, 8 depth draws, 8 resources
prepared, 7 pack hits/1 miss, 8 `flag=0`, 7 depth cache hits/1 miss, 8
validation-enabled/messenger lines, 0 validation errors, 0 invalidation lines.
The `flag=0` result leaves the RTV untouched through the shader gate; this is
not a positive live replacement. Both `run-*.json` files report build
`1e4586a`, `capture_end_reason=frame-threshold` and `exit_code=1`, which the
README now explains. The 8/8 live-bundle result is 8 reached-and-applied draws
out of 11 captured frames, not all frames. The cache/default 9/9 is 9 of 12.

### ABI 8 re-review verdict

**Accept experimental retention of the cross-frame depth cache and the opt-in
ABI 8 bundle for the tested adapter; do not accept a live-bundle replacement
claim.** M1-M3 are fixed and consistent: the live strides are validated before
binding, the depth pack cache is invalidated on helper failure and re-creates
with key 0, and the validation-enabled/messenger lines pin the 0-error claim.
The default ABI 7 path remains 9/9 `flag=1` with 8/1 cache hits and no observed
failures; the live bundle remains prepared and fail-closed at 8/8 `flag=0`.
The remaining Lows are documentation/count/build corrections, ABI 8
signature/version hygiene, and missing negative-path/poison evidence. The live
reference gate and a positive ABI 8 `flag=1` run are still required before any
live replacement or default promotion; cross-vendor, second-game, final-frame,
depth-content and GPU-handle-leak coverage remain outside this acceptance.

---

## ABI 8 Low-fix confirmation (2026-12-10)

Scope: HEAD `5ef63eb`; code fix `e82f596`, review record `ba946c1`, evidence
re-pin `5ef63eb`. `git diff --stat e82f596..HEAD -- src tests` is empty. Tests:
ran `build\bin\vultra_tests.exe`: **144 tests, 0 failures**. I did not rerun the
game, CTest, Vulkan validation or cleanup.

Confirmed:
- **Strided export/fallback.** The old export name is gone from source and
  tests; the proxy resolves
  `VultraLiveRenderSharedFlaggedLiveDepthResourcesStrided`
  (`device_wrapper.hpp:4001`, `live_render.cpp:269`,
  `vultra_tests.cpp:6454`). A stale ABI 8 DLL without that name leaves
  `shared_flagged_live_depth_resources == nullptr`; the depth branch requires
  the pointer and uses the ABI 7 `VultraLiveRenderSharedFlaggedLiveDepth` call
  instead. This is a fail-closed fallback, not a version bump.
- **Error text.** `shader_probe.cpp:7504` now reports "the live depth bundle
  size or vertex stride does not match the capture."
- **T107 counts** are now 8/8 with 7 cache hits and 8/8 live prepared/`flag=0`;
  these match the pinned evidence.
- **Remaining Lows documented.** README "What remains" records the
  depth-cache mutex/single-context limit, the no-same-frame-ABI-7-retry
  behavior, and the missing positive live reference; `verification.txt:30`
  records that helper-failure invalidation was not observed.

Remaining Low, not a code blocker:
- **`BENCHMARKS.md:1602-1605` still says the default run is 12 frames with 9
  validation enabled/messenger lines.** The pinned evidence, README and
  `verification.txt` say **11 frames and 8 validation lines**; the live-bundle
  counts in BENCHMARKS (11 frames/8 resources/7 pack hits/8 `flag=0`/7 depth
  hits/8 validation) are correct. This is the only remaining count mismatch in
  the requested checks.
- The no-pinned **stride-mismatch** run is not explicitly called out; the
  verification only records that helper-failure invalidation was not observed.
  A one-line note would close that documentation gap.

**Verdict: confirm experimental retention of the cross-frame depth cache and
the opt-in ABI 8 bundle; no code-level blocker.** The cache/default path is
8/8 `flag=1` with 7 hits/1 miss; the live bundle is prepared 8/8 and
fail-closed 8/8 `flag=0`, with 0 validation errors; the strided-export rename
makes stale ABI 8 DLLs fall back safely. The live-bundle claim remains
prepared/fail-closed, not a positive live replacement. The Low-fix set is not
fully closed only by the BENCHMARKS default count (12/9 vs the pinned 11/8) and
the missing stride-mismatch note; both are documentation-only corrections. The
live reference gate and a positive ABI 8 `flag=1` run remain the next steps.

---

## ABI 9 review (2026-12-10)

Scope: HEAD `2ad2d62` (evidence/docs) over code `e556845`.
`git diff --stat e556845..HEAD -- src tests CMakeLists.txt` is empty; the
source under review is the ABI 9 implementation. Evidence build is
`2026-12-10T11:02:16Z e55684565614`. I ran
`build\bin\vultra_tests.exe`: **144 tests, 0 failures**. I did not rerun the
game, CTest, Vulkan validation or cleanup; I read the pinned logs.

Verdict: **request fixes for M1/M2 before accepting the opt-in ABI 9 gate as
experimental retention. The negative gate result is accepted only as
fail-closed.** The gate is opt-in, the default ABI 7/8 paths are unchanged, and
the 9/9 negative run is consistent with the design. The deferred flow has a
depth-handle ownership gap and the reference-creation failure paths leak
handles/textures; the four-sum compare is also not a positive pixel-equality
proof. There is no positive live replacement claim.

### What is correct

- **Deferred flow.** `PreparePostDrawReplacement` sets up color/flag/before/
  reference/depth/bundle state and returns with `post->active`; the real draw
  still runs; `ApplyPostDrawReplacement` copies `post->target` into the shared
  reference after the draw (`device_wrapper.hpp:6479-6483`), waits for the
  D3D11 queue, calls the ABI 9 helper (`:6493-6502`), and then runs the existing
  color/flag postdraw. The logs confirm `deferred`, `postdraw-frame`, `applied`,
  and `flag=0`; no `replace-skip` path is taken.
- **Reference checksum.** The helper imports the reference as
  `R8G8B8A8_UNORM` with `TRANSFER_SRC`, copies it to a device-local
  `reference_source` buffer, zeroes/fills `reference_result`, dispatches the
  existing checksum shader, barriers the result, runs the new
  `image_flag_compare.comp` comparison (binding 0 helper sums, binding 1
  reference sums, binding 2 flag), and copies the flag buffer to the shared
  flag image. The second checksum descriptor set is allocated from a
  two-set/four-descriptor pool; the compare set has its own three-descriptor
  pool. The buffers are device-local; no CPU image readback is added. Reference
  source/result sizes and the color image use the same `draw.width/height` and
  RGBA8 extent, so the sums are not comparing different-sized images.
- **Keyed mutexes.** Reference copy/producer uses 0 -> 1; helper reference uses
  1 -> 0. Before 0 -> 1 / helper 1 -> 0; bundle 0 -> 1 / helper 1 -> 0; color
  and flag 0 -> 1 / postdraw acquire 1. The reference image is returned to
  `GENERAL` before command-buffer end.
- **ABI 9.** `VultraLiveRenderAbiVersion` returns 9; the proxy cap is 9; the
  harness accepts 3-9; tests expect version 9, the reference export and null
  rejection; the bad-ABI mock returns 10. The ABI 7 captured and ABI 8 strided
  exports remain. A stale ABI 8 DLL has no ABI 9 reference export, so the
  opt-in reference branch is skipped and the synchronous ABI 8/ABI 7 paths
  remain.
- **Evidence.** The pinned log has 12 captured frames, 9 deferred, 9 applied,
  9 `postdraw-live-depth-reference=flag=0`, no `flag=1`, no copy/helper
  failures, 9 `live depth validation enabled=1 messenger=1` lines and 0
  validation errors. `run.json` is build `e556845`, 12 frames,
  `capture_end_reason=frame-threshold`, `exit_code=1`, `success=true`.
- **Negative interpretation.** The flag=0 result is consistent with a
  working fail-closed gate: the helper color sums differ from the real RTV
  sums. The README labels the specific cause “likely” (captured PS SRV/BC3,
  sampler/mip or uncovered pipeline state; reference copy format/timing is also
  listed) and calls for logging both sums plus a test-only pixel diff before
  any positive `flag=1` claim. That is appropriately scoped, not overclaimed.
- **Safety of the negative result.** A flag=0 leaves the RTV untouched through
  the existing fullscreen shader discard; the real draw is not skipped. The
  gate is opt-in and the default paths are unchanged.

### Findings

- **Medium M1 - The deferred helper uses a borrowed depth handle without an
  owning texture reference.** `post->depth_handle` is copied from
  `live_depth.handle` (`device_wrapper.hpp:5932`), then `live_depth.Release()`
  drops the caller's texture AddRef (`:5962`). The process depth cache retains
  the texture for the tested single immediate-context flow, but the post does
  not hold an AddRef. A cache invalidation or recreating depth target between
  Prepare and Apply (another immediate context/thread, a different device/
  format/size, or a cache failure) would leave Apply calling the helper with a
  stale KMT handle. Store the owning `ID3D11Texture2D*`/`LiveDepthTarget` in the
  post (or pin the cache entry) and release it after the helper.
- **Medium M2 - The reference branch leaks COM references on success and on
  failure.** The reference branch returns true at `device_wrapper.hpp:5963`
  before the existing cleanup at `:6058-6065`; consequently the
  `color_resource`/`flag_resource`/`before_resource` AddRefs from `create_shared`
  are never released on a successful deferred run (the evidence runs nine of
  them). On a reference `create_shared` failure at `:5924-5927`, the
  `color_handle`/`flag_handle`/`before_handle` locals, the corresponding
  resources, `before_texture`, the partial reference texture/resource/handle and
  the `live_depth` AddRef also leak; the caller's `postdraw.Release()` only
  cleans objects already stored in `post`. If `MakePostDrawObjects` fails at
  `:5952-5958`, the stored post objects are cleaned by the caller but the
  `live_depth` AddRef and the three resource refs still leak. Add an explicit
  cleanup/RAII path for the success and both failure returns, including the
  partial `create_shared` outputs.
- **Low L1 - The two-checksum equality is fail-closed evidence, not a positive
  pixel proof.** `image_flag_compare.comp` writes 1 when all four 32-bit sums
  match. The sizes/formats are matched here, so the specific “different
  size/format” risk is not present, but four-sum equality can collide,
  including a zero/zero or failed-checksum case; a positive `flag=1` should not
  be used as proof of pixel equality. The evidence only exercises flag=0 and
  has no positive control (e.g., identical reference fed to both sums). Add a
  positive control and a pixel-diff/stronger check before any live replacement.
- **Low L2 - `run.json exit_code=1` is not explained in the ABI 9 README.**
  The JSON records `capture_end_reason=frame-threshold`; the README should say
  this is harness termination, as the ABI 7/8 evidence notes did.
- **Low L3 - Minor dead/unrelated code remains.** `RunCapturedDepthBackgroundReplay`
  contains an empty `if (live != nullptr && live->reference != nullptr) {}`
  (`shader_probe.cpp:7438`), and the generic `RenderCapturedDrawVulkan` checksum
  pool was enlarged from 2 to 4 descriptors although it still allocates one
  set. Neither explains a failure, but both should be removed/folded for
  clarity.
- **Low L4 - The mismatch cause is not isolated.** The flag=0 is a real
  failure of the gate; the PS SRV/BC3/pipeline-state explanation is plausible
  and explicitly “likely”, but no sum-log or pixel diff is pinned. The next
  step is correctly identified; this remains an evidence limitation, not an
  overclaim.
- **Low L5 - No same-frame ABI 7 retry or positive ABI 9 harness.** A reference
  helper failure calls `post->Release()` and skips the postdraw for that frame;
  this is fail-closed, but the docs should state it. There is no positive ABI 9
  in-game run, live reference gate, or ABI 9 harness test; the default ABI 7/8
  paths remain the accepted ones.
- **Low L6 - The depth-cache mutex/single-context limit still applies to the
  longer deferral window.** The cache lock covers the copy/wait, not the
  helper's use; the tested path is one immediate context. The ABI 9 deferral
  makes that assumption more important; document it with the ownership fix.

### Residual limits

One RTX 5060/NVIDIA adapter, one 20MTD depth draw, one immediate context; the
live bundle still uses captured BC3/depth/before and live VB/IB/CB, no live PS
SRV, live draw arguments, cross-frame depth cache, reverse synchronization,
second game, AMD/Intel/WARP, D3D11 debug layer, GPU handle-leak measurement or
final-frame capture. The reference gate is opt-in and currently negative only;
no positive live replacement is accepted. The helper still creates a Vulkan
instance/device/pipeline per call.

### ABI 9 verdict

**Request fixes for M1/M2 before accepting the opt-in ABI 9 reference gate as
experimental retention. The negative gate result is accepted as fail-closed
only.** The ABI 9 plumbing, reference checksum resources, keyed mutex order,
default ABI 7/8 paths and evidence counts are otherwise correct; the gate
correctly avoids overwriting on the 9/9 negative run. M1/M2 are deferred
ownership/failure-cleanup defects, and the four-sum positive control is still
missing. After those fixes and the Lows, experimental retention of the
opt-in gate is reasonable; a positive live replacement remains blocked on the
reference mismatch/pixel-diff work.

---

## ABI 9 re-review (2026-12-10)

Scope: HEAD `688d3db`; code fix `9dbfba8`, review record `28b91f6`, evidence
re-pin `688d3db`. `git diff --stat 9dbfba8..HEAD -- src tests CMakeLists.txt`
is empty. Evidence build is `2026-12-10T11:17:14Z 28b91f68db5d`.

Tests: ran `build\bin\vultra_tests.exe`: **144 tests, 0 failures**. I did not
rerun the game, CTest, Vulkan validation or cleanup; I read the pinned logs.

Verdict: **accept experimental retention of the opt-in ABI 9 reference gate;
no positive live replacement is accepted.** M1/M2 are fixed; the gate remains
fail-closed at 9/9 `flag=0` with 0 failures and 0 validation errors. The
remaining L1-L6 items are documented limitations, not blockers for retaining
the opt-in negative gate. The default ABI 7 captured and ABI 8 strided paths
remain unchanged.

### M1/M2 confirmation

- **M1 fixed.** `PostDrawReplacement` now has an AddRef'd
  `depth_texture` (`device_wrapper.hpp:2867`), set from
  `live_depth.texture` (`:5967-5969`), and released in `Release` (`:2895-2897`).
  `live_depth.Release()` (`:6003`) drops the cache/local reference, while the
  post keeps the texture alive for the deferred Apply and its borrowed KMT
  handle cannot outlive it. The README and `verification.txt` record that the
  cache lock covers only the copy/queue wait, not the helper's later use, and
  that the gate is single immediate-context/swapchain.
- **M2 fixed.** The reference branch's `release_resources` lambda
  (`device_wrapper.hpp:5925-5942`) releases the color/flag/before/reference
  `IDXGIResource1` refs. On `create_shared` failure the partial
  reference texture/handle, color/flag/before handles/resources,
  `before_texture`, depth bundle and `live_depth` are cleaned before return
  (`:5948-5957`). On `MakePostDrawObjects` failure the resource refs and
  `live_depth` are released while the caller's `postdraw.Release()` cleans the
  stored post handles/textures/depth texture/bundle (`:5992-5997`). On success
  the resources are released after transfer and `live_depth` is released
  (`:6001-6003`); the post still owns its handles/textures and the AddRef'd
  depth texture. The reference resource is released/null before the lambda, so
  there is no double release. The leaks identified in the prior review are
  closed by inspection; no failure-injection run is pinned.

### L1-L6 confirmation

- **L1:** README and `verification.txt` explicitly say the four-sum equality is
  not a pixel proof, a zero/colliding sum could in principle produce `flag=1`,
  and no positive control or `flag=1` run exists. The 9/9 negative result is
  fail-closed only; no live replacement claim.
- **L2:** README explains `run.json` `exit_code=1` as
  `capture_end_reason=frame-threshold` harness termination; the verification
  repeats it.
- **L3:** the dead empty reference check is gone, the generic
  `RenderCapturedDrawVulkan` checksum pool is back to 2 descriptors, and the
  depth path still uses 4 descriptors for its two sets.
- **L4:** the mismatch cause remains provisional (live PS SRV/BC3 or pipeline
  state; sampler/mip and reference copy format/timing are also listed); no sum
  log or pixel diff is pinned. The next step is correctly identified.
- **L5:** `verification.txt` records `same_frame_fallback=none`: a
  reference-helper failure skips the overwrite for that frame rather than
  retrying ABI 7. No positive ABI 9 harness test exists; the default ABI 7/8
  exports remain.
- **L6:** README/verification document the depth-cache mutex limits and the
  single immediate-context/swapchain scope with the deferral window.

### Evidence

The pinned run has build `2026-12-10T11:17:14Z 28b91f68db5d`, 12 captured
frames, 9 `postdraw-live-depth-reference=deferred`, 9 `applied`, 9 `flag=0`,
0 `flag=1`, 0 copy/helper failures, 9
`live depth validation enabled=1 messenger=1` lines and 0 validation errors.
`run.json` reports 12 frames, `capture_end_reason=frame-threshold`,
`exit_code=1`, `success=true`, with the README explanation. The gate remains
opt-in and negative; the real draw is not skipped and `flag=0` leaves the RTV
untouched through the existing shader discard.

### ABI 9 re-review verdict

**Accept experimental retention of the opt-in ABI 9 reference gate for the
tested adapter; still no positive live replacement claim.** M1/M2 are closed:
the deferred post owns the depth texture, and the reference-branch resource/
handle cleanup is present on success and both failure returns. L1-L6 are
documented limitations (no positive control/pixel proof, provisional mismatch
cause, no same-frame ABI 7 retry/no positive ABI 9 harness, and the
single-context cache scope). The ABI 7/8 default paths and evidence counts are
unchanged. A positive ABI 9 `flag=1`, sum/pixel diff and live replacement
remain future work.

---

## ABI 9 positive review (2026-12-10)

Scope: HEAD `70c8496`; code `b4c2f6b` on `a7a0f14`; evidence/docs `70c8496`.
The requested `git diff --stat 9dbfba8..HEAD -- src tests CMakeLists.txt` is
**not** empty because `a7a0f14`/`b4c2f6b` are the new source under review; the
actual evidence-only check
`git diff --stat b4c2f6b..HEAD -- src tests CMakeLists.txt` is empty. I read
the pinned logs; ran `build\bin\vultra_tests.exe`: **144 tests, 0 failures**.
I did not rerun the game, CTest, Vulkan validation or cleanup.

Verdict: **accept experimental retention of the opt-in ABI 9 positive gate for
the tested adapter; still no default/general live replacement claim.** The
helper render is byte-identical to the real post-draw RTV for 8/8 reached
draws, the helper/reference/postdraw flags are 1, and the postdraw pass ran.
The final post-overwrite RTV is not pinned/compared; the always-on gate remains
a four-sum equality without a positive control. These are Low evidence/scope
items, not code blockers.

### Positive result verification

- **Counts.** The pinned logs contain 11 captured frames, 8 deferred, 8
  applied, 8 helper `flag_result=1`, 8 reference `flag=1`, 8
  `postdraw-flag=1`, 0 `flag=0`, 0 copy/helper failures, 8
  `live depth validation enabled=1 messenger=1` lines and 0 validation errors.
  I parsed all 8 logged helper/reference sum pairs; every pair is identical.
  All 8 test-only diffs log `mismatched=0 max_delta=0`. The `run.json` is build
  `b4c2f6b1703b`, 11 frames, `capture_end_reason=frame-threshold`,
  `exit_code=1`, `success=true`.
- **Flag log.** `ReadPostDrawFlag` is now called while the flag keyed mutex is
  still held, before `flag_mutex->ReleaseSync(0)` (`device_wrapper.hpp:6728-
  6744`); the postdraw-flag read at `:6673` was already in that scope. The
  helper `flag_result`, reference `flag=1` and `postdraw-flag=1` therefore
  support the overwrite claim; the previous `flag=0` was a post-release log
  read, not a render mismatch.
- **Pixel-diff correctness.** Both images are 1920x1080 RGBA8. The helper color
  is the internal `color_image` in `TRANSFER_SRC_OPTIMAL`; the reference is
  filled by the proxy's D3D11 `CopyResource` after the real draw, imported as
  `R8G8B8A8_UNORM`, transitioned `GENERAL -> TRANSFER_SRC_OPTIMAL`, and
  returned to `GENERAL`.
  Host buffers are `width * height * 4`; the copy uses tight
  `bufferRowLength=0`/`bufferImageHeight=0`, valid for this packed extent, and
  the loop reads four bytes per pixel. The color and reference images are
  distinct objects; the reference is copied after the real draw and waited on
  through the keyed mutex, so the diff is not helper-vs-itself or a stale
  pre-draw reference.
- **Cleanup.** The new sum/flag/diff host buffers and the read
  command/fence are destroyed or freed; the reference image is returned to
  `GENERAL`. I found no new leak in the diff path. The prior M1/M2 depth-texture
  ownership and reference-branch cleanup fixes remain present.

### Low findings

- **L1 - The final post-overwrite RTV is not pinned.** The diff compares the
  helper color to the real post-draw reference, which is the correct proof that
  the live-bundle render is byte-identical. It does not read back the game RTV
  after the fullscreen postdraw pass. `postdraw-captured` is logged 8 times,
  but `VULTRA_LIVE_RENDER_POSTDRAW_CAPTURE=1` is interpreted as a path by
  `CapturePostDrawTarget` (`device_wrapper.hpp:6461-6502`), and no captured
  target file is in the evidence directory or compared. The positive claim
  should remain “helper render byte-identical; postdraw pass ran with flag=1”
  until a final RTV capture/diff is pinned.
- **L2 - Stale/contradictory negative-gate claims remain.** The BENCHMARKS
  “ABI 9 live depth reference gate (eighth increment)” section still says the
  live render does not match and the next step is a positive run, although the
  ninth section says the earlier `flag=0` was a post-release log bug and the
  sums were identical. The KNOWN_ISSUES eighth text has the same historical
  contradiction. The BENCHMARKS/KNOWN_ISSUES ninth text also has duplicated
  wording (“four-sum equality the always-on gate is a four-sum equality”), and
  PROJECT_STATE/CHANGELOG say “no … byte-level proof” although the test-only
  pixel diff is byte-level. Mark the eighth section superseded or correct it.
- **L3 - The always-on gate is still a four-sum equality without a positive
  control.** The test-only pixel diff is byte-exact for 8/8, and the README
  correctly says it is not an always-on check; a zero/zero or colliding-sum
  result could still produce `flag=1`. A positive control (identical reference
  into both sums) or a stronger always-on check is required before promoting
  the gate/default.
- **L4 - The positive gate has no positive ABI 9 harness test.** The in-game
  run is positive, but the automated harness still covers ABI 3 and the ABI 9
  version/export/null checks; no second game, AMD/Intel/WARP, or GPU
  handle-leak measurement. The README states these limits.
- **L5 - `run.json exit_code=1` is not explained in the positive README.**
  The verification file explains frame-threshold termination; the README
  should carry the same sentence.
- **L6 - The new read command ignores `vkBeginCommandBuffer`/`vkEndCommandBuffer`
  results and does not wait idle after a failed read fence.** This is test-only
  diagnostic code; a failure would skip the diff, not affect the gate, but the
  failure path should be cleaned/checked.
- **L7 - `VULTRA_LIVE_RENDER_POSTDRAW_CAPTURE` is a path, not a boolean.**
  The README sets `=1`; the code treats that as a relative file name for the
  target capture. Use a real path or a separate flag, and archive the final
  target if the replacement claim is to include it.

### Scope and limits

The README correctly states: this proves the helper render, the live
VB/IB/CB/depth/cache path, the same-frame gate and the postdraw pass on the
tested draw/adapter; it does not prove all frames, the always-on four-sum
collision resistance/positive control, the final postdraw pixels, a second
game, AMD/Intel/WARP, or GPU handle leaks. The 8/8 is 8 of 11 captured frames
reached-and-applied; the test-only pixel diff is not the default gate. Those
limits are appropriately stated.

### ABI 9 positive verdict

**Accept experimental retention of the opt-in ABI 9 positive gate for the
tested adapter; no default/general live replacement is accepted.** The helper
color is byte-identical to the real post-draw RTV on all 8 reached draws,
helper/reference/postdraw flags are 1, the flag read is now reliable and the
postdraw pass ran. The remaining Lows are the final-RTV capture, stale
negative-section wording, the four-sum positive-control/always-on weakness, the
missing positive harness and the diagnostic cleanup notes. None is a code
blocker for retaining this opt-in gate; a final post-overwrite RTV diff and
stronger gate are required before promoting it or claiming the final presented
replacement.
