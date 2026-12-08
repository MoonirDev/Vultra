# Independent review — T-111: Aperture MSAA/BC1 replay and single-draw VGIR

Reviewer: Agent 10 (Security / Compatibility / Review)
Date: 2026-12-08
Review base: `fef652f`, `953a02e`, `517f625` (with `a2ac230` as context)
Verdict: **Conditionally accepted as experimental** for the reviewed scope.

This review covers the resolved 4x MSAA POSITION/COLOR replay, the visible
Aperture Desk Job BC1/sRGB sprite replay, the mip-chain capture added by
`953a02e`, and the single-draw VGIR MVP. It does not approve the whole of
`Goal.md`, general D3D11 translation, cross-vendor exactness, the later
depth-tested replay, or the live/shared replacement paths.

## 1. Repository provenance and scope changes

The working tree advanced while this review was running. The review base is
`517f625`; the current `HEAD` at the time of writing is `195e0b4`, with
`28baa90`/`165be0a` (depth-stencil capture and depth-tested replay, T-112),
`a487a1a` (replay GPU selection and cross-vendor runs, T-113) and `195e0b4`
(refreshed replay evidence and archived cross-vendor reports) landed after the
requested commits.

- The requested three commits and their parents are the review subject. Line
  references below are relative to `517f625` unless explicitly marked current.
- T-112 (depth-tested replay) is **not approved by this review**. I ran the
  archived depth replay once as a smoke check (exact `0x1411f27d726abbb9`,
  validation enabled at the current build), but did not review its loader,
  barrier, depth upload or controls. It needs its own independent review.
- T-113 (GPU selection / cross-vendor) is **not approved by this review**.
  The reviewed evidence is RTX 5060 only. The current tree records an AMD iGPU
  difference for the sprite (2,568 pixels, max delta 4) and the depth path
  (59 pixels, max delta 1); that is a known limitation, not a cross-vendor
  acceptance.
- The archived JSON files under `docs/benchmarks/` were refreshed in `195e0b4`
  with the cross-vendor runs. The values cited below are the committed
  `517f625` archive and reviewer reruns; the newer `*-gpu0/1/2.json` reports are
  noted only as the T-113 limitation and are not treated as reviewed evidence
  here.

## 2. What was verified

Build: current Release binaries on the RTX 5060 (NVIDIA 621.47, Vulkan
1.4.357), with the Vulkan validation layer enabled for the replay reruns.
`vultra_tests.exe` passed **73/73** at the review base (before T-112 landed)
and **74/74** at the current tree (source at `a487a1a`; `195e0b4` only refreshed
evidence).

Reruns of the archived captures reproduced the committed results:

| Check | Result |
|---|---|
| Aperture sprite draw 10, `--translation-draw-replay --validation` | `game-aperture-sprite-replayed`; reference = rendered `0x3f6f41105ca8d063`; 0/921,600 mismatches; `rtv_changed=true` |
| Sprite magenta-PS control | `control-detected`; `0x1c29c60d1c2fa325`; 921,600 mismatches, max delta 255 |
| Sprite top-mip-only capture | `failed` as expected; `0xc4f4d6976b27e260`; 6,430 mismatches, max delta 102 |
| Sprite missing `texture_chain.bin` | `unsupported-capture`; rejected, no top-mip fallback |
| Aperture POSITION/COLOR draw 0 | `game-color-draw-replayed`; `0xd395e456e4e72325`; 0/921,600; `rtv_changed=false` |
| 20MTD Unity replay regression | `game-draw-replayed`; `0xd3bee66eb0f86325`; 0 mismatches |
| Draw-10 VGIR | `valid=true`; `srv0` 1,398,096 bytes / 9 mips; `rtv0` samples 4, resolved, before `0x0646b40537860ba4`, after `0x3f6f41105ca8d063`, changed true |

Additional reviewer checks (synthetic captures under
`%TEMP%\opencode\review-*`):

