# Independent review — T-135 Aperture sprite blit (round 3)

Reviewer: Agent 10 (independent review)
Date: 2026-12-10
Scope: commit `4743784` (`Remove Aperture OM rebinding and disambiguate blit
sentinel`), the documentation commit `a774441`, and the live-evidence commit
`de1be62` (`Record live Aperture no-rebind sprite verification`). The source
review covers `BlitColorTextureToRtv`, `PreparePostDrawReplacement`,
`PostDrawReplacement::Release`, the Aperture post-blit verification sentinel,
`ComputeSolidColorGpuChecksum`, and the two new WARP tests. The evidence review
covers `docs/benchmarks/2026-12-10-aperture-sprite-norebind/` and the updated
status claims. Accepted increments 1/2 and the helper-side KMT import/barrier
work are not re-reviewed except where the new blit contract depends on them.

Method: static review of `git show 4743784`, `git show a774441`,
`git show de1be62`, and the current source/tests/docs; targeted execution of
the existing `build\bin\vultra_tests.exe` (SHA-256
`96F39EDADD63FF9706CB180760AC8B9BC52E963B0F77A7AD7B9532EE3852343B`, the hash
recorded in `run-summary.json:27` and `verification.txt:67`) with result
`151 test(s), 0 failure(s)`; recomputation of the nine SHA-256 values in
`verification.txt:55-64`; independent computation of the 1280x720 solid-magenta
`GpuChecksum`; and a build/commit timestamp consistency check. No source, test
or tracked documentation file was modified; this review file is the only new
file.

## Verdict: accept

No High or Medium finding remains. The round-2 M1 is resolved structurally: the
blit no longer calls any `OMSetRenderTargets*` API, requires its target to be
the sole bound RTV at slot 0, and fails closed otherwise. The live evidence
added in `de1be62` is internally consistent and correctly scoped. The remaining
findings are Low: a false API claim in the new source comments, an imprecise
`rtv=1` inference in the documentation, residual test-coverage gaps, and the
absence of a committed raw test log. None of these changes the runtime contract
or invalidates the live evidence.

## Findings

### L1 (new, Low) — the source comments say D3D11 cannot query OM UAV bindings, but it can

`src/translate/device_wrapper.hpp:5742-5744` says:

> D3D11 cannot query OM UAV bindings, and any `OMSetRenderTargets*` call
> implicitly unbinds UAV slots below the new RTV count.

and `src/translate/device_wrapper.hpp:5758-5761` says:

> D3D11 has no getter to capture and restore those UAVs.

Both statements are factually wrong. `ID3D11DeviceContext::OMGetRenderTargetsAndUnorderedAccessViews`
exists and is used by the new test itself:
`tests/vultra_tests.cpp:6545-6546` queries UAV slot 1 after the blit, and
`tests/vultra_tests.cpp:6763-6764` queries UAV slot 0 in the fail-closed case.
The API can query a UAV range; the proxy chooses not to save/restore those
bindings because the no-rebind contract makes that unnecessary. The runtime
behaviour and the fail-closed contract are correct; only the rationale comment
is wrong. The comment should be corrected, e.g. "the blit deliberately does not
query or rebind OM UAVs; the sole-RTV precondition and the existing OM state
preserve them" instead of claiming the getter does not exist. This is a Low
comment-accuracy finding, not a behavioural defect.

### L2 (new, Low) — `rtv=1` is a count of non-null RTVs, not proof that the target is slot 0

`LogDraw` reports `bound_rtvs` as the number of non-null RTVs
(`src/translate/device_wrapper.hpp:2655-2670`); it does not report slot indices.
The new documentation repeatedly infers the slot-0 sole-RTV precondition from
that count, for example
`docs/benchmarks/2026-12-10-aperture-sprite-norebind/README.md:99-100`
("logs `rtv=1`, satisfying the sole-RTV precondition"), and the same inference
appears in the T-135 status rows (`TASKS.md:150`, `PROJECT_STATE.md:92`,
`BENCHMARKS.md:3343`, `COMPATIBILITY.md:45`, `KNOWN_ISSUES.md:807-808`,
`CHANGELOG.md:1678`) and in the round-2 implementation response
(`docs/reviews/2026-12-10-agent-10-t135-sprite-blit-r2.md:259`). A sole non-null
RTV at slot 1 would also log `rtv=1` but would fail the blit's slot-0 check.

