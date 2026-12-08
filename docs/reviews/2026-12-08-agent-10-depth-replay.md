# Independent review — T-112 depth-stencil capture and depth-tested replay

Reviewer: Agent 10 (Security / Compatibility / Review)
Date: 2026-12-08 (UTC)
Review base: `28baa90` ("Capture depth-stencil and replay a depth-tested game draw"),
with `a487a1a` (replay GPU selection) and `195e0b4` (refreshed evidence). The
depth replay code is unchanged between `28baa90` and `195e0b4`; `a487a1a` only
plumbs an optional GPU index. `07c6b2c` (T-111 fixes) landed after the analysis
and recaptured the depth evidence as `vultra-20mtd-draw2-depth2`; the post-review
status is in §9, and the final verification of the 09ae4cc/e88ff99/3711105 fixes
is in §10. This review also checks the interaction with the existing
colour/MSAA/sprite replay, the single-draw VGIR, and the T-112 docs.

Verdict at the original review: **conditionally accepted as experimental**. The
final follow-up verification in §10 accepts the fixed implementation as
experimental for the reviewed one-draw depth scope; see that section for the
remaining documentation, VGIR and test follow-ups.

The core claim is independently reproduced: the 20MTD draw 2 replay matches the
captured 1920x1080 RTV exactly (`0x1411f27d726abbb9`, 0/2,073,600, `max_delta=0`),
the magenta control changes 91,592 pixels/max 223, the forced-depth-fail capture
changes 9,598 pixels/max 1, the replay is exact on RTX 5060 and RTX 3050, and the
AMD iGPU differs by 59 pixels/max 1. The three vertex streams (12/8/0), four VS
CBs, BC3 12-mip chain, GREATER_EQUAL depth test, no depth writes and
ONE/INV_SRC_ALPHA blend are implemented and exercised.

The acceptance is conditional because **the depth upload is invalid Vulkan usage
and the "validation enabled" runs still log a validation error (H1)**. H2 (queue
family ownership and colour-attachment load access) was present at `195e0b4` and
is fixed in `07c6b2c`. H3 (the old capture lacks the new required SRV fields) was
resolved by the `07c6b2c` recapture `vultra-20mtd-draw2-depth2`. H1 remains in
`07c6b2c`: the recaptured `depth2` replay is exact
(`0x0e0d816239d394ca`, 0/2,073,600), the control changes 91,592 pixels/max 223,
and the forced-depth fail changes 9,655 pixels/max 1, but the `07c6b2c`
validation log still contains VUID-VkBufferImageCopy-aspectMask-09103. Medium
items M1–M8 should be resolved or explicitly accepted as known limitations before
promotion beyond the one-draw experimental label.

This review does **not** claim `Goal.md` is complete, does not approve general
D3D11 translation, the live/shared replacement paths, cross-vendor exactness, or
the sprite/VGIR review (separate document
`docs/reviews/2026-12-08-agent-10-msaa-sprite-vgir.md`).

Sections 1–9 are the historical review of the `28baa90`/`07c6b2c` state and
retain its original capture numbers (`0x1411…`, 9,598 forced-fail pixels, AMD 59).
The current `3711105` evidence, including the corrected AMD count, is in §10.

## 1. Scope and method

In scope:

- `src/translate/device_wrapper.hpp`: `CaptureDepthStencil`, multi-slot IA vertex
  capture, `vb_slots.txt`, depth probe fields, manifest additions, deferred
  manifest arguments.
- `src/translate/shader_probe.cpp`: `LoadCapturedDepthBackgroundDraw`,
  `RunCapturedDepthBackgroundReplay`, dispatch, result/JSON, cleanup, depth image
  upload/layout/barriers, D32_FLOAT_S8X24 and BC3 mip upload, three vertex
  bindings including stride 0, four VS UBOs, depth state, blend state, render pass
  dependencies and validation.
- `shaders/depth_background.vert`, `shaders/depth_background.frag`.
- `tests/vultra_tests.cpp` depth dispatch/VGIR tests.
- `src/translate/vgir.cpp` depth0 resource, D32 format names, checksums, notes.
- `docs/benchmarks/2026-12-08-depth-background-*.json`, `BENCHMARKS.md`,
  `TASKS.md` T-112/T-113, `COMPATIBILITY.md`, `PROJECT_STATE.md`,
  `docs/GOAL_STATUS.md`, `CHANGELOG.md`.

Method: source inspection at `195e0b4`; `vultra_tests.exe`; targeted
`vultra_bench` reruns of the archived capture and controls; cross-vendor GPU
selection runs; VGIR rerun; binary/source mutation tests for loader validation;
Vulkan validation logs under `%LOCALAPPDATA%\Vultra\logs`; comparison with the
archived JSON. No implementation file was modified. Reviewer scratch captures
and reports are under `%TEMP%\review-depth-*` and were not committed.

The working tree advanced during this review (the other review's fixes are being
applied). All line references are relative to committed `195e0b4` unless stated
otherwise. The uncommitted worktree was inspected only for integration conflicts;
it is not accepted by this document.

## 2. What I verified

### 2.1 Build, tests and archived replay

```
.\build\bin\vultra_tests.exe
  -> 74 test(s), 0 failure(s)

vultra_bench --translation-draw-replay --draw-capture-dir %TEMP%\vultra-20mtd-draw2-depth --validation
  -> game-depth-background-replayed; reference = rendered 0x1411f27d726abbb9;
     0/2,073,600; max_delta=0; rtv_changed=true

vultra_bench ... --draw-replay-control --validation
  -> control-detected; 0xb9c9d90484db16e5; 91,592 mismatches; max_delta=223

vultra_bench ... --draw-capture-dir %TEMP%\vultra-20mtd-draw2-depth-fail
  -> failed (expected); 0xd3bee66eb0f86325; 9,598 mismatches; max_delta=1

vultra_bench ... --gpus 0 / 1 / 2
  -> RTX 5060: exact 0x1411f27d726abbb9, 0 mismatches
  -> RTX 3050: exact 0x1411f27d726abbb9, 0 mismatches
  -> AMD Radeon(TM) Graphics: failed, 59 mismatches, max_delta=1,
     rendered 0x34b64ebff1a0e34b
```