- A POSITION/COLOR capture with foreign VS/PS hashes (`0x111...`, `0x222...`)
  is accepted by the color path and rendered with the hard-coded Aperture
  shaders; it reports `failed`/`pipeline_created=true`, not
  `unsupported-shaders`.
- A VGIR directory containing only `manifest.txt` reports `valid=true`,
  `error=""`, `vb0.bytes=65536`, and zero-byte `ib0`/`srv0`/`rtv0`; its only
  note is that the RTV checksums are unavailable.
- A VGIR capture with a 2,560x2,160 (22 MB) RTV reports empty before/after
  checksums and `changed=false`, with the note claiming `rtv_before.bin` or
  `rtv_after.bin` is missing even though both files exist.
- A VGIR capture without `rtv_samples` or `rtv_probe.txt` reports `samples=0`.

The mip chain was also checked arithmetically and against the file: the BC1
9-mip chain for 2048x1024 is 1,398,096 bytes, the first 1,048,576 bytes of
`texture_chain.bin` equal `texture.bin`, and the captured before/after RTVs
differ by 11,144 bytes (4,341 pixels).

## 3. Findings

### High

#### H1 — The sprite replay admits only D3D11 WRAP but creates a CLAMP sampler

`LoadCapturedApertureSpriteDraw` rejects any capture whose
`address_u`/`address_v`/`address_w` is not `1` (`src/translate/shader_probe.cpp:1321-1325`
at `517f625`). In D3D11, `D3D11_TEXTURE_ADDRESS_WRAP` is `1` and
`D3D11_TEXTURE_ADDRESS_CLAMP` is `3`; the captured draw-10 manifest records
`address_u=1 address_v=1 address_w=1`.

`RunCapturedApertureSpriteReplay` then creates the sampler with
`VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE` for U, V and W
(`src/translate/shader_probe.cpp:3884-3886`). The code base already has the
correct mapping in `ToVkAddress` (`src/translate/shader_probe.cpp:844-852`):
`1 -> VK_SAMPLER_ADDRESS_MODE_REPEAT`, `3 -> CLAMP_TO_EDGE`.

Impact: the accepted state and the replayed state disagree. Draw 10 happens to
match exactly because the specific texture/UV layout does not make the edge
difference observable; the replay is therefore not evidence that edge sampling
is correct. Any sprite with visible edge texels can differ, and a legitimate
clamp-address capture is rejected outright.

Required action: build U/V/W from the captured address modes (or require all
three to be equal and map them), and add a control capture or synthetic test
that makes edge sampling observable. Unit-test the D3D11->Vulkan mapping.

#### H2 — New replay barriers omit queue-family ownership fields and the attachment-load access

Both new replay paths use a zero-initialized `VkImageMemoryBarrier`
(`src/translate/shader_probe.cpp:3576-3599` for the color path and
`4124-4147` for the sprite path) and never set `srcQueueFamilyIndex` or
`dstQueueFamilyIndex`. The older Unity replay explicitly sets both to
`VK_QUEUE_FAMILY_IGNORED` (`src/translate/shader_probe.cpp:2169-2170`), so this
is a regression in the new paths. On a device whose graphics queue family is
not index 0, the zero values describe an ownership transfer involving family 0
rather than a same-queue barrier.

The same paths transition the freshly uploaded color image to
`VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL` with
`dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT` only
(`3593-3599` / `4141-4147`), and their render-pass external dependency uses
the same write-only mask (`3441-3446` / `3988-3993`). The render pass uses
`VK_ATTACHMENT_LOAD_OP_LOAD`, whose attachment load is a
`VK_ACCESS_COLOR_ATTACHMENT_READ_BIT` access. The load is therefore not
included in the destination access mask and can read stale attachment data on
a driver that depends on the declared access. Validation on the RTX 5060 did
not report a VUID, so this is latent on the tested machine, but it is an API
correctness defect in both new paths.