In the executed run the stronger fact is the `aperture-sprite=replaced` outcome:
`BlitColorTextureToRtv` can only reach that path after
`bound_rtv_count == 1 && bound_rtvs[0] == target` succeeds
(`src/translate/device_wrapper.hpp:5770-5771`). The live evidence is therefore
valid; the wording should attribute the precondition to the successful blit
rather than to `rtv=1` alone. Recommended wording: "the target draw has one
non-null RTV (`rtv=1`); the successful `replaced` outcome confirms the blit's
slot-0 sole-RTV check passed." Low documentation precision.

### L3 (residual from round 2 L3, Low) — genuine tests, but some states remain uncovered

The two new tests are real WARP tests, not mocks, and they cover the critical
regressions:

- `tests/vultra_tests.cpp:6304-6684` pins FL11.0, binds one RTV plus a UAV at
  slot 1 with a DSV, predicate, marker shaders, blend factor/sample mask,
  stencil reference, rasterizer state and two viewports/scissors; it verifies
  the restored RTV/DSV/UAV, blend/depth/raster/predication/shaders/SRV0, the
  viewports/scissors, the green blit result, and the zero-viewport/scissor
  restore.
- `tests/vultra_tests.cpp:6686-6782` pins FL11.0, binds 0 RTVs plus a UAV at
  slot 0, verifies the fail-closed error, the preserved UAV and the null RTV.

Remaining Low coverage gaps: multiple RTVs, a sole RTV at slot 1 (the case
`PreparePostDrawReplacement` accepts by count but `BlitColorTextureToRtv`
rejects), OM UAV slots 2-7, an issued predicate, and the poison/post pre-clear
sequence as a unit test. The critical states are covered and the omitted cases
are fail-closed or diagnostic; this is a coverage note, not an observed failure.

### L4 (residual from round 2 L4, Low) — the raw test log is not committed

The 151/0 result is recorded in `verification.txt:66-68` and
`run-summary.json:24-28` with the test-binary SHA-256, but the raw test output
is not in the evidence directory. I independently ran the hash-matching
`build\bin\vultra_tests.exe` and obtained `151 test(s), 0 failure(s)`, so the
claim is substantiated. The live run's source identity is explicitly
timing-based (`run-summary.json:19-23`,
`docs/benchmarks/2026-12-10-aperture-sprite-norebind/README.md:29-38`), and no
cryptographic source hash is claimed. This is a traceability nit, not a
correctness issue.

## Round-2 findings disposition

| Round-2 finding | Status | Evidence |
|---|---|---|
| M1 — KEEP does not preserve every UAV; 0-RTV/slot-0 state | **Fixed structurally** | No `OMSetRenderTargets*` calls remain in `BlitColorTextureToRtv`; the function requires the target to be the sole bound RTV at slot 0 and fails closed (`device_wrapper.hpp:5762-5779`); the WARP test covers 0 RTV + UAV slot 0 (`vultra_tests.cpp:6755-6772`); the live poison/wrong controls pass. |
| L1 — stale "full pipeline state" comment | **Fixed** | The comment now says "The state the blit explicitly binds is saved and restored" and describes the narrow OM precondition (`device_wrapper.hpp:5742-5747`). |
| L2 — "fresh texture" / unsaved-view wording | **Fixed** | The evidence README now says "pre-cleared verification texture (reused, not freshly allocated)" and scopes the unsaved views to "not explicitly bound by the blit", with the runtime conflict-unbinding caveat (`docs/benchmarks/2026-12-10-aperture-sprite-verify/README.md:53-54,85-88`). |
| L3 — test coverage gaps | **Partially fixed** | FL11.0 pin, 0-RTV/UAV-slot-0 fail-closed and zero-viewport/scissor restore are covered. Multiple RTVs, OM UAV slots 2-7, an issued predicate and a poison/post unit test remain uncovered (L3 above). |
| L4 — evidence provenance/traceability | **Accepted** | The current evidence cites the new no-rebind directory and marks the `4d24f50` set historical/superseded for the current source; the timing-based source identity is explicitly disclaimed (`run-summary.json:19-23`). The raw test log remains uncommitted (L4 above). |
| L5 — magenta-sprite sentinel alias | **Fixed** | Eight sentinel colors, first candidate whose CPU checksum differs from the sprite (`device_wrapper.hpp:7489-7513`); `post_match` also requires `post_checksum != verify_checksum` (`7536-7538`); ambiguous selection discards (`7507-7512`). |

## Verified correct — explicit answers to the review questions

### 1. OM UAV preservation is structurally sound

