# Independent review — T-135 Aperture sprite blit (round 2)

Reviewer: Agent 10 (independent review)
Date: 2026-12-10
Scope: commit `4d24f50` (`Preserve OM UAVs and harden Aperture blit
verification`): `BlitColorTextureToRtv`, the Aperture poison/post-blit
verification path, the first KMT image barrier, the extended WARP test, and the
T-135 increment-3b evidence. The evidence assessed is the corrected set in
`docs/benchmarks/2026-12-10-aperture-sprite-verify/` after the docs-only
`a73c807`; the `4d24f50` tree itself still contains the previous `403bec4`
evidence (see L4). Accepted increments 1/2 are not re-reviewed.
Method: static review of the commit diff and current source/test/evidence,
Microsoft D3D11 API documentation for `OMSetRenderTargetsAndUnorderedAccessViews`
and the rasterizer state calls, the Vulkan layout rules, and the pinned logs.
No binaries were executed and no source, test or evidence file was modified.

## Verdict: accept with required fixes

No High finding. The commit fixes the two concrete blit-state defects from the
prior round (UAV loss from `NumUAVs=0`, unconditional viewport/scissor restore)
and the barrier layout is correct. The captured Aperture path is behaviourally
safe. One Medium finding remains: the blanket claim that
`D3D11_KEEP_UNORDERED_ACCESS_VIEWS` leaves UAV bindings untouched is false for
UAV slots below `NumRTVs`, and the zero-RTV restore cannot recover a slot-0 UAV.
The fix is either explicit UAV save/restore or a narrowed claim plus a test /
fail-closed check. The other findings are comment, test-coverage and evidence
precision issues; no observed regression on the tested title.

## Findings

### M1 — KEEP does not preserve every UAV binding; the zero-RTV restore loses a slot-0 UAV

`src/translate/device_wrapper.hpp:5893-5898` and `5929-5931`; claim repeated at
`docs/benchmarks/2026-12-10-aperture-sprite-verify/README.md:69-71`; test state at
`tests/vultra_tests.cpp:6493-6494` and restore check at `6523-6533`.