Required action: set both queue-family indices to `VK_QUEUE_FAMILY_IGNORED`
for all barriers on these images, include `COLOR_ATTACHMENT_READ_BIT` in the
destination masks for the load, and validate on a non-family-0 device (or at
minimum add a static review check/test).

### Medium

#### M1 — The color replay does not verify the captured shader pair

`IsColorDrawCapture` selects any `DrawIndexed` with `texture_ok=0`,
`input_elements=2` and POSITION/COLOR semantics
(`src/translate/shader_probe.cpp:3064-3098`). `RunCapturedColorDrawReplay`
then unconditionally uses `game_color_vert`/`game_color_frag`
(`3360-3366`) and records the captured hashes only as report fields. It never
compares them with the Aperture pair `0xc20a3a62817c1aa5` /
`0x6da054399edfdc49`, unlike the sprite path, which gates on its pair at
`3717-3722`.

A foreign capture that passes the shape checks is replayed with the wrong
shaders. The reviewer synthetic capture above shows the path running with
`0x111...`/`0x222...` and returning `failed`, not `unsupported-shaders`; a
coincidentally equivalent foreign pass-through shader would produce a false
`game-color-draw-replayed` success.

Required action: gate on the expected pair and return a distinct
`unsupported-shaders` outcome; add a unit test with foreign hashes. Until
then, T-094's POSITION/COLOR path is specific to this one captured pair, not a
general POSITION/COLOR replay.

#### M2 — Color/sprite capture fields are not fully parsed or validated

The color loader parses only draw index/count/start, stride, RTV format/size,
samples, cull, blend, depth and write mask (`src/translate/shader_probe.cpp:1158-1206`).
It does not parse `topology`, `fill`, `ib_format`, `vb_offset` or `ib_offset`.
The replay hard-codes triangle-list input assembly (`3514`), `UINT16` indices
(`3608`) and vertex-buffer offset 0 (`3606-3607`).

The sprite loader parses topology/fill but still ignores `ib_format`,
`vb_offset` and `ib_offset`; it binds `UINT16` at offset 0
(`4188-4200`) and only checks `offset + 4 <= stride` for the input layout
(`1384`), not the actual attribute sizes (`R32G32B32` / `RGBA8` / `R32G32`).

Impact: a capture with 32-bit indices, nonzero buffer offsets, a line/point
topology or wireframe fill would be silently mis-replayed rather than
rejected. The 2-byte index bounds check in the loader is also wrong for a
32-bit index buffer. The current captures use `ib_format=57`, topology 4,
fill 3 and zero offsets, so the archived evidence is valid, but the loader is
not a faithful capture validator.

Required action: parse and either use or reject these fields (`ib_format==57`,
offsets used in the bind, topology triangle-list, fill solid); add malformed
capture tests for each.

#### M3 — `rtv_ok`, attribute bounds and sample metadata are not validated

Neither `LoadCapturedColorDraw` nor `LoadCapturedApertureSpriteDraw` requires
the manifest's `rtv_ok=1`. If a capture directory is reused and the RTV
capture failed, stale `rtv_before.bin`/`rtv_after.bin` files can be consumed.
Attribute offsets are not checked against the format size; the sprite path
only checks `offset + 4` (`1384`), and `offset` is an unchecked `uint32_t`, so
`offset + 4` can overflow and request a far vertex fetch. The color path does
not check attribute offsets at all.

Required action: require `rtv_ok`, validate each attribute's byte size and
offset within the stride, use 64-bit arithmetic, and add malformed-capture
tests. This is local-input hardening, not remote attack surface, but the
replay harness should fail closed.

#### M4 — Texture capture records the resource mip count, not the SRV mip range

`CaptureTexture` uses `desc.MipLevels` from the resource, captures every
resource mip, and stores `state->texture_mips = desc.MipLevels`
(`src/translate/device_wrapper.hpp:460-551` at `517f625`). It never reads
`srv_desc.Texture2D.MostDetailedMip` or `srv_desc.Texture2D.MipLevels`. The
sprite replay creates a view covering all captured mips and sets
`maxLod = texture_mips - 1`.