`BlitColorTextureToRtv` contains no `OMSetRenderTargets*` call. It queries the
OM RTV/DSV bindings with `OMGetRenderTargets` at `device_wrapper.hpp:5764` and
reads/sets blend and depth-stencil state (`OMGetBlendState`/`OMGetDepthStencilState`
at `5896` and `5899`, `OMSetBlendState`/`OMSetDepthStencilState` at `5915-5916`);
none of those calls changes RTV or UAV bindings. The diff for `4743784` removes
both the draw-time rebind and the restore rebind. The blit binds no OM UAV and
does not touch the OM RTV/DSV bindings. It does bind temporary shaders, blend,
depth-stencil, rasterizer, input-layout/topology, viewport and scissor state, but
those are saved/restored and do not affect OM RTV/UAV slots. The only shader
resource it binds is the private sprite texture at PS slot 0
(`PSSetShaderResources(0, 1, &srv)` at `5925`, restored at `5956`), created by
`PreparePostDrawReplacement` (`6102-6111`), so it cannot alias a game UAV. The fail-closed path releases the
queried RTVs/DSV and returns before creating or binding any state
(`5772-5780`). The WARP test verifies a UAV at slot 1 with one RTV
is still bound after the blit (`vultra_tests.cpp:6542-6552`), and the 0-RTV
test verifies UAV slot 0 is still bound after the fail-closed return
(`6755-6772`). The live run does not bind a UAV; the docs say so
(`docs/benchmarks/2026-12-10-aperture-sprite-norebind/README.md:104-109`).
The structural argument is valid for both the 1-RTV and 0-RTV states.

### 2. The fail-closed check and `OMGetRenderTargets` refcounting are correct

`BlitColorTextureToRtv` queries all eight RTV slots and the DSV
(`device_wrapper.hpp:5762-5765`), computes the highest non-null slot + 1
(`5766-5769`), and accepts only `bound_rtv_count == 1 && bound_rtvs[0] == target`
(`5770-5771`). That condition rejects 0 RTVs, multiple RTVs, and a sole RTV at
slot > 0. All returned RTV references and the DSV reference are released before
the fail-closed return (`5772-5780`); no leak or double release was found.
`PreparePostDrawReplacement` accepts exactly one non-null RTV, releases the
other views, retains the selected view as `post->target_rtv`, and stores the
AddRef'd texture/device (`6016-6153`). `PostDrawReplacement::Release` releases
`target_rtv`, `target`, `device` and `aperture_sprite_texture`
(`2884-2958`, especially `2941-2943`); the sprite handle is a borrowed KMT
handle and is not closed, which is correct because releasing the texture
invalidates it. The hook prepares before the original draw and applies
immediately after it (`2978-3053`); draw calls do not change OM bindings, so
the target is still the sole bound RTV at the blit.

### 3. A depth-disabled temporary DSS is sufficient with an arbitrary DSV

The temporary state is created with `DepthEnable = FALSE` and
`StencilEnable = FALSE` (`device_wrapper.hpp:5843-5847`) and bound with
`OMSetDepthStencilState(depth, 0)` (`5916`). The DSV is left bound, but depth
testing, depth writes and stencil testing are disabled, so the DSV cannot
reject the fullscreen triangle. The triangle's clip-space z is 0 with w = 1,
which is inside the D3D clip range, and the rasterizer state uses the default
depth clip; the fullscreen viewport/scissor covers the target. The RTV/DSV
binding was already valid for the game draw (the DSV may be null), and the
blit does not change it. The WARP test binds a D32_FLOAT 4x DSV (`vultra_tests.cpp:6402-6418`) and
passes. The live run does not record whether a DSV was bound, but the static
and WARP-test argument covers the arbitrary-DSV concern.

### 4. The sentinel is CPU/GPU bit-identical at the chosen endpoints, and collisions are handled

`ComputeSolidColorGpuChecksum` (`src/include/vultra/translate/gpu_checksum.hpp:61-79`)
duplicates the `GpuChecksumHash`/`ComputeGpuChecksum` arithmetic
(`24-56`) and is covered by
`tests/vultra_tests.cpp:4797-4811` (`gpu_checksum_solid_color_matches_buffer`).
The sentinel colors use only 0/255 endpoints, so the sRGB clear conversion is
bit-exact at those endpoints. The eight candidates are tried in order
(`device_wrapper.hpp:7489-7505`); the first candidate whose CPU checksum differs
from the sprite is selected; if every candidate collides, the code logs
`aperture-sprite=discarded-verify-sentinel-ambiguous` and discards
(`7507-7513`). `post_match` requires both `post_checksum == sprite_checksum`
and `post_checksum != verify_checksum` (`7536-7538`). I independently computed
the 1280x720 solid-magenta checksum and obtained
`58cb8c61,f8316c25,aa753065,1b69edd2`, matching the poison evidence. The
verification is correct.

### 5. The new tests are genuine, and there is no viewport/scissor stack overflow