The original `28baa90` capture is `%TEMP%\vultra-20mtd-draw2-depth`
(`0x1411f27d726abbb9`, forced fail 9,598). `07c6b2c` recaptured the same draw as
`%TEMP%\vultra-20mtd-draw2-depth2`: the normal replay is exact at
`0x0e0d816239d394ca`, the control is `0xb9c9d90484db16e5` with 91,592/max 223, and
the forced-depth fail is 9,655/max 1. Both captures use the same replay code; the
numbers differ because the capture frame is new. The H1 VUID is present in both.
`vultra_tests.exe` passes 76/76 at `07c6b2c` (74/74 at `195e0b4`).

The capture fields match the implementation: D32_FLOAT_S8X24, 1920x1080,
1 sample; BC3_UNORM, 2048x1024, 12 mips, 2,796,240-byte chain; VS CBs 48/176/368/32
bytes; VB slots 0/1/2, stride 12/8/0, files 48/32/20 bytes; six uint16 indices;
GREATER_EQUAL, no depth writes, ONE/INV_SRC_ALPHA, cull none. The 12-mip BC3
chain size and each mip offset compute correctly.

### 2.2 VGIR

```
vultra_bench --translation-vgir --draw-capture-dir %TEMP%\vultra-20mtd-draw2-depth
  -> valid=true; depth0 = D32_FLOAT_S8X24_UINT, 1920x1080, 1 sample,
     16,588,800 bytes, before=after=0xf4c173429798a325, changed=false;
     pass0 reads depth0; rtv0 before=0xd3bee66eb0f86325,
     after=0x1411f27d726abbb9, changed=true
```

The `depth0` resource, D32 format names and checksums are emitted as claimed.
The depth before/after checksums are identical in the captured directory, matching
the captured no-depth-write state. This is capture evidence, not a replay-side
depth readback (L7).

### 2.3 Mutation tests used to check the loader

Reviewer copies of the capture under `%TEMP%` (originals untouched):

| Mutation | Observed result |
|---|---|
| `rtv_samples=4` in the manifest | Accepted; result reports `rtv_samples=1` |
| `ib_format=58` with 24-byte R32 indices | Not rejected; replayed as UINT16; 9,598-pixel mismatch |
| remove `depth_after.bin`, run VGIR | `depth0.changed=true` with `after_checksum=""` |

These are the basis for M1, M4 and M5. The `ib_format` mutation is a real capture
shape that a future game could produce; it is not only a hostile-input case.
I repeated the three mutations on the `07c6b2c` `depth2` capture with the same
outcomes: `rtv_samples=4` is accepted and reported as 1; the 24-byte R32 index
capture is replayed as UINT16 and mismatches 9,655 pixels instead of being
rejected; removing `depth_after.bin` leaves `valid=true` but reports
`depth0.changed=true` with an empty after checksum.

### 2.4 Source checks

- `CaptureDepthStencil` releases the DSV, resource, texture, staging texture and
  device on every exit path; no leak found.
- `RunCapturedDepthBackgroundReplay` calls `cleanup()` on every early return after
  the cleanup lambda is defined; the command buffer and fence are freed on both
  the success and submit-failure paths. No leak found.
- The colour and texture image/barrier transitions, BC3 mip copy offsets, UBO
  descriptor set 0 bindings 0–3, texture set 1 binding 0, three vertex bindings,
  index binding and dynamic viewport/scissor are consistent with the captured
  state for this draw.
- Stride-0 slot 2 (`COLOR0`, offset 4, R8G8B8A8_UNORM) is accepted by the Vulkan
  validation layer and matches the D3D state; no VUID was reported for it.
- The render-pass depth load is an `EARLY_FRAGMENT_TESTS_BIT` load; the depth
  barrier's destination stage is correct for that load. The colour load read is
  *not* covered by the access mask (H2).
- The immediate `EndFullDrawCapture` and deferred `WriteFullDrawManifest` format
  strings and argument counts match after the depth fields were inserted; I
  counted both. The deferred writer still omits `rtv_samples` and `vb_slots.txt`
  (L4).
- The new shaders are hand translations with `set=0` bindings 0–3 for VS CBs,
  `set=1` binding 0 for the BC3 sampler, and matching locations for
  POSITION/COLOR/TEXCOORD. The exact output and the controls support the
  translation for this draw.

### 2.5 Regression check

The Aperture draw 10 sprite replay was rerun with validation:

```
game-aperture-sprite-replayed; 0x3f6f41105ca8d063; 0/921,600; max_delta=0
```

No regression from the depth/VGIR changes was observed in the sprite path. The
resolved-MSAA caveat remains: the proxy resolves before capture, so this is
resolved-output replay, not per-sample MSAA replay. The dispatch order
(`depth -> aperture -> colour -> generic`) does not collide because the shader
hashes, texture format (77 vs 72) and `dsv_ok` differ.

## 3. Findings

### High

#### H1 — The depth upload copies both depth and stencil aspects in one `VkBufferImageCopy`

At `195e0b4`, `RunCapturedDepthBackgroundReplay` creates a
`VK_FORMAT_D32_SFLOAT_S8_UINT` image with both aspects
(`src/translate/shader_probe.cpp:4822-4827`) and issues:

```cpp
depth_copy.imageSubresource.aspectMask =
    VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
```

(`src/translate/shader_probe.cpp:5265-5271`). Vulkan requires a single aspect bit
for `VkBufferImageCopy`: **VUID-VkBufferImageCopy-aspectMask-09103**, "The
aspectMask member of imageSubresource must only have a single bit set". The
validation layer reports exactly that at runtime:

```
[ERROR] [vulkan] [Vulkan validation] vkCmdCopyBufferToImage():
pRegions[0].imageSubresource.aspectMask is
VK_IMAGE_ASPECT_DEPTH_BIT|VK_IMAGE_ASPECT_STENCIL_BIT (only one bit allowed).
The Vulkan spec states: ... VUID-VkBufferImageCopy-aspectMask-09103
```

I reproduced this with the reviewer rerun and found the same line in the archived
evidence log (`benchmark-20261207-190725.log` and the refreshed
`benchmark-20261207-191249.log`). The archived
`docs/benchmarks/2026-12-08-depth-background-replay.json` says
`"validation_enabled": true` and `"validation_note": "validation layer enabled"`,
and `BENCHMARKS.md:1705-1707`, `TASKS.md:102`, `PROJECT_STATE.md:138` and
`CHANGELOG.md:262` present the run as validation-enabled without noting the
error. The control run with `--validation` also logs the same VUID.