For draw 10 the full-chain assumption is validated indirectly: the top-mip
control changes 6,430 pixels, so the replay samples beyond mip 0, and the
normal match implies the D3D SRV exposed the sampled mips. For a future
capture whose SRV is a subresource range (streaming/atlas textures), the
manifest would claim the full resource chain and the replay would expose mips
the game did not bind.

Required action: record `MostDetailedMip` and `MipLevels` in the manifest,
construct the view/sampler accordingly, or reject captures whose SRV does not
cover the full chain. Add a parse/unit test.

#### M5 — VGIR reports `valid=true` for missing capture binaries

`BuildVgirFromCapture` sets `graph.valid = true` after the manifest/RTV checks
(`src/translate/vgir.cpp:351` at `517f625`). Resource sizes come from
`FileSize`, with `vb0` falling back to the manifest's `vb_bytes`
(`283-293`); missing `ib.bin`, `texture_chain.bin` and RTV files become
zero-byte resources. There is no `present`/`missing` flag.

The reviewer manifest-only directory produced `valid=true`, `error=""`,
`vb0.bytes=65536`, and zero-byte `ib0`/`srv0`/`rtv0`; the only note was that
the RTV checksums were unavailable. A consumer can therefore treat an
incomplete capture as a valid graph and trust a buffer size that does not
exist. The missing-`texture_chain.bin` control also produces a misleading
`srv0`: VGIR falls back to `texture.bin` (1,048,576 bytes) while keeping
`mips=9` from the manifest.

Required action: validate required binaries and their sizes, and either set
`valid=false` for an incomplete capture or add explicit per-resource
presence fields and a top-level error. When the chain is missing, do not
combine the top-mip byte count with the manifest mip count. Add tests for
missing VB/IB/SRV/RTV.

#### M6 — VGIR checksums are capped at 16 MB and misdiagnose large captures

`ChecksumFile` calls `ReadText`, which rejects files larger than 16 MB
(`src/translate/vgir.cpp:24-34, 76-81`). A 4K RGBA8 RTV is 33 MB. The
reviewer 22 MB test produced empty `before_checksum`/`after_checksum`,
`changed=false`, and the note "rtv_before.bin or rtv_after.bin is missing",
even though both files exist. `FileSize` still reports the true size, so the
JSON is internally inconsistent.

Required action: hash binary files in chunks (or raise the limit for
checksums), distinguish "missing" from "too large", and add a large-file test.
A 4K capture is a normal target for this project, not an edge case.

#### M7 — VGIR state does not represent the blend equation or stencil/scissor state

`VgirPass` records `blend` as a boolean plus depth/cull/write-mask fields
(`src/include/vultra/translate/vgir.hpp:43-66`; JSON at
`src/translate/vgir.cpp:424-433`). It does not record
`src_blend`/`dest_blend`, blend ops, alpha factors, constant blend factors,
stencil state or scissor. The manifest contains those fields.

This matters for the new paths: the sprite uses `SRC_ALPHA/INV_SRC_ALPHA` and
the depth background uses `ONE/INV_SRC_ALPHA`; the VGIR cannot distinguish
them. The docs describe "blend/depth/cull/write-mask state", which overstates
the fidelity of the graph.

Required action: add the blend factors/ops and stencil/scissor state to the
schema, or explicitly document that `blend` is only an enable flag and that
the equation is not represented. A render graph that cannot reproduce the
blend equation is not schedulable.

#### M8 — The POSITION/COLOR draw-0 match is an all-zero no-op and does not validate shader semantics