Both Aperture tests create a real WARP device and pin
`D3D_FEATURE_LEVEL_11_0` (`tests/vultra_tests.cpp:6322-6326,6704-6708`). The
first test binds one RTV plus a UAV at slot 1, a DSV, a marker SRV, non-null
VS/PS, blend factor/sample mask, stencil reference, a rasterizer state, a
predicate and two viewports/scissors; it verifies the restored state and the
green target, then repeats the blit with zero viewports/scissors and verifies
that "none bound" is restored (`6304-6684`). The second test binds 0 RTVs plus
a UAV at slot 0, expects the fail-closed error (contains "sole bound render
target"), and verifies the UAV is preserved and the RTV stays null
(`6686-6782`). The blit saves viewports and
scissors into 16-element arrays with input counts of 16
(`device_wrapper.hpp:5902-5907`) and restores with the returned counts, using
`nullptr` when the count is zero (`5957-5960`). The arrays are sized 16 and the
input counts are 16, matching the D3D11 maximum; no overflow is possible. The
tests are genuine and the targeted binary run is 151/0.

### 6. Documentation honesty is good; the new path is now live-run and the docs say so

The new no-rebind/sentinel path was executed live and the evidence is recorded
in `docs/benchmarks/2026-12-10-aperture-sprite-norebind/`; the documents
explicitly state the remaining limits: one title/draw/adapter, no live
UAV-bound case, captured-state replay, no cross-vendor coverage, the poison
flag clears the real target, and the source identity is timing-based
(`README.md:104-116`, `run-summary.json:105-111`). The old `4d24f50` evidence is
scoped to the old KEEP-based build and explicitly marked historical/superseded
for the current source
(`docs/benchmarks/2026-12-10-aperture-sprite-norebind/README.md:24-27`;
`docs/benchmarks/2026-12-10-aperture-sprite-verify/README.md:3-11,75-79`).
The r2 review's original "not re-run" text is a historical review limit, and
the later implementer note clearly says it no longer applies
(`docs/reviews/2026-12-10-agent-10-t135-sprite-blit-r2.md:227-264`). The only
documentation precision issue is the `rtv=1` inference in L2; there is no
remaining "not live-run" claim for the current path. The live evidence does
not claim UAV preservation was observed live, and the status rows repeat that
limit.

### 7. New High/Medium findings

None. The round-2 Medium is resolved, and the new live evidence does not
introduce a High or Medium defect. The remaining items are the Low findings
above.

## Evidence assessment

The `de1be62` evidence set is credible and internally consistent:

- **Provenance.** The build string is
  `Vultra 0.1.0 (Release, build 2026-12-10T18:08:07Z 23acff5e58cc-dirty)`.
  The source commit `4743784` was created at 18:09:30Z, the documentation
  commit `a774441` at 18:11:05Z, the live helper starts are 18:11:39Z
  (poison), 18:11:57Z (wrong) and 18:12:21Z (normal), and the evidence commit
  `de1be62` is at 18:16:51Z. The build-before-commit ordering is consistent
  with the stated timing-based source identity. No cryptographic source hash
  is claimed, and the docs say so.
- **File integrity.** I recomputed the nine SHA-256 values in
  `verification.txt:55-64`; all match the committed draw logs, shader reports
  and Vulkan logs. The test binary SHA-256 matches
  `96F39EDADD63FF9706CB180760AC8B9BC52E963B0F77A7AD7B9532EE3852343B`, and the
  binary run reports 151 tests, 0 failures.
- **Causal overwrite proof.** The poison run clears the real target to magenta
  after the game draw and before the blit (`device_wrapper.hpp:7437-7440`),
  reads back `poison=1 changed=1 checksum=58cb8c61,f8316c25,aa753065,1b69edd2`,
  then logs `post-blit-match=1 ... post=56bf7d97,36a2a9e2,166ed019,983f19f9`
  and `replaced`. Because the target was cleared to a distinct value after the
  game draw, the post resolve returning the sprite checksum proves the blit
  wrote the target. The wrong-sprite run logs `match=0` with a distinct sprite
  checksum `fd545fdc,61a79b6b,620cfb60,67efc50d` and `discarded-mismatch`,
  exercising the pre-blit checksum gate.
- **Non-poison run.** The normal run's `post-blit-match=1 poison=0` is a
  consistency check, not a causal overwrite proof: the target already contains
  the sprite after the game draw, so a no-op blit would also produce the sprite
  checksum. The documentation correctly relies on the poison run for the
  causal proof and says the poison flag is diagnostic.
- **Benchmark reports.** All three reports show `capture_errors=0`,
  `format=29`, 1280x720, the same first/last frame checksums
  `0xd395e456e4e72325` / `0x3f6f41105ca8d063`, and `success=true`. The
  `exit_code=1` field is also present in the prior `4d24f50` reports; it is the
  game process's termination code (`TerminateProcess(..., 1)` after the
  frame-threshold stop in `game_capture.cpp:598-621`, serialized at `779`), not
  a benchmark failure. The reports set `terminated=true` and `success=true`.