The `07c6b2c` recapture did not fix it. The `depth2` normal replay with
`--validation` still logs the same VUID (`benchmark-20261207-193131.log`; reviewer
rerun `benchmark-20261207-193421.log`), and the refreshed evidence JSON still
records `"validation_enabled": true` with no error field. The result schema still
has no validation error count. The new capture is exact
(`0x0e0d816239d394ca`), but the depth upload remains invalid Vulkan usage.

Impact: the depth upload is undefined behaviour, not just a cosmetic VUID. The
exact NVIDIA/RTX 3050 result is empirical; another driver may copy only one
aspect, reject the copy, or lay the data out differently. The AMD iGPU's 59-pixel
difference is a plausible symptom (T-113 already lists "upload layout" as a
candidate). The evidence is not validation-clean and cannot be cited as such.

Required action:

1. Copy the depth aspect only. Either (a) create a `VK_FORMAT_D32_SFLOAT` image,
   repack the 8-byte D32S8 capture to 4-byte depth on the CPU, and use a
   DEPTH-only view, or (b) keep D32S8, set `aspectMask = DEPTH_BIT` only, and set
   `bufferRowLength = width * 2` so the depth-only copy skips the stencil/padding
   bytes. Leave the stencil aspect at `DONT_CARE` because stencil testing is
   disabled.
2. Remove the combined aspect from the depth transition if the image becomes
   depth-only; otherwise keep the barrier aspects consistent with the image.
3. Add a validation error count to `CapturedDrawReplayResult`/JSON or fail the
   replay when the debug callback receives an error, so "validation enabled"
   cannot be confused with "validation clean".
4. Regenerate the normal, control, fail and cross-vendor evidence after the fix,
   and state the VUID and its resolution in `BENCHMARKS.md`/`TASKS.md`/`CHANGELOG`.

This is a **High** finding, not Critical: the path is an offline one-draw
diagnostic, the current NVIDIA result is exact, and no memory safety or security
issue is involved. It is nevertheless API-invalid and blocks acceptance as
validation-clean evidence.

#### H2 — The depth-path barriers omit queue-family ownership fields and the colour-attachment load read

At `195e0b4`, the depth replay's `VkImageMemoryBarrier` is zero-initialized
(`src/translate/shader_probe.cpp:5197`) and never sets
`srcQueueFamilyIndex`/`dstQueueFamilyIndex`. The older Unity replay explicitly
sets both to `VK_QUEUE_FAMILY_IGNORED` (`:2596-2597`); the new depth path
regressed. On a device whose graphics queue family is not index 0, the zero values
describe an ownership transfer involving family 0 rather than a same-queue
barrier. This is latent on the RTX 5060 (queue family 0) and was not flagged by
the validation layer there, but it is an API correctness defect and a portability
risk.

The same replay uses `VK_ATTACHMENT_LOAD_OP_LOAD` for the colour attachment
(`:5018`) but the transfer-to-colour barrier's destination access is write-only
(`:5217`) and the render-pass external dependency's destination access is
write-only for colour (`:5049-5052`). The load is a
`VK_ACCESS_COLOR_ATTACHMENT_READ_BIT` access; it is not included. The depth load
is correctly covered by `EARLY_FRAGMENT_TESTS` and the depth read/write access.

`07c6b2c` commits this fix for the depth path: it sets
`VK_QUEUE_FAMILY_IGNORED` and includes `COLOR_ATTACHMENT_READ_BIT` in the colour
barrier and subpass dependency. It is not part of `195e0b4`. The `depth2`
validation rerun logs only the H1 VUID, not a queue-family/access error, so the
fix is effective on the tested machine; verify on a non-family-0 device if
available. The same defect was independently found in the sprite/VGIR review for
the other new paths, so the fix should remain applied consistently.

Required action: set both queue-family indices to `VK_QUEUE_FAMILY_IGNORED` on
all barriers on these images; include `COLOR_ATTACHMENT_READ_BIT` in the colour
destination masks; add a static review/test check; verify on a non-family-0
device if available.

### Medium

#### M1 — `ib_format`, `vb_offset` and `ib_offset` are not validated by the depth loader; indices are always UINT16

`LoadCapturedDepthBackgroundDraw` reads `ib.bin` and checks its size with a
2-byte index assumption (`src/translate/shader_probe.cpp:1784`) but never parses
`ib_format`, `vb_offset` or `ib_offset`. The replay binds
`VK_INDEX_TYPE_UINT16` at offset 0 (`:5298`). A capture with 32-bit indices
(`ib_format=58`) is not rejected; the reviewer mutation with a 24-byte R32 index
buffer was replayed as UINT16 and produced a 9,598-pixel mismatch rather than
`unsupported-capture`. The generic loader already gates `ib_format == 57`
(`:961`); the depth loader should do the same, or select the correct index type
and size.

Impact: a future capture with R32 indices, or a reused directory with mismatched
metadata, is silently mis-replayed. The current archived capture uses 57/0/0, so
the evidence is valid, but the loader is not a faithful capture validator.

Required action: parse and require `ib_format == 57`, `vb_offset == 0`,
`ib_offset == 0` (or apply the offsets), use the format-correct index count/size
and `VK_INDEX_TYPE_*`, and add malformed-capture tests.

#### M2 — Attribute size/offset bounds and negative vertex indices are not validated

The vertex coverage check at `src/translate/shader_probe.cpp:1800-1806` only
requires `(highest_vertex + 1) * stride <= data.size()` (stride 0 is treated as
1). It does not check `attribute.offset + format_size` against the stride or the
buffer, and it does not compute the **lowest** vertex index:

```cpp
const int64_t highest_vertex = base_vertex + max_index;
if (highest_vertex < 0 ||
    (static_cast<uint64_t>(highest_vertex) + 1) * stride > binding.data.size())
```

A capture with POSITION at offset 0, stride 4 and a 12-byte R32G32B32 format can
pass the coverage check while every vertex fetch reads past the declared stride,
and the last vertex can read past the buffer. A negative `base_vertex` with a
large positive `max_index` can pass `highest_vertex >= 0` while lower indices are
negative, causing a negative vertex fetch. The pipeline attribute descriptions
are built from the unchecked offsets at `:5107-5108`.

Impact: malformed or future captures can produce out-of-bounds vertex fetches,
validation errors, or robustness-dependent rendering instead of a clean
rejection. This is local-input hardening, not remote attack surface, but the
harness should fail closed.