The draw-0 capture has `rtv_before` and `rtv_after` both entirely zero
(`beforeNZ=0`, `afterNZ=0`, `rtv_changed=false`; the reviewer measured the
files directly). The captured vertex color is `(0,0,0,0)` and blending is
disabled, so the draw writes zero. The exact match is a valid check of the
resolved-MSAA upload/render/readback mechanics and of the negative-control
harness, but a shader that writes zero for any input, or a bug that skips the
draw, would also match. It does not independently validate the captured
VS/PS translation. The magenta control proves that the pixel stage can change
the output, not that the translated color/position semantics are correct.

The docs disclose the transparent/zero quad in places, but TASKS T-094 and
BENCHMARKS describe the path as a hand-translated, exact replay. The review
recommends keeping T-094 **partial** and not citing draw 0 as shader-semantics
evidence. Also, "transparent fullscreen quad" is imprecise: blending is
disabled (`blend=0`), so this is an all-zero write, not an alpha-blended
transparent draw.

Required action: add a second POSITION/COLOR capture with nonzero output (or a
D3D reference with perturbed vertex color/position) before treating the path
as translated-shader evidence; correct the wording in TASKS/BENCHMARKS.

#### M9 — Repository docs still contradict the new evidence

At the review base and still at the current tree:

- `PROJECT_STATE.md:71` reports `70/70` unit tests; the review base ran 73/73
  and the current tree runs 74/74 (`PROJECT_STATE.md:171` itself says 74).
- `HANDOFF.md:16` says "70 unit tests passing".
- `PROJECT_STATE.md:310-314` says the replay supports "one SRV texture with
  mip 0" and that "Depth-enabled draws, MSAA, BC textures and mip chains ...
  are not covered". T-110/T-112 now cover a resolved MSAA/BC1 mip chain and a
  depth-tested replay.
- `KNOWN_ISSUES.md:395-399` (K-048) repeats the old "Depth-enabled draws,
  MSAA, BC textures/mips ... out of scope" limitation for the replay path.
- `docs/GOAL_STATUS.md:15` says VGIR is "not implemented", while line 17
  correctly says "VGIR MVP only".

Impact: the repository is the authoritative project state (AGENTS.md), and
these statements mislead the next agent and contradict the archived evidence.

Required action: update the test counts and scope statements, and phrase
limitations per replay path (Unity 20MTD vs Aperture resolved-MSAA/BC1 sprite
vs depth background) rather than as global replay limits.

#### M10 — Cross-vendor exactness is not established

The reviewed evidence is RTX 5060 only. The prompt and the review base record
that the sprite is validated on the RTX 5060; the current tree's T-113 runs
report an AMD iGPU difference for the sprite (2,568 pixels, max delta 4) and
the depth path (59 pixels, max delta 1), with an exact RTX 3050 sprite run.
The current docs record this honestly, but the reviewed path was never shown
to be cross-vendor exact. The per-GPU `*-gpu1.json`/`*-gpu2.json` reports were
also produced with `--validation` off (`validation_enabled=false`), so even
the later cross-vendor comparison is not validation-layer-clean.

Impact: the sprite path is an NVIDIA-validated one-draw experiment. The
differences may be filtering/sRGB/BC1 precision rather than a logic bug, but
they are not diagnosed. Do not describe the path as cross-vendor or
general-purpose.

Required action: keep the cross-vendor caveat on T-110; diagnose the AMD
difference under T-113 (or document it as expected precision) before making
any cross-vendor claim. This review does not accept T-113.

### Low

- **L1 — Aspect arithmetic is unexercised.** The captured PS CB0 is
  `c0=(0,0,1280,720)`, `c1=(16,9,0,0)`, so `aspect = 1.0` and the
  `aspect > 1.0` branch in `shaders/aperture_sprite.frag:19-23` is false. The
  normal exact match only exercises
  `texture(u_texture, v_texcoord) * v_color`. The CB-perturb control changes
  `c1.x` to 8 (aspect 2) and proves CB0 is read, but there is no D3D reference
  under the perturbed CB, so the formula itself is not verified. Add a second
  capture with a non-1 aspect or a D3D reference with the same perturbed CB.