Microsoft's `OMSetRenderTargetsAndUnorderedAccessViews` documentation states
that with `NumUAVs == D3D11_KEEP_UNORDERED_ACCESS_VIEWS` the call binds only the
RTVs and DSV, ignores `UAVStartSlot`, and **unbinds all UAVs in slots <
NumRTVs**, all UAVs conflicting with the new RTVs, and all currently bound
`SOTargets`, CS UAVs and SRVs that conflict with the new RTVs. The parameter
documentation contrasts this with the non-KEEP path ("if this parameter is NULL
and NumUAVs is 0, no unordered-access views are bound"), which is why the old
`NumUAVs=0` calls dropped the slot-1 UAV.

Consequences:

- The first blit call uses `NumRTVs=1`, so it unbinds a UAV in slot 0. The
  restore call uses `saved_rtv_count=0` when the game had no RTVs, and KEEP with
  `NumRTVs=0` does not rebind slot 0. A valid pre-state of **0 RTVs + UAV slot
  0** is therefore lost. The test only covers **1 RTV + UAV slot 1**, which KEEP
  preserves.
- The captured Aperture path has at least one saved RTV bound (the captured
  target; slot 0 in the tested state), so the shipped title does not lose a
  valid UAV; this is a latent contract/claim gap, not an observed Aperture
  regression. The `D3D11.1` slots
  above 7 are safe: they are always >= `NumRTVs` (max 8), so KEEP preserves them.
- The comments "leaves UAV bindings untouched" and the README "UAV bindings ...
  are preserved" are too broad as written. KEEP preserves the valid UAV slots
  >= `NumRTVs`, not "all UAV bindings" in arbitrary context state.

Required: either save and restore the OM UAV bindings explicitly (at minimum
slot 0 when `saved_rtv_count == 0`, or all slots according to feature level), or
narrow the comment/README to "UAV slots >= NumRTVs are preserved" and document
or fail closed on the zero-RTV/slot-0 precondition. Add a **0 RTV + UAV slot 0**
WARP case if the helper is intended to preserve general OM state.

### L1 — stale "full pipeline state" source comment

`src/translate/device_wrapper.hpp:5742-5743` still says "the full pipeline state
is restored". The README has already been corrected to "the state it changes"
(`README.md:72-78`), and the actual save list is limited: RTV/DSV, shaders and
class instances, predication, IA layout/topology, blend, depth-stencil,
rasterizer, PS SRV0 and viewports/scissors. It does not save IA vertex/index
buffers, samplers, PS SRV slots above 0 or compute/SO state. Align the source
comment with the narrower wording; the current comment overclaims and the
README explicitly lists unsaved state.

### L2 — remaining README precision issues

`README.md:47` calls the post-blit destination a "fresh texture pre-cleared to
magenta". `post_texture` is allocated once at
`src/translate/device_wrapper.hpp:7311-7313`, reused as the poison resolve
target at `7432-7433`, then pre-cleared at `7478-7479` before the post resolve
at `7480-7481`. It is pre-cleared, not fresh, on the poison path; use
"pre-cleared verification texture" or "freshly cleared".

`README.md:77-78` says PS SRV slots above 0, samplers and IA buffers are "none
of those ... changed by the blit". The blit does not explicitly bind them, but
the D3D11 runtime unbinds currently bound SRVs/CS UAVs/SOTargets that conflict
with the new RTV set. Scope the statement to "not explicitly bound by the blit"
or mention the runtime conflict-unbinding case for views aliasing the target.

### L3 — test coverage gaps

`tests/vultra_tests.cpp:6306-6308` creates the WARP device with
`pFeatureLevels=nullptr`, so the test does not pin `D3D_FEATURE_LEVEL_11_0`; it
may run at FL11.1/12.1. `UAVStartSlot=1` with one RTV is legal on FL11.0
(`UAVStartSlot >= NumRTVs`, `UAVStartSlot + NumUAVs <= 8`, range 0..7), so the
call is valid either way, but the "D3D11.0 limit" path is not explicitly
exercised. The test covers only one RTV and UAV slot 1; it does not cover
0 RTV + UAV slot 0, UAV slots above 7, multiple RTVs, or the new
`RSSetViewports(0, nullptr)` / `RSSetScissorRects(0, nullptr)` restore path (it
sets two viewports/scissors). The predicate at `6504` is never ended; it is
sufficient to check state restoration but is not a realistic active predicate.
The poison/post pre-clear sequence is exercised only by the live run, not by a
unit test. These are coverage notes, not observed failures; the extended test is
nevertheless a genuine regression test for the pre-fix `NumUAVs=0` behaviour.

### L4 — evidence provenance and traceability

The `4d24f50` tree still contains the previous `403bec4` evidence: its
`README.md`/`verification.txt` claim a clean `403bec4` build and the old
"OM UAVs are left untouched by passing `NumUAVs=0`" statement, while
`shader-report-poison.json` at that commit also says `403bec4a53d4`. The
matching evidence is the docs-only follow-up `a73c807`, which records the
`2026-12-10T16:55:10Z 273459ebb2fd-dirty` binaries and corrects the claims. Cite
the corrected set, not the `4d24f50` tree.

The corrected provenance is internally consistent: `4d24f50`'s parent is
`273459ebb2fde89af963c8b5499159ca60141ab3`, so the embedded
`273459ebb2fd-dirty` names the previous commit plus a dirty tree (verified); the
binaries were linked at 16:55:10Z, the commit was created at 16:59Z, and the
runs are at 17:02/17:03Z with the working tree clean at `4d24f50`. The README
and `verification.txt` explicitly state that no clean-`4d24f50` build was
executed and that Smart App Control/Code Integrity event 3077 blocked it. That
is honest. Residual traceability gap: the same-source claim and the "only
difference is the embedded version string" statement are not independently
provable from the artifacts; `builder-tests.txt` carries no build id. A recorded
tree/diff check, or a softer "source-equivalent as built" wording, would close
this. The evidence is sufficient for an experimental, one-title increment once
the corrected set is cited.

### L5 — post pre-clear sentinel can alias a magenta sprite

`src/translate/device_wrapper.hpp:7478-7481` pre-clears `post_texture` with the
same magenta used by the poison clear, then compares the post resolve only with
the sprite checksum (`7498`). If the sprite itself were solid magenta, a failed
post resolve would leave the pre-clear magenta and still log
`aperture-sprite=replaced`. The evidence sprite is not magenta, so this is not
hit; a distinct sentinel, or an additional comparison against the pre-clear
checksum, would make the check unambiguous.

## Evidence assessment

The corrected evidence is credible and appropriately scoped:

- `poison-draw.txt` shows `poison=1 changed=1`, the pre-blit reference and
  sprite checksums both `56bf7d97,36a2a9e2,166ed019,983f19f9`, and the post
  checksum equal to the sprite. I independently recomputed the project's
  `GpuChecksum` for a 1280x720 solid-magenta image and obtained
  `58cb8c61,f8316c25,aa753065,1b69edd2`, exactly the evidence poison checksum.
  The poison clear therefore really changed the target, and the post match is
  causally meaningful.
- `wrong-sprite-draw.txt` is a proper A/B fail-closed control: the reference
  checksum is unchanged, the control sprite is `fd545fdc,...`, and the helper
  logs `discarded-mismatch` without touching the target.
- `builder-tests.txt` reports 149 tests, 0 failures, including
  `[ PASS ] aperture_sprite_blit_preserves_context_state`. The source has 149
  test registrations plus the `VULTRA_TEST` macro definition, so the count is
  consistent.
- Both helper logs show `validation_enabled=1 messenger=1 validation_errors=0`
  and no `[ERROR]`/VUID lines. This is core validation; the barrier change is
  justified by the Vulkan rules, not only by the absence of messages.
- The stated limits are honest: one title/draw/adapter, no AMD/Intel/WARP game
  coverage, non-poison post-check is consistency rather than causality, and the
  per-replacement readback is not a production hot path.

## Verified correct

- `src/translate/shader_probe.cpp:14217`: `oldLayout = VK_IMAGE_LAYOUT_UNDEFINED`
  is correct. The KMT image is newly created with `initialLayout =
  VK_IMAGE_LAYOUT_UNDEFINED` and `usage = TRANSFER_DST`, is fully overwritten by
  `vkCmdCopyBufferToImage` over the whole 1280x720 extent, and has no prior
  Vulkan use. `TOP_OF_PIPE -> TRANSFER` with `srcAccessMask = 0` is safe for a
  discarded layout; the following `TRANSFER -> GENERAL` barrier and fence wait
  are unchanged. No sync hazard found.
- `RSSetViewports(0, nullptr)` and `RSSetScissorRects(0, nullptr)` are legal
  (0..16, "no viewports/scissors bound"); the unconditional restore fixes the
  prior leak of the blit's one viewport/scissor. The restore with
  `saved_rtv_count == 0`, `nullptr` RTVs and a saved DSV is valid depth-only
  state.
- The blit saves/restores the state it explicitly binds: all RTVs, DSV,
  VS/PS/GS/HS/DS shaders and class instances, predication, IA input
  layout/topology, blend state/factor/sample mask, depth-stencil state/reference,
  rasterizer, PS SRV0, and all viewports/scissors. (The unsaved-state caveats
  are L1/L2, not missing restore of bound state.) Saved COM objects and the new
  `post_rtv`/`post_texture`/`reference_texture` are released once; the
  `release_textures` lambda nulls each pointer and every post-creation error
  path returns immediately after it, so no leak or double release was found.
- Poison path: a no-op clear produces `poison_changed=0` (the checksum equals
  the pre-blit reference/sprite) and discards before the blit. Device removal is
  checked after the draw, after the poison resolve and after the post resolve.
  `replaced` is logged only on checksum equality. The wrong-sprite path discards
  before touching the target.
- WARP legality and regression value: `UAVStartSlot=1` with one RTV is legal on
  FL11.0; with the pre-fix `NumUAVs=0` calls the slot-1 UAV would not be bound,
  so the extended test is a meaningful regression test. The builder log shows it
  passing.

## Required fixes

1. **M1**: Make the UAV-state claim true or narrow it. Save/restore slot-0 OM
   UAVs for the `saved_rtv_count == 0` case (or all UAV slots per feature level),
   or state the `UAV slots >= NumRTVs` precondition and fail closed / test it.
   Update the source comment and README wording accordingly.
2. **L1**: Replace the stale "full pipeline state" comment with the actual
   saved-state scope.
3. **L2**: Correct "fresh texture" and scope the "none of those are changed"
   sentence for runtime conflict-unbinding.
4. **L4**: Cite the corrected evidence set (`a73c807`/HEAD), not the `4d24f50`
   tree; optionally add a build id to `builder-tests.txt` and a recorded
   tree/diff check for the same-source claim.
5. Recommended (L3/L5): add WARP cases for `saved_rtv_count == 0` + UAV slot 0,
   zero viewports/scissors, multiple RTVs and (if intended) UAV slots above 7;
   use a distinct post pre-clear sentinel.

## Review limits

Static review only. No binary was executed: the clean `4d24f50` build was
blocked by Smart App Control, and the existing evidence was not re-run. The
`4d24f50` tree's stale evidence is called out in L4; the behaviour/correctness
conclusions above are based on the diff, the source at HEAD (which is
source-identical for these files), the Microsoft D3D11 documentation and the
pinned logs.

## Implementer response (round 2)

The implementer accepts the verdict and addressed the required fixes in source
and tests. The initial response was source/compile/unit-test evidence only. A
subsequent live run of the no-rebind path (build
`2026-12-10T18:08:07Z 23acff5e58cc-dirty`, source committed as `4743784`) is
recorded in `docs/benchmarks/2026-12-10-aperture-sprite-norebind/`; the game
was re-run after this response, so the "not re-run" wording above no longer
applies to the current source. Smart App Control still blocks some freshly
linked binaries, and the helper was staged next to the game for the runs.

| Finding | Response |
|---|---|
| M1 | **Fixed structurally.** `BlitColorTextureToRtv` no longer calls `OMSetRenderTargetsAndUnorderedAccessViews`. It reads the bound RTVs with `OMGetRenderTargets`, requires the requested target to be the sole bound RTV, and fails closed with `aperture blit requires the target to be the sole bound render target` otherwise. The blit draws with the existing OM state and disables depth with a temporary depth-stencil state, so all OM UAV bindings, including a slot-0 UAV in a 0-RTV state, are left untouched. New WARP test `aperture_sprite_blit_requires_sole_bound_target` covers 0 RTV + UAV slot 0 and verifies the UAV remains bound and the RTV stays null. |
| L1 | **Fixed.** The source comment now describes the limited state the blit explicitly binds and states that the OM target/DSV/UAV bindings are not changed. |
| L2 | **Fixed.** The evidence README says "pre-cleared verification texture (reused, not freshly allocated)" and scopes the unsaved views to "not explicitly bound by the blit", with the runtime conflict-unbinding caveat. |
| L3 | **Partially fixed.** The WARP device is pinned to `D3D_FEATURE_LEVEL_11_0`; the 0-RTV + UAV-slot-0 fail-closed case and the zero-viewport/scissor restore are covered. Multiple RTVs, UAV slots above 7 and an issued predicate remain uncovered. The poison/post pre-clear sequence is still live-only. |
| L4 | **Accepted.** The corrected evidence set is `a73c807`/HEAD, as cited in the README, `verification.txt` and `run-summary.json`. The same-source claim remains explicitly unprovable beyond the recorded timing/dirty-id facts; no stronger claim is made. |
| L5 | **Fixed.** The verification sentinel is selected from eight solid colors and must have a CPU checksum different from the sprite checksum. `post_match` also requires `post_checksum != verify_checksum`; the helper logs `discarded-verify-sentinel-ambiguous` if every candidate collides. |

Test status after the fixes: 151 tests, 0 failures, including both Aperture
WARP tests. An earlier run of the same suite failed only
`cli_rejects_out_of_range_scheduler_gpu`, whose child `vultra_bench.exe` was
blocked by Smart App Control (Code Integrity event 3077); the final rerun
passed.

Post-response live verification: the no-rebind source was executed against the
game (build `2026-12-10T18:08:07Z 23acff5e58cc-dirty`, source `4743784`).
Normal and poison runs both `replaced` with `post-blit-match=1`; the poison
clear changed the target (`58cb8c61,f8316c25,aa753065,1b69edd2`) and the post
resolve returned `56bf7d97,36a2a9e2,166ed019,983f19f9`; the forced wrong-sprite
run logged `match=0`/`discarded-mismatch`; all helper logs report 0 validation
errors. The sprite draw reports one non-null RTV (`rtv=1`); the successful
`replaced` outcome confirms the slot-0 sole-RTV check passed, and the blit adds
no draw ordinal. No live UAV-bound case was exercised.
Evidence: `docs/benchmarks/2026-12-10-aperture-sprite-norebind/`.

A follow-up independent review should confirm the no-rebind contract, the
sentinel change and this live evidence before increment 3 is accepted.