Required action: compute both `min_index` and `max_index`; require
`base_vertex + min_index >= 0`; for each attribute require
`offset + format_size <= stride` (for non-zero stride) and
`offset + format_size <= data.size()`; validate slot distinctness; use 64-bit
arithmetic; add malformed-capture tests.

#### M3 — The depth capture does not record DSV read-only flags or the mip slice

`CaptureDepthStencil` checks only `dsv_desc.ViewDimension == TEXTURE2D` and the
texture dimensions (`src/translate/device_wrapper.hpp:319-347`). It ignores
`dsv_desc.Flags` (`D3D11_DSV_READ_ONLY_DEPTH`/`READ_ONLY_STENCIL`) and
`dsv_desc.Texture2D.MipSlice`. Consequences:

- A valid D3D11 state with a read-only depth DSV and `DepthWriteMask=ALL` is
  captured as `depth_write=1` even though the DSV suppresses writes. The current
  replay rejects `depth_write=1`, so it fails rather than silently writing, but
  the manifest metadata is wrong and a future depth-write replay would diverge.
- A DSV created for a non-zero mip slice captures mip 0. The manifest records the
  resource dimensions and mip-0 data, not the bound subresource.
- `depth_probe.txt` does not record either field, so the capture cannot be
  audited from the probe.

Required action: record `Flags` and `Texture2D.MipSlice` in the state/probe;
reject or handle non-zero mip slices and read-only depth; keep stencil read-only
separate. Add a capture/probe test if practical.

#### M4 — `rtv_samples` and `rtv_ok` are not parsed by the depth loader; the result always reports 1

`RunCapturedDepthBackgroundReplay` sets `result.rtv_samples = draw.rtv_samples`
(`src/translate/shader_probe.cpp:4691`), but `LoadCapturedDepthBackgroundDraw`
never parses `rtv_samples`, so the struct default is 1. The reviewer mutation
with `rtv_samples=4` was accepted and still reported `rtv_samples=1`. The loader
also does not require `rtv_ok=1`, so a reused directory with stale RTV files can
be consumed.

The current capture is single-sample, so the evidence value is correct by
accident. The sprite path parses and reports the sample count and the
resolved-on-capture caveat; the depth path should do the same or explicitly
reject non-1 sample counts.

Required action: parse `rtv_samples` and `rtv_ok`; reject `rtv_ok != 1`; report
the captured sample count and a resolved flag; reject or annotate `samples > 1`
instead of silently reporting 1.

#### M5 — VGIR reports `depth0.changed=true` when `depth_after.bin` is missing

`src/translate/vgir.cpp:360-362` computes:

```cpp
depth_res.changed =
    !depth_res.before_checksum.empty() &&
    depth_res.before_checksum != depth_res.after_checksum;
```

If `depth_after.bin` is missing, `after_checksum` is empty, so `changed=true`.
The reviewer removal of `depth_after.bin` produced `changed=true` with
`after_checksum=""` and no error, which falsely reports that the draw wrote
depth. This is exactly the kind of partial-capture evidence a replay review must
not trust.

Required action: require both checksums to be non-empty before comparing
(`!before.empty() && !after.empty() && before != after`), and either mark the
resource incomplete or set `valid=false`/add an error. Add a VGIR test for a
missing `depth_after.bin` (and for a missing `depth_before.bin`).

#### M6 — The new depth path has no automated GPU or validation-error coverage

`tests/vultra_tests.cpp:2668-2702` only checks that a capture without
`vb_slots.txt` is rejected. There is no test for the depth format/dimensions,
missing `depth_before.bin`, `ib_format`, attribute bounds, `rtv_samples`,
`rtv_ok`, missing `depth_after.bin`, or the actual depth upload/replay. The
validation VUID in H1 therefore escaped the 74-test suite; the unit test still
passes.

Required action: add loader rejection tests for the fields above; add a GPU
integration test or a bench mode that fails on a validation error; record a
`validation_error_count` in the JSON so evidence can be checked automatically.
This is also the mechanism that would have caught H1 before archiving.

#### M7 — Reusing `VULTRA_DRAW_FULL_DIR` can leave a stale `vb.bin`

`BeginFullDrawCapture` accepts an existing directory (`device_wrapper.hpp:731-733`)
and writes `vb0.bin`, then copies it to `vb.bin` with
`CopyFileW(..., FALSE)` (`:763-764`). `FALSE` means "fail if the destination
exists"; the return value is ignored. On a second capture into the same
directory, `vb.bin` remains the old buffer while `vb0.bin`, `manifest.txt`,
`vb_slots.txt` and the depth files are new. The legacy colour/sprite replay reads
`vb.bin`, so it can silently replay stale vertex data.

The current evidence uses unique `%TEMP%` directories, so it is not affected. The
capture harness should not rely on that.

Required action: use `CopyFileW(..., TRUE)` or write `vb.bin` directly; or create
a unique subdirectory/clean the directory before capture.

#### M8 — VGIR still models only `vb0`; the depth draw's `vb1` and `vb2` are missing

`src/translate/vgir.cpp:292-311` emits a single `vb0` resource from `vb.bin` and
the manifest `stride`. It ignores `vb_slots.txt` and `vb1.bin`/`vb2.bin`. The
archived depth VGIR therefore lists `vb0` (48 bytes) but not the other two
streams (32 and 20 bytes), even though the draw is a three-stream draw. The graph's
read set is incomplete, so its "dependencies are conservative" claim does not
hold for this capture.

This is an MVP-scope limitation, but it is directly in the T-112/VGIR interaction
and can mislead a scheduler or a reader. Required action: emit one resource per
`vb_slots.txt` line with slot/stride/offset and add a read edge for each; add a
test. Until then, document that VGIR models only slot 0.

### Low

- **L1 — "all IA vertex-stream slots" overclaims.** `IAGetVertexBuffers(0, 16, ...)`
  (`device_wrapper.hpp:748`) captures slots 0–15 of D3D11's 32. The docs say "every
  IA vertex-stream slot" (`BENCHMARKS.md:1683`, `TASKS.md:102`,
  `PROJECT_STATE.md:138`). Capture all 32 or say "slots 0–15".