- **L2 — Color control leaves `negative_control_detected=false`.** The color
  control sets `control_detected=true` but never sets
  `negative_control_detected` (`src/translate/shader_probe.cpp:3653` at
  `517f625`); the archived control JSON has `control_detected=true`,
  `negative_control_detected=false`. The sprite and Unity paths set both.
  Align the field semantics and add a test.
- **L3 — VGIR JSON defaults/naming.** `DxgiFormatName` has no BC formats, so
  the sprite VGIR reports `"format": "DXGI_FORMAT_72"` instead of
  `BC1_UNORM_SRGB` (`src/translate/vgir.cpp:83-95`). Texture resources default
  `mips=0` and `samples=0` (the draw-10 `rtv0` has `mips=0`; `srv0` has
  `samples=0`); `ib0` is always added even for a non-indexed `Draw`; and
  `samples=0` is emitted when neither `rtv_samples` nor `rtv_probe.txt` is
  present. Fix the schema/defaults or document the sentinel values.
- **L4 — `CreateImage2D` does not validate the requested mip count.**
  `src/vulkan/device.cpp:218-292` accepts `mip_levels` and only clamps 0 to 1;
  it does not check `mip_levels <= floor(log2(max(width,height))) + 1` or
  format support. A malformed manifest yields a generic `vkCreateImage`
  failure and a less useful diagnostic.
- **L5 — Sprite sampler LOD fields are ignored.** The loader requires filter
  21 but never parses `min_lod`/`max_lod`; the replay hard-codes 0 and
  `mips - 1` (`src/translate/shader_probe.cpp:3887-3888`). For this capture
  (min 0, max 15, 9 mips) that is equivalent; a finite range would be
  mis-replayed.
- **L6 — Zeroed-texture control semantics.** A zero BC1 block decodes to
  opaque black (index 0 in the 3-color mode), so the "zeroed texture chain"
  control blackens the whole fullscreen quad; the reported 11,607 mismatches
  are the reference's nonzero pixels, not the sprite area. The control still
  proves the texture is consumed, but the table should say that it is a
  whole-quad blackout, not a per-sprite-area change.
- **L7 — Deferred capture still advertises a mip chain it does not write.**
  The uninstalled `PrepareTextureReadback` path sets
  `texture_mips = desc.MipLevels` (`src/translate/device_wrapper.hpp:1234` at
  `517f625`) but only writes the top mip; if deferred capture is re-enabled,
  the manifest would claim a chain that does not exist. Fix or keep it clearly
  demoted.
- **L8 — Input parsing can truncate/overflow.** `ParseU32` uses `stoul` and
  casts to `uint32_t`; the sprite input-layout check uses `offset + 4` on an
  unchecked `uint32_t`. Harden with range checks and 64-bit arithmetic.
- **L9 — Color format reporting is narrow.** The color path maps every
  non-SRGB format to `R8G8B8A8_UNORM`
  (`src/translate/shader_probe.cpp:3312-3313` at `517f625`), even though the
  loader accepts BGRA8 via `ToVkFormat`; a BGRA capture would be mislabeled.
  The sprite path hard-codes `R8G8B8A8_UNORM_SRGB`, which is correct for its
  loader but should be derived from the manifest.

## 4. Resource cleanup and regression review

No resource leak or use-after-free was found in the new replay paths:

- Every early return after resource creation calls the local `cleanup()`
  lambda. The cleanup order destroys the pipeline, framebuffer, render pass,
  pipeline layout, descriptor pool, descriptor set layout and sampler before
  the images/buffers and shader modules.
- The descriptor pool owns the allocated set; the layout is destroyed after
  the pool, which is the safe order.
- The command buffer is freed and the fence destroyed on both the success and
  submit/wait-failure paths.
- `CreateImage2D` with multiple mips creates a view covering all levels, which
  is what the sprite sampler expects; image/view/memory failure paths destroy
  partially created objects (`src/vulkan/device.cpp:238-292`).