- **Validation.** All three helper logs report
  `validation_enabled=1 messenger=1 validation_errors=0`; the normal Vulkan log
  confirms the RTX 5060 selection and the 0-error line. No VUID/error line was
  found in the reviewed logs.
- **Limits.** The run does not bind a live OM UAV, does not cover multiple RTVs,
  and is a captured-state replay on one title/draw/adapter. The docs state
  these limits explicitly; no stronger general-translation or live-UAV claim is
  made.

## Required fixes

None blocking the acceptance of this increment. The following Low corrections
are recommended before the review record is considered clean:

1. **L1:** Correct the false source comments at
   `src/translate/device_wrapper.hpp:5742-5744` and `5758-5761`. D3D11 does provide
   `OMGetRenderTargetsAndUnorderedAccessViews` (the new test uses it); state
   that the no-rebind design deliberately avoids querying/rebinding UAVs rather
   than that the API is unavailable.
2. **L2:** Reword the `rtv=1` statements in the norebind README and the T-135
   status rows so the slot-0 sole-RTV precondition is attributed to the
   successful `replaced` outcome, not to the count alone.
3. **Optional:** Commit a raw test log for the 151/0 run and add WARP cases for
   a sole RTV at slot 1, multiple RTVs, and additional OM UAV slots (2-7); these
   close the residual L3/L4 gaps.

## Review limits

This was a static review plus a targeted execution of the existing test binary.
I did not rebuild the project, rerun the live game, or independently execute the
live GPU path; the live conclusions rely on the committed logs, checksums and
hashes. I did not exercise multiple RTVs, a sole RTV at slot 1, OM UAV slots
2-7, or an issued predicate. The source-to-binary identity is timing-based, as the
evidence itself states; I did not independently verify that the built binary
corresponds byte-for-byte to every source line in `4743784`. The helper DLL and
game binaries are external and were not inspected. This review file is new and
untracked; `TASKS.md` and `PROJECT_STATE.md` still say the follow-up review is
pending and should be updated by the coordinator to link this review.

## Implementer response (round 3)

The implementer accepts the verdict. All Low findings were addressed; none
changes runtime behaviour.

| Finding | Response |
|---|---|
| L1 | **Fixed.** The two source comments no longer claim D3D11 cannot query OM UAVs. They now state that the no-rebind design deliberately avoids querying or rebinding UAVs because rebinding render targets would implicitly unbind UAV slots below the new RTV count, and preserving the existing OM state is simpler and safer than a UAV save/restore round trip. Comment-only change; rebuilt. After the additional test below, the suite registers 152 tests; the fresh build passes every Aperture test but runs 150/152 because Smart App Control blocks loading the freshly linked `vultra_live_render.dll` for two live-renderer tests (CodeIntegrity event 3077); an earlier build also saw the `vultra_bench.exe` child blocked. |
| L2 | **Fixed.** The `rtv=1` wording now says it is one non-null RTV and attributes the slot-0 sole-RTV precondition to the successful `replaced` outcome. Updated in `TASKS.md`, `PROJECT_STATE.md`, `BENCHMARKS.md`, `COMPATIBILITY.md`, `KNOWN_ISSUES.md`, `CHANGELOG.md`, both evidence READMEs and the round-2 response. |
| L3 | **Mostly fixed.** New WARP test `aperture_sprite_blit_rejects_non_slot_zero_states` covers two bound RTVs (both preserved), a sole non-null RTV in slot 1 (fail closed) and a UAV in slot 3 preserved across a successful blit. Remaining gaps: OM UAV slots 2 and 4-7, an issued predicate and the poison/post sequence as a unit test. |
| L4 | **Fixed.** The raw 151/0 test output is committed as `tests-output.txt` in the norebind evidence directory (SHA-256 `F83CEA42321CFBF2B8C91CD56237A98D89FABB015EC99EB50C2307DA19F572A5`) and cited in `verification.txt` and `run-summary.json`. |

`TASKS.md` and `PROJECT_STATE.md` now link this review and mark increment 3
accepted with Low findings only. The live evidence remains the `de1be62` run;
the comment, documentation and test-only corrections after this review do not
alter the built behaviour, so no new live run is claimed for them.