- **L2 — Untrusted `file=` tokens are joined without a root check.**
  `vb_slots.txt` and `constant_buffers.txt` values are used as
  `root / file->second` (`shader_probe.cpp:1708`, `:1751`), so a capture can
  request `..\..\` relative paths, absolute paths, or huge files. This is a local
  capture-input hardening issue; allowlist `vb[0-9]+.bin`/`vs_cb[0-3].bin` or
  canonicalize under the capture root, and cap read sizes.
- **L3 — The forced-depth-fail control is a manually modified capture.** The
  evidence points at `%TEMP%\vultra-20mtd-draw2-depth-fail` with
  `depth_before.bin` overwritten by 1.0 values; there is no CLI option or script
  that reproduces it. The result is valid, but the evidence is not a single
  reproducible command. Add a `--draw-replay-depth-fail` control or a script that
  derives the fail capture from the archived one.
- **L4 — Deferred writer/docs lag the new fields.** `WriteFullDrawManifest`
  (`device_wrapper.hpp:1133`) still omits `rtv_samples` and does not write
  `vb_slots.txt`; the deferred path is an uninstalled prototype, so this is a
  limitation rather than a replay bug. `docs/VGIR_MVP.md` still lists "Add a
  captured depth buffer" as a next step even though T-112 added it. The
  `BENCHMARKS`/`CHANGELOG` validation wording should be qualified as in H1.
- **L5 — `--gpus` documentation and semantics.** `--gpus` is documented as a
  bridge-mode option (`src/cli/main.cpp:139`) but is now accepted by draw replay
  (`:73`); `SelectReplayGpu` indexes the filtered usable-GPU list, not
  necessarily the `--list-gpus` index. Document the replay semantics and test an
  out-of-range/non-usable index.
- **L6 — Command-buffer begin/end results are ignored.** `vkBeginCommandBuffer`/
  `vkEndCommandBuffer` return values are not checked
  (`shader_probe.cpp:5196`, `:5315`), so a recording failure is reported as
  "submit/wait failed". Minor error-reporting issue.
- **L7 — The replay never reads the depth image back.** The colour image is
  compared; `depth_after.bin` is not loaded by the replay, and the depth image
  lacks `TRANSFER_SRC`. "No depth writes" is verified from the pipeline state and
  the capture's identical before/after checksums, not from the replay's depth
  attachment. Either add a depth readback or state this explicitly in the result
  note; do not claim replay-side depth verification.
- **L8 — VGIR state fidelity for this depth draw.** `pass0` records only the
  `blend` enable flag, not the ONE/INV_SRC_ALPHA equation; it also does not record
  stencil/scissor state. The VGIR cannot reproduce the depth draw's blend
  equation. This is a known MVP limitation and is also covered by the sprite/VGIR
  review, but it limits what the depth graph proves. `07c6b2c` adds streaming
  checksums, so the former 16 MiB/4K checksum cap is addressed; the blend
  equation/stencil/scissor gap remains.
- **L9 — Capture cost.** `CaptureDepthStencil` performs two full
  GPU-to-CPU readbacks (2 × 16.6 MB at 1080p) and copies up to 16 vertex buffers
  synchronously per captured draw. This is offline instrumentation, not a hot
  path, but it should be documented if capture is enabled while a game is
  running.

## 4. Post-review integration — H3 resolved in 07c6b2c

### High (integration) — H3 (resolved): the old captures lack the new required SRV fields

This risk was real at `195e0b4`. The `07c6b2c` fix adds
`texture_srv_most`/`texture_srv_mips` to `FullDrawState`, the capture manifest and
`LoadCapturedDepthBackgroundDraw` (and the Aperture loader). The archived
`%TEMP%\vultra-20mtd-draw2-depth` capture from `28baa90` does **not** contain
those fields; with the new loader it returns `unsupported-capture`. The same
applies to the old Aperture capture.

`07c6b2c` also recaptured the depth draw as
`%TEMP%\vultra-20mtd-draw2-depth2`; its manifest contains
`texture_srv_most=0 texture_srv_mips=12`, and the new replay is exact at
`0x0e0d816239d394ca`. H3 is therefore resolved **for the new evidence**. Do not
cite the old `vultra-20mtd-draw2-depth` capture with a build that requires the new
fields; the refreshed docs/JSONs must point at `depth2`. Verify the Aperture
recapture likewise uses a directory with the new fields. Add an old-manifest
compatibility test only if old captures must remain replayable.

## 5. Follow-up tasks

| Proposed | Owner | Work |
|---|---|---|
| T-114 | Agent 3/4 | Fix H1 depth upload (depth-only aspect/repack; remove combined copy), add validation error accounting, refresh validation-clean evidence. |
| T-115 | Agent 3/4 | Harden the depth loader: `ib_format`/offsets, attribute size/offset bounds, min/max vertex, `rtv_ok`, `rtv_samples`, DSV read-only/mip slice, slot distinctness; tests. `07c6b2c` added these for the colour/sprite paths only. |
| T-116 | Agent 4 | VGIR: `depth0.changed` missing-after fix; emit `vb0`–`vbN` from `vb_slots.txt`; blend equation/stencil/scissor state. `07c6b2c` already added missing-binary `valid=false` and streaming checksums. |
| T-117 | Agent 3/11 | Capture hygiene: overwrite `vb.bin`, path allowlist for `file=` tokens, 32-slot or wording fix. |
| T-118 | Agent 9 | Automated depth replay/validation test or bench gate; ensure validation errors fail or are recorded. |
| T-119 | Agent 3/9 | Reproducible forced-depth-fail control (CLI/script); docs for validation wording, `--gpus`, `VGIR_MVP` next step. |
| T-113 | Agent 3/4/9 | Continue the AMD 59-pixel investigation; H1's invalid depth upload is a candidate. |
| T-111 | Lead | Track closure; this document covers the depth replay and VGIR interaction conditionally, not the sprite/VGIR review. |

## 6. Honesty boundaries

- One captured draw from one game, one state: D32_FLOAT_S8X24, single sample,
  GREATER_EQUAL, no depth writes, ONE/INV_SRC_ALPHA, full-target scissor. Stencil
  tests, depth-write replay, MSAA depth, other depth formats, MRT, instancing,
  indirect draws, scissor/depth-bias state and other games are untested.
- The normal replay is exact on RTX 5060 and RTX 3050 and differs by 59 pixels/max
  1 on the AMD iGPU. This is not cross-vendor exactness.
- The exact match exercises the captured texture, VS CBs, vertex streams and
  blend state; the magenta control proves the colour output path can change; the
  forced-depth-fail capture proves the depth attachment participates. The depth
  attachment's replay-side post-state is not read back.
- The validation run is not validation-clean at `195e0b4` or `07c6b2c` (H1). Do
  not describe it as validation-clean until H1 is fixed and the reports are
  regenerated.
- `Goal.md` is not complete. This is an offline one-draw diagnostic, not a game
  translation layer, not a live renderer, and not a performance result.

## 7. Reproduction commands

```powershell
.\build\bin\vultra_tests.exe