- The new `CreateImage2D` parameter has a default of 1, so existing callers
  are source-compatible. The 20MTD Unity replay still matches exactly with
  validation enabled, which is a useful regression check for the shared
  render path.

The keyed-mutex/shared live path was not exercised in this review; the changes
to `device_wrapper.hpp` in the reviewed commits are in the full-draw capture
path, not the shared-texture upload path, and `vultra_tests` passed. No
regression was found by inspection, but this is not a substitute for the
dedicated live-shared harness run.

## 5. Recommended tasks

| Suggested ID | Finding | Action |
|---|---|---|
| T-114 | H1 | Map the captured sprite address modes to Vulkan (wrap -> REPEAT, clamp -> CLAMP) and add an edge-visible control/test. |
| T-115 | H2 | Set `VK_QUEUE_FAMILY_IGNORED` on the new image barriers; add `COLOR_ATTACHMENT_READ` to the load synchronization; validate on a non-family-0 device. |
| T-116 | M1 | Gate the color replay on `0xc20a3a62817c1aa5`/`0x6da054399edfdc49`; add a foreign-hash rejection test. |
| T-117 | M2/M3 | Parse/validate `ib_format`, `vb_offset`, `ib_offset`, topology/fill and `rtv_ok`; validate attribute offsets/sizes; add malformed-capture tests. |
| T-118 | M4 | Record the SRV `MostDetailedMip`/`MipLevels` (and sampler LOD range) and build the matching view/sampler, or reject subrange SRVs. |
| T-119 | M5/M6/M7 | VGIR: require resource presence, chunked binary checksums, distinguish missing/oversized, add blend/stencil/scissor state; fix texture mip/sample defaults and BC format names. |
| T-120 | M9 | Correct test counts and stale replay/VGIR limitation statements in PROJECT_STATE, HANDOFF, KNOWN_ISSUES and GOAL_STATUS. |
| T-121 | M8/L1 | Add a nonzero POSITION/COLOR capture and a non-1-aspect sprite reference before claiming translated-shader or aspect-formula coverage. |
| T-113 | M10 | Keep the AMD iGPU difference as a tracked limitation; do not claim cross-vendor exactness. |
| separate | T-112 | Independent review of the depth-stencil capture/replay and depth upload/barrier path. |

## 6. Verdict

**Conditionally accepted as experimental for the reviewed commits**
(`fef652f`, `953a02e`, `517f625`):

- The visible BC1/sRGB sprite replay is reproducible and exact on the RTX
  5060 with validation enabled; the texture, mip chain and PS CB controls are
  meaningful. The sampler-state bug (H1) and the barrier omissions (H2) must
  be fixed before this path is treated as correct beyond this capture.
- The resolved-MSAA POSITION/COLOR draw-0 replay is a valid mechanics check
  but an all-zero no-op; it is not shader-semantics evidence. T-094 remains
  partial. The missing shader-hash gate (M1) and capture-field validation
  (M2/M3) must be fixed.
- The VGIR MVP is a useful experimental parser, not a frame graph or a
  schedulable dependency representation. M5/M6/M7 must be addressed before it
  is used for scheduling, barrier inference or cross-capture evidence.
- The exact evidence does not establish general D3D11 translation,
  cross-vendor correctness, per-sample MSAA rasterization, depth-test
  correctness (T-112), or a completed `Goal.md`.

**No Critical findings.** The exact match claims are supported by the archived
reports and reviewer reruns; the conditions above are about correctness beyond
the one captured draw and the specific tested GPU.

## 7. What this review does not establish

- General game compatibility or translation; one draw per path, one/two games.
- Per-sample 4x MSAA rasterization; the proxy resolves before capture and the
  replay is single-sample.
- The depth-tested background path (T-112) or the cross-vendor GPU selection
  (T-113); those landed after this review's scope was fixed.
- The live in-process/shared-texture replacement path; only the shared render
  helpers were checked by inspection and the existing tests.
- Any claim that `Goal.md` is complete.