# 28baa90 capture
$cap = "$env:TEMP\vultra-20mtd-draw2-depth"
$fail = "$env:TEMP\vultra-20mtd-draw2-depth-fail"

# 07c6b2c recapture
$cap2 = "$env:TEMP\vultra-20mtd-draw2-depth2"
$fail2 = "$env:TEMP\vultra-20mtd-draw2-depth2-fail"

.\build\bin\vultra_bench.exe --translation-draw-replay --draw-capture-dir $cap2 --validation
.\build\bin\vultra_bench.exe --translation-draw-replay --draw-capture-dir $cap2 --draw-replay-control --validation
.\build\bin\vultra_bench.exe --translation-draw-replay --draw-capture-dir $fail2

.\build\bin\vultra_bench.exe --translation-draw-replay --draw-capture-dir $cap2 --gpus 0
.\build\bin\vultra_bench.exe --translation-draw-replay --draw-capture-dir $cap2 --gpus 1
.\build\bin\vultra_bench.exe --translation-draw-replay --draw-capture-dir $cap2 --gpus 2

.\build\bin\vultra_bench.exe --translation-vgir --draw-capture-dir $cap2

# Regression check
.\build\bin\vultra_bench.exe --translation-draw-replay --draw-capture-dir "$env:TEMP\vultra-aperture-idx10-final" --validation
```

Validation logs: `%LOCALAPPDATA%\Vultra\logs\benchmark-*.log`. Reviewer logs for
this review include `benchmark-20261207-191047.log`,
`benchmark-20261207-192403.log`, `benchmark-20261207-193131.log` and
`benchmark-20261207-193421.log`; each contains the H1 VUID for the depth upload.
Reviewer scratch reports are under `%TEMP%\review-depth-*.json`; reviewer
mutation copies are `%TEMP%\review-depth-rtvsamples4`,
`%TEMP%\review-depth-ib32` and `%TEMP%\review-depth-noafter`. The original
captures were not modified.

## 8. Verdict

**Conditionally accepted as experimental.** The depth-tested replay is a real,
reproducible one-draw result with strong controls, and it does not regress the
existing sprite path. The original `28baa90` evidence and the `07c6b2c`
recapture both reproduce exactly on the RTX 5060; the RTX 3050 is exact and the
AMD iGPU differs by 59 pixels/max 1. H2 is fixed in `07c6b2c`; H3 is resolved by
the `depth2` recapture. It cannot be accepted as validation-clean or promoted
beyond the experimental label until H1 is fixed and the evidence is regenerated
validation-clean, and the Medium loader/VGIR gaps are addressed or explicitly
accepted. `Goal.md` is not complete.

## 9. Post-review evidence refresh (07c6b2c)

After the analysis above, `07c6b2c` ("Address T-111 review findings") landed. I
reran the current `07c6b2c` build:

```
vultra_tests.exe
  -> 76 test(s), 0 failure(s)

vultra_bench --translation-draw-replay --draw-capture-dir %TEMP%\vultra-20mtd-draw2-depth2 --validation
  -> game-depth-background-replayed; reference = rendered 0x0e0d816239d394ca;
     0/2,073,600; max_delta=0; rtv_changed=true
  -> validation log still contains VUID-VkBufferImageCopy-aspectMask-09103

vultra_bench ... --draw-replay-control --validation
  -> control-detected; 0xb9c9d90484db16e5; 91,592/max 223

vultra_bench ... --draw-capture-dir %TEMP%\vultra-20mtd-draw2-depth2-fail
  -> failed (expected); 0xd3bee66eb0f86325; 9,655/max 1
```

Status of the findings:

| Finding | Status at 07c6b2c |
|---|---|
| H1 invalid combined depth/stencil copy | **Open**; same VUID in the `depth2` validation run |
| H2 queue-family/colour-load access | Fixed; `depth2` validation logs only H1 |
| H3 old capture missing SRV fields | Resolved by the `depth2` recapture; old `depth` capture must not be cited |
| M1 index format/offsets | Open; rechecked on `depth2` at 07c6b2c (R32 replayed as UINT16) |
| M2 attribute bounds/min vertex | Open for the depth loader |
| M3 DSV read-only/mip slice | Open |
| M4 `rtv_samples`/`rtv_ok` | Open; rechecked on `depth2` (`rtv_samples=4` reported as 1) |
| M5 VGIR `depth0.changed` missing-after | Open; rechecked on `depth2`; `07c6b2c` requires `depth_before` but not `depth_after` |
| M6 depth GPU/validation tests | Partial; 76 unit tests, still no depth GPU/validation assertion |
| M7 stale `vb.bin` on reused directory | Open |
| M8 VGIR multi-slot `vb1`/`vb2` | Open |
| L1–L9 | Mostly open; `07c6b2c` addresses the 4K checksum cap and some docs |

The recapture changes the evidence numbers, not the H1 conclusion at `07c6b2c`:
the depth upload still used a two-aspect `VkBufferImageCopy` and the validation
layer still reported the error. That was fixed in `09ae4cc`; the final
verification is below.

## 10. Final follow-up verification (09ae4cc, e88ff99, 3711105, 79ecbea)

Reviewed build: `Vultra 0.1.0 (Release, build 2026-12-08T01:49:21Z
3711105f3435)`. Captures: `%TEMP%\vultra-20mtd-draw2-depth3` and the Aperture
sprite `%TEMP%\vultra-aperture-idx10-final2`. I did not modify implementation
files. The reviewer reruns were made with the clean `3711105` binary; the
archived JSONs under `docs/benchmarks/` are the `79ecbea` evidence.

### 10.1 H1 — depth upload fixed, validation clean

`RunCapturedDepthBackgroundReplay` now uses
`depth_copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT` with
`depth_copy.bufferRowLength = draw.depth_width * 2`
(`src/translate/shader_probe.cpp:5411-5417`). That is the correct depth-only
layout for the captured 8-byte D32S8 texels: 4 bytes of depth per texel with an
8-byte row pitch. The depth image/view still declares the stencil aspect and the
render pass uses `DONT_CARE` for stencil; stencil testing is disabled, so the
undefined stencil contents are not read. No validation error was reported.

Evidence:

| Run | Result |
|---|---|
| Normal, `--validation` | `game-depth-background-replayed`; reference = rendered `0xf2c6d30f04050f96`; 0/2,073,600; max_delta=0; `validation_error_count=0` |
| Magenta control, `--validation` | `control-detected`; `0xb9c9d90484db16e5`; 91,592/max 223; `validation_error_count=0` |
| Forced-depth fail | `failed` (expected); `0x4f3a0e4bd64ca568`; 4,911/max 2 |
| Reviewer log | no `VUID-VkBufferImageCopy-aspectMask-09103`, no Vulkan error |

The `validation_error_count` field is populated by the instance debug callback
(`src/vulkan/instance.cpp:20-24`, `src/translate/shader_probe.cpp:4871-4872`) and
emitted in the replay JSON. It is a useful improvement over the prior
"validation enabled" ambiguity.

### 10.2 H2 — queue-family and colour-load access fixed

The current depth path initializes its image barriers with
`VK_QUEUE_FAMILY_IGNORED` (`shader_probe.cpp:5342-5344`; the same barrier struct
transitions the colour and texture images), and includes
`VK_ACCESS_COLOR_ATTACHMENT_READ_BIT` in
the colour load barrier and render-pass dependency
(`:5195`, `:5364`). The same is true of the colour, sprite and older Unity
barriers (`:2527`, `:2660`, `:4117`, `:4665`). The depth and sprite validation
reruns reported `validation_error_count=0`, and the sprite replay still matches
exactly (`0x3f6f41105ca8d063`, 0/921,600, `rtv_samples=4`). No queue-family or
load-access VUID was observed.

### 10.3 M1/M2/M4/M3 — capture validation fixed

I repeated the loader mutations against the current `3711105` binary. All were
rejected before replay, and none produced a false exact match:

| Mutation | Observed result |
|---|---|
| `rtv_samples=4` | `unsupported-capture`; "buffer/RTV metadata is not supported" |
| `rtv_ok=0` | `unsupported-capture`; same |
| `ib_format=58` (R32 indices) | `unsupported-capture`; same |
| `vb_offset=4` | `unsupported-capture`; same |
| `vb_slots` slot 0 stride 4 with POSITION (12 bytes) | `unsupported-capture`; "attribute exceeds its binding" |
| `base_vertex=-1` (minimum index 0) | `unsupported-capture`; "vertex data does not cover the indexed draw" |
| `depth_mip_slice=1` | `unsupported-capture`; "buffer/RTV metadata is not supported" |
| `depth_read_only=1` + `depth_write=1` | Accepted and exact; the loader coerces the effective write to zero |
| `vb_slots` file `../vb0.bin` | `unsupported-capture`; "unsafe file name" |

The code now parses `rtv_ok`, `rtv_samples`, `ib_format`, `vb_offset`,
`ib_offset`, `depth_read_only` and `depth_mip_slice`; it requires 57/0/0/1/1/0,
validates each attribute's size/offset against the binding and data, and checks
both `base_vertex + min_index` and `base_vertex + max_index`
(`shader_probe.cpp:1687-1695`, `:1826-1848`, `:1925-1932`). The result reports
the captured `rtv_samples=1`.

### 10.4 M3 — DSV read-only and mip slice

`CaptureDepthStencil` records `D3D11_DSV_READ_ONLY_DEPTH` and
`Texture2D.MipSlice` in the state and probe; non-zero mip slices are rejected
before capture (`device_wrapper.hpp:343-347`, `:388-397`). The depth probe now
contains `read_only_depth=0 mip_slice=0` for the reviewed capture, and the
read-only/write mutation above verified the replay-side coercion. The manifest
also carries both fields. Residual: the read-only flag is not emitted in the
VGIR pass state, so a future read-only DSV capture with the raw depth-write state
`ALL` would be represented as a write in VGIR even though the replay suppresses
it (Low; the current capture is read-only=0).

### 10.5 M5 — VGIR requires both depth buffers

Removing `depth_after.bin` produced `valid=false`, `error="incomplete capture:
missing depth_after.bin"`, and `depth0.changed=false` with an empty after
checksum. Removing `depth_before.bin` was rejected symmetrically. A missing
`ib.bin` and a truncated `ib.bin` were also rejected. The `depth0.changed` guard
now requires both checksums (`vgir.cpp:446-449`).

### 10.6 M7 — `vb.bin` overwrite

`CopyFileW(..., TRUE)` is now used for `vb0.bin -> vb.bin`
(`device_wrapper.hpp:774`), so a reused `VULTRA_DRAW_FULL_DIR` no longer leaves
a stale `vb.bin`. The code path was inspected; no runtime capture-repeat test was
available because that requires re-running the game.

### 10.7 M8 — VGIR multi-stream emission

The depth VGIR emits:

| Resource | Bytes | Stride |
|---|---:|---:|
| `vb0` | 48 | 12 |
| `vb1` | 32 | 8 |
| `vb2` | 20 | 0 |

It also emits `blend_src=2`, `blend_dst=6`, `blend_op=1`,
`blend_src_alpha=2`, `blend_dst_alpha=6`, `blend_op_alpha=1`, and
`depth0 changed=false` with both checksums present. `vb2`'s stride 0 is
correct for the captured per-vertex COLOR stream.

Residual: VGIR completeness still checks the legacy `vb.bin` only, not each
`vb_slots.txt` file. Removing `vb2.bin` produced `valid=true`, `vb2.bytes=0`, and
a `vb2` read edge. A truncated per-slot vertex file would likewise be accepted
because the `bytes` token in `vb_slots.txt` is not used for size validation. The
`3711105` size validation covers IB/RTV/depth/texture/CB but not per-slot VB
files. This is a **Medium** remaining VGIR finding; it does not affect the depth
replay loader, which has its own vertex coverage checks.

### 10.8 L1/L2/L5/L7/L8

- **L1:** `TASKS.md:102` and `PROJECT_STATE.md:138` now say "IA vertex slots
  0-15". `BENCHMARKS.md:1683` still says "every IA vertex-stream slot"; the code
  captures slots 0-15 of 32. Remaining documentation wording (Low).
- **L2:** `SafeCaptureFile` rejects `..`, `:`, `/` and `\` for `vb_slots.txt` and
  `constant_buffers.txt` in both the replay loader and VGIR; the `../vb0.bin`
  mutation was rejected. No read-size cap is applied to an allowed file, so a
  huge `vb0.bin` is still a local-input OOM risk (Low).
- **L5:** `--gpus` help now states that draw replay accepts one index into the
  usable Vulkan GPU list (`src/cli/main.cpp:139`). The replay selection behavior
  matches that wording.
- **L7:** The replay note explicitly says the depth attachment is not read back
  and that the no-write claim comes from the pipeline state and the captured
  depth before/after checksums (`shader_probe.cpp:5504-5512`). This resolves the
  previous misleading claim.
- **L8:** VGIR now emits blend factors/ops (above) and `src/translate/vgir.cpp`
  parses them. `docs/VGIR_MVP.md` still lists only `vb0` in the resource summary
  and retains "explicit per-resource presence flags" as a next step; that is
  stale for the multi-stream emission and is a **Low** docs finding. Stencil and
  scissor state remain unrepresented (known limitation).

### 10.9 Cross-vendor discrepancy

The current build and current `depth3` capture reproduce the claimed RTX 5060
and RTX 3050 exactness:

| GPU | Result |
|---|---|
| NVIDIA RTX 5060 | `game-depth-background-replayed`, `0xf2c6d30f04050f96`, 0/2,073,600 |
| NVIDIA RTX 3050 | `game-depth-background-replayed`, `0xf2c6d30f04050f96`, 0/2,073,600 |
| AMD Radeon(TM) Graphics | `failed`, `0x868bb2aba56c0083`, **5,731/max 1** |

The AMD figure does **not** reproduce the claimed 59 px/max 1. The archived
`docs/benchmarks/2026-12-08-depth-background-gpu2.json` also records 5,731/max 1.
The 59 figure appears to be from the older `depth2` capture. The docs
(`BENCHMARKS.md`, `PROJECT_STATE.md`, `COMPATIBILITY.md`,
`docs/GOAL_STATUS.md`, `CHANGELOG.md`, `TASKS.md` T-112/T-113) still say 59 and
must be corrected. T-113 remains open; this is not cross-vendor exactness.

### 10.10 Remaining findings

1. **Medium — stale documentation/evidence text.** `BENCHMARKS.md` still cites
   the `a487a1a` build for the depth section, says "every IA vertex-stream slot",
   records the AMD difference as 59, and lists only `vb0` in the VGIR summary.
   `TASKS.md` T-112/T-113, `PROJECT_STATE.md`, `COMPATIBILITY.md`,
   `docs/GOAL_STATUS.md` and `CHANGELOG.md` still say AMD 59. `TASKS.md` T-112
   still says the review is "conditionally accepted; follow-up verification
   pending" and `docs/VGIR_MVP.md` still lists only `vb0`. The archived JSONs are
   current (`3711105`, depth3, 5,731) and should be the source of truth.
2. **Medium — VGIR per-slot VB presence/size validation is incomplete.** Missing
   `vb2.bin` yields `valid=true`/0 bytes; truncated per-slot VBs are not sized.
   Use the `bytes` token in `vb_slots.txt` or compute the expected coverage and
   require each file. Add a missing/truncated `vb1`/`vb2` test.
3. **Medium/Low — no automated GPU depth/validation test.** The 77 unit tests
   pass, but the depth replay/pipeline and `validation_error_count` are exercised
   manually. A regression of H1 would be caught only by the log/JSON review.
   Track an automated guard or a bench gate.
4. **Low — slot distinctness.** The depth loader requires three bindings with
   slots ≤2 but does not require the set to be exactly {0,1,2}; a malformed
   capture with a duplicate slot can pass until pipeline validation.
5. **Low — VGIR does not consume `depth_read_only`.** A read-only DSV with a raw
   depth-write state would be represented as a depth write in VGIR although the
   replay coerces it off.
6. **Low — validation counter scope.** `g_validation_error_count` is a global
   atomic and is not reset per instance; multiple replays in one process would
   accumulate, and early-return paths may report 0. The current one-replay bench
   process reports 0 correctly.
7. **Low — forced-depth-fail evidence is manually derived.** `depth3-fail` is a
   modified capture; there is no CLI/script for the control.
8. **Low — `SafeCaptureFile` has no maximum read size.** Path traversal is fixed;
   a local capture can still request a very large allowed file.
9. **Cross-vendor T-113.** AMD is 5,731/max 1, not 59; exact cross-vendor is not
   claimed. Stencil and depth-write replay remain untested.

### 10.11 Final verdict

**Accepted as experimental for the reviewed one-draw T-112 depth scope.** H1,
H2, M1-M5, M7 and the M8 core emission are verified; the replay is exact at
`0xf2c6d30f04050f96` on RTX 5060 and RTX 3050 with `validation_error_count=0`,
the magenta and forced-depth controls behave as documented, and the sprite path
still matches exactly. No Critical or High findings remain.

T-112 can be closed as **accepted experimental** for this one-draw depth scope.
The documentation refresh (especially the AMD 59 -> 5,731 correction and the
BENCHMARKS build/VGIR text), the VGIR per-slot VB validation, and the automated
depth/validation regression test should be tracked as follow-ups. If the
project's definition of done requires the docs to be current before closure,
refresh them first; the implementation itself is not blocked. This is not a
general depth translation, not cross-vendor exactness, and not a claim that
`Goal.md` is complete. `Goal.md` remains incomplete.

## Post-review correction (T-116 follow-up)

The T-116 review found that the H1 "depth aspect only" fix was still wrong: the
interleaved D32_FLOAT_S8X24 capture was copied with `bufferRowLength =
width*2`, so the stencil/padding word was consumed as the next depth sample.
The captured depth plane was uniformly 0.0, so the original exact match did not
exercise the depth plane; setting the stencil bytes changed 328 pixels in a
temporary copy. The T-116 follow-up repacks the depth plane to a tight 4-byte
buffer before upload. With that fix, a stencil/padding-byte perturbation stays
exact, a depth-plane-1.0 perturbation changes 9,901 pixels/max 2 (the old 4,911
result came from the buggy interleaved copy), and the gate pass/fail evidence
is refreshed in build `a74001a40ffa` (see `BENCHMARKS.md` and the archived
`2026-12-08-depth-*` reports). T-112 remains accepted only as a one-draw
experimental replay; varied nonzero game depth and non-trivial stencil state
remain unexercised.
