# Agent 10 review — T-118 seeded stencil-state replay

## Scope

Reviewed commit `8f4fd40` ("Add seeded stencil-state replay (T-118)") against
parent `47230ec`:

- `src/translate/shader_probe.cpp`, `src/include/vultra/translate/shader_probe.hpp`
- `src/cli/main.cpp`
- `src/translate/device_wrapper.hpp` (stencil capture/readback only)
- `shaders/stencil_fullscreen.vert`, `shaders/stencil_empty.frag`
- `tests/vultra_tests.cpp`, `CMakeLists.txt`
- T-118 docs and evidence in `TASKS.md`, `BENCHMARKS.md`, `DECISIONS.md`,
  `KNOWN_ISSUES.md`, `PROJECT_STATE.md`, `docs/GOAL_STATUS.md`, `CHANGELOG.md`,
  and `docs/benchmarks/2026-12-08-stencil-*.json`

Out of scope: the later T-119 D3D11 stencil-readback probe
(`b3c48da`/`c03ecdd`, including `src/translate/d3d11_stencil_probe.cpp` and
`docs/benchmarks/2026-12-08-stencil-readback-*.json`). It is acknowledged as the
follow-up for the unverified nonzero-stencil readback and is not reviewed here.
No source or evidence file was modified during this review; adversarial tests
used disposable capture copies under `%TEMP%`.

## Evidence checked

### Captured state and analytic expectation

The archived capture directory was still present and was inspected directly.
`manifest.txt` matches the claimed draw:

```
draw_index=966 type=Draw vertex_count=3 start_vertex=0 stride=0 vb_bytes=0
input_elements=0 index_count=0 viewport=0,0,1920x1200 topology=4
rtv_ok=0 (rtv_probe.txt: no_render_target)
depth=1 depth_write=0 depth_func=8 dsv_ok=1 depth_format=20
depth_width=1920 depth_height=1200 depth_samples=1 depth_read_only=0
stencil=1 stencil_read=18 stencil_write=18 stencil_ref=16
front/back func=3 pass=2 fail=1 zfail=1 fill=3 cull=1 scissor=0
vs=0x98109168e808bc85 ps=0x6d792fb83abb726c
```

The stencil bytes of both `depth_before.bin` and `depth_after.bin` (byte 4 of
each 8-byte D32S8 texel) are all zero across all 2,304,000 pixels, confirming the
static/captured-buffer claim.

The D3D11-to-Vulkan mapping is correct:

| D3D11 captured state | Replay mapping | Verdict |
|---|---|---|
| `D3D11_COMPARISON_EQUAL` (3) front/back | `VK_COMPARE_OP_EQUAL`, both faces | correct (`shader_probe.cpp:8184-8206`, `1779-1791`) |
| pass `D3D11_STENCIL_OP_ZERO` (2) | `VK_STENCIL_OP_ZERO` | correct (`1793-1805`) |
| fail/zfail `D3D11_STENCIL_OP_KEEP` (1) | `VK_STENCIL_OP_KEEP` | correct |
| read/write mask 0x12 | `compareMask`/`writeMask` 0x12 | correct |
| reference 16 | `reference` 16 | correct |
| depth `ALWAYS` (8), no write | `VK_COMPARE_OP_ALWAYS`, write disabled | correct |
| cull none (1), solid fill (3) | cull none, fill | correct |
| viewport 0,0,1920x1200 | negative-height Vulkan viewport | correct for this capture |
| no color RTV | zero color attachments, empty PS | correct for this draw |

The analytic 16/17/1 expectation is correct:

| Seed | `seed & 0x12` vs `16 & 0x12` | Op | Expected |
|---|---|---|---|
| 16 | 0x10 == 0x10, pass | ZERO with mask 0x12 | 0 |
| 17 | 0x10 == 0x10, pass (bit 0 ignored) | ZERO with mask 0x12 | 1 |
| 1 | 0x00 != 0x10, fail | KEEP | 1 |

This matches `shader_probe.cpp:8471-8519`. I independently generated the full
1920x1200 expected pattern and computed standard FNV-1a 64 (offset basis
`0xcbf29ce484222325`, the same function as `src/include/vultra/core/checksum.hpp:11`):

- expected band checksum: `0x5b9d714f89dab325` — exactly the archived
  `seeded_reference_checksum`/`seeded_rendered_checksum`
- all-zero 2,304,000-byte plane: `0xdb20e4e42a9d4325` — exactly the archived
  `reference_checksum`/`rendered_checksum`

The NEVER control is also well designed: it must preserve the seed exactly and
must differ from the expected pattern (`shader_probe.cpp:8564-8569`), so a
pipeline that ignores the stencil test, ignores the compare mask, ignores the
write mask, or applies ZERO unconditionally cannot pass the seeded check. The
unseeded exact pass still runs and is compared to `stencil_after`.

### Archived reports

The six seeded/gate reports and the four negative-control reports at
`8f4fd40` were inspected. They carry the claimed values (`0x5b9d714f89dab325`,
0/2,304,000 bytes, `seeded_control_match=true`,
`validation_error_count=0`, gate pass) for RTX 5060, RTX 3050 and the AMD iGPU.
The reports do **not** claim a game-authored stencil change, color output or
general stencil translation; `KNOWN_ISSUES.md:508-513` (K-053),
`BENCHMARKS.md:1963-1976`, `TASKS.md:110` and T-119 explicitly state the
all-zero capture and nonzero-stencil-readback gaps. That part is honest.

The reports were produced from a dirty build whose embedded hash is the parent
commit `47230ecc03f4-dirty`, not `8f4fd40`. That is a provenance weakness at the
reviewed commit (the later out-of-scope refresh changes only the build/timestamp
fields). Independent reproduction below shows the reported stencil results are
nevertheless reproducible.

### Resource lifetime and Vulkan synchronization

`RenderCapturedStencilPass` defines a cleanup lambda (`shader_probe.cpp:8052-8074`)
that destroys the pipeline, framebuffer, render pass, pipeline layout, image,
three buffers and both shader modules, and calls it on every failure path and on
success. Command buffer/fence allocation failure is handled before the cleanup
(`8236-8242`); submit/wait failure frees the command buffer and fence and calls
`fail` (`8313-8318`). The image is transitioned `UNDEFINED -> TRANSFER_DST`,
uploaded via separate depth/stencil aspect copies, transitioned to
`DEPTH_STENCIL_ATTACHMENT_OPTIMAL`, rendered, then transitioned to
`TRANSFER_SRC_OPTIMAL` for the stencil readback (`8246-8306`). The barriers cover
both aspects and the correct stages/accesses. No leak, use-after-free or
double-destroy was found. The only nits are unchecked
`vkBeginCommandBuffer`/`vkEndCommandBuffer` results and the device-lost path
after a failed fence wait; neither is reachable in the reviewed evidence and
neither changes the result.

## Findings by severity

### Critical

None.

### High

None.

### Medium 1 — the loader/gate accepts captures that are not the advertised
fullscreen draw, while the report still calls them "Lethal Company
stencil-only fullscreen pass"

The loader validates the stencil state shape (`shader_probe.cpp:2887-2932`) but
does not validate the captured **coverage/identity**:

- `topology` is present in the manifest but never parsed; the replay hard-codes
  `VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST` (`shader_probe.cpp:8170`).
- `scissor` is not parsed; the replay hard-codes a full-target scissor
  (`shader_probe.cpp:8288`).
- the viewport is only checked for positive width/height
  (`shader_probe.cpp:2935-2942`); it is not required to equal the target.
- the captured VS/PS hashes are parsed (`2943-2947`) but never compared; the
  replay substitutes a fullscreen `SV_VertexID` triangle and an empty fragment
  shader (`8036-8039`, shaders under `shaders/`).
- `rtv_ok == 0` (`2921`) means "the capture helper did not capture a supported
  RTV", not "there was no RTV": `CaptureRTV` also leaves `rtv_ok` false for an
  unsupported format (`device_wrapper.hpp:450-456`, `487-492`).
- the capture omits the OM sample mask (`device_wrapper.hpp:1235-1236` stores it
  in a local only) and records only `READ_ONLY_DEPTH`, not
  `D3D11_DSV_READ_ONLY_STENCIL` (`device_wrapper.hpp:427-428`), so a masked or
  stencil-read-only draw would not be detected.
- the note and outcome unconditionally say "Lethal Company ... fullscreen" and
  "game-stencil-clear-replayed" (`shader_probe.cpp:8333`, `8457-8466`,
  `8585-8596`).

I verified this on disposable copies of the capture:

| Manifest change on a `%TEMP%` copy | Gate result |
|---|---|
| `vs` hash changed to `0x1111111111111111` | **PASS**, exit 0; report still says Lethal Company |
| `viewport=0,0,100x100` (target remains 1920x1200) | **PASS**, exit 0; report still says fullscreen |
| `topology=5` (TRIANGLE_STRIP) | **PASS**, exit 0 |
| `scissor=1` (rect not captured) | **PASS**, exit 0 |

This does not invalidate the archived T-118 result: the archived manifest really
is `topology=4`, `scissor=0`, `viewport=0,0,1920x1200`, with the stated shader
hashes and no RTV. It does mean the loader cannot prove those claims for any
other capture, and the gate would pass an unsupported capture while emitting a
"fullscreen" report. Before reusing the gate as evidence, either require the
exact draw identity/coverage (topology 4, scissor disabled, viewport equal to
the target, known VS/PS hashes) or relabel the report as a synthetic state probe
and emit the actual captured viewport/topology/scissor/sample-mask/DSV flags.

### Medium 2 — captured stencil values are not validated or emitted; the note
hard-codes 0x12/16

The loader requires nonzero read/write masks and the EQUAL/ZERO/KEEP state, but
does not require the advertised `read=write=0x12`, reference 16, or the specific
front/back values; it stores whatever it parses. The seeded expectation correctly
uses the parsed values (`shader_probe.cpp:8479-8516`), but neither the
`CapturedDrawReplayResult` fields (`shader_probe.hpp:170-177`) nor the JSON
(`shader_probe.cpp:8760-8798`) contain the masks, reference, compare ops, depth
state or viewport. Instead, the free-text note says "read mask 0x12, write mask
0x12 and reference 16" (`shader_probe.cpp:8458-8466`, `8585-8596`).

I verified this by changing only `stencil_read=18` to `19` (0x13) on a temp copy:
the seeded gate still **PASSED** (expected 0/17/1, exit 0) and the note still
claimed read mask 0x12. A report consumer cannot tell from the JSON which state
was actually exercised. For a validation gate this is a report-correctness gap,
even though the generic state math is right. Fix by requiring the exact values
(the purpose of T-118) or by emitting a structured `stencil_state` object and
generating the note from it.

### Low 1 — gate reason is misleading for early loader rejections

`CheckCapturedStencilReplayGate` checks `validation_requested`/`validation_enabled`
before it considers the result outcome (`shader_probe.cpp:8850-8874`). A static or
malformed capture is rejected by the loader before the Vulkan instance exists
(`8340-8343`), so `validation_enabled` is false and the gate reports
"validation layer is not enabled" even though validation was requested and the
real cause is `unsupported-capture`.

Reproduced:

- unseeded gate on the static capture: exit 2, `gate_reason =
  "validation layer is not enabled"`, while `error =
  "stencil capture did not change the stencil buffer"` and
  `validation_requested = true`.
- `vertex_count=4` temp copy: exit 2, same wrong reason, while `error =
  "stencil-clear state is not supported"`.

The exit code is correct (2 via `src/cli/main.cpp:1197-1201`), but the report
reason is not. Check the failure outcome/loader error before the validation
state, or do not claim a validation-layer problem when no instance was created.

### Low 2 — documentation wording and ADR status

Most of the documentation is appropriately cautious: no game-authored stencil
change, no color output, all-zero captured planes, nonzero D3D11 readback
unverified (T-119), one draw/state, not a general translator. Three wording
issues remain:

- `TASKS.md:110`, `CHANGELOG.md:727` and `DECISIONS.md:331-333` say the replay
  "runs the captured state and geometry". The geometry is synthesized (a
  fullscreen `SV_VertexID` triangle); the original VS/PS are not replayed. The
  runtime note is more accurate (`shader_probe.cpp:8458-8461`,
  `8586-8588`). "Captured state and synthetic fullscreen geometry" would be
  honest.
- `BENCHMARKS.md:1973` says the test validates "fullscreen coverage". It
  validates the synthetic triangle's full-target coverage, not the captured
  draw's original coverage; `topology`, `scissor` and partial viewports are not
  validated (Medium 1).
- `CHANGELOG.md:731` says "altered stencil reference byte"; the evidence changes
  a byte of `stencil_after.bin`, not the stencil reference value. The filename
  `...stencil-badref-gate-fail.json` repeats the confusion, while TASKS and
  BENCHMARKS describe the altered stencil-after byte correctly.
- `DECISIONS.md:318` marks ADR-048 "accepted as an experimental diagnostic" in
  the implementation commit, before this independent review. The project rules
  require independent review before acceptance; "proposed" until the review is
  the accurate status. This review accepts it, so the final state can remain
  accepted once the status is corrected.

### Low 3 — test coverage is limited to gate policy

The only new test is `stencil_replay_gate_policy`
(`tests/vultra_tests.cpp:2654-2710`), which constructs a result and checks the
gate ordering. There is no unit test for the analytic 16/17/1 expectation (the
core new algorithm), no test that the loader rejects a static capture without
`--stencil-replay-seed`, no malformed/topology/viewport loader test, and no CLI
flag-validation test. The GPU evidence and the independent checksum computation
cover these paths today, but a regression in the band math or loader would only
be caught by a GPU run. Adding a small pure function for the expected pattern and
loader rejection tests would close this.

### Low 4 — malformed-capture hardening

The loader is more permissive than the capture writer:

- `viewport` accepts any positive float and does not reject NaN/Inf. `NaN <= 0`
  is false, and MSVC `sscanf_s` accepts `nan`/`inf` for `%f`, so a hand-crafted
  `viewport=nan,0,100x100` is not filtered by the check; the subsequent
  `std::floor`/`static_cast<int>` of NaN/Inf in `shader_probe.cpp:8482-8491` is
  undefined behavior.
- `depth_width`/`depth_height` have no upper bound (the capture path limits to
  8192) and `width * height * 8` / `pixel_count * 4` can overflow `size_t` for
  crafted values (`2953`, `8026-8028`).
- masks/reference are not range-checked to 8 bits; Vulkan uses the low 8 bits
  and the expectation masks with `& 0xFF` (`8479-8481`), so a crafted 32-bit
  value could produce a report/behavior mismatch (not memory-unsafe).

This is a local diagnostic taking a user-selected directory, not a remote input
path, so it is Low; still, the loader is the "reject unsupported/malformed"
boundary and should bound the values or reject non-finite ones.

### Low 5 — evidence hygiene and JSON semantics

- The `8f4fd40` evidence embeds `47230ecc03f4-dirty` (the parent commit), not
  the reviewed commit. The later out-of-scope refresh addresses this, but the
  reviewed evidence on its own does not prove the committed tree was run.
- The synthetic changing-capture fixture (`vultra-stencil-fake`) is not archived
  or generated by a checked-in script; only the JSON reports are present, so the
  forced-fail control evidence is not independently reproducible from the repo.
- In seeded mode the JSON contains `"control": false` together with
  `"control_detected": true`/`"negative_control_detected": true`
  (`shader_probe.cpp:8335`, `8566-8569`, `8783-8785`). The internal NEVER control
  did run, so this is explainable, but the field names suggest the CLI control
  flag. A separate `seeded_control_detected` or a control-kind field would be
  clearer.
- `format` is the nonstandard string `D32_FLOAT_S8X24_STENCIL`
  (`shader_probe.cpp:8349`); the actual DXGI format is
  `DXGI_FORMAT_D32_FLOAT_S8X24_UINT`.
- `seeded_mismatched_pixels` counts stencil bytes; for this 1-byte-per-pixel
  aspect the number is the same, but the name is misleading. The gate reason
  correctly says "bytes".
- The new capture selector `VULTRA_DRAW_FULL_REQUIRE_STENCIL_COMPARE`
  (`device_wrapper.hpp:901-908`) is not documented in `BENCHMARKS.md` or
  `KNOWN_ISSUES.md`; the T-118 section describes the result but not how the
  capture was targeted. The same commit also broadens
  `VULTRA_DRAW_FULL_REQUIRE_CAPTURE_TARGETS` to accept
  `DXGI_FORMAT_D24_UNORM_S8_UINT` (`device_wrapper.hpp:1068-1071`), which is
  unrelated to the stencil replay (the loader still requires format 20) and has
  no test. The diagnostic `depth_probe.txt` write in the unsupported-DSV branch
  (`device_wrapper.hpp:346-361`) also reports `mip=0 samples=0` placeholders;
  useful as a breadcrumb, but it is a new capture-directory side effect.

### Residual gaps (acknowledged by the documentation)

- The game-authored stencil planes are all zero, so the captured pass is
  non-diagnostic; the exact comparison only proves that an all-zero plane is
  reproduced.
- The D3D11 proxy's stencil readback has not been shown to observe a nonzero
  game stencil value; T-119 is the follow-up.
- One draw/state pair, no color output, no general stencil translator, no
  game-authored stencil change.
- The replay substitutes a synthetic fullscreen triangle and empty PS; it is a
  state probe, not a reproduction of the original VS/PS coverage.

These are stated in `KNOWN_ISSUES.md:508-513`, `BENCHMARKS.md:1963-1976`,
`DECISIONS.md:330-337`, `TASKS.md:110,148` and `CHANGELOG.md:733-736`; that part
of the evidence is honest.

## Verification performed

1. `git show --stat 8f4fd40` and the full diff `47230ec..8f4fd40`; inspected
   every changed source/doc/evidence file listed above.
2. Inspected the live capture manifest, `depth_probe.txt`, `rtv_probe.txt`,
   `depth_before.bin` and `depth_after.bin`; verified the state fields, the
   absence of a color RTV, and all-zero stencil planes (0 nonzero bytes in each).
3. Independently generated the 16/17/1 expected pattern and computed standard
   FNV-1a 64: `0x5b9d714f89dab325`; all-zero plane: `0xdb20e4e42a9d4325`. Both
   match the archived reports exactly.
4. Ran `build\bin\vultra_tests.exe`: **82 tests, 0 failures**, including
   `stencil_replay_gate_policy`. The current build also contains the
   out-of-scope T-119 follow-up; `shader_probe.cpp`, `device_wrapper.hpp` and
   `tests/vultra_tests.cpp` are unchanged from `8f4fd40`, and the T-118 branch
   in `main.cpp` is unchanged.
5. Ran the seeded gate on GPU 0:
   `vultra_bench.exe --translation-stencil-replay-gate --draw-capture-dir
   %TEMP%\vultra-stencil-lc-clear --stencil-replay-seed --gpus 0 --json ...`
   → **GATE PASS**, exit 0, `0x5b9d714f89dab325` in both seeded checksums,
   `validation_error_count=0`.
6. Ran the unseeded gate on the static capture → exit **2** (unsupported
   capture), with the Low 1 misleading reason.
7. On a temp copy, set one stencil byte of `depth_after.bin` to 1 → gate fail
   at **1 byte / max delta 1**, exit **3**, reference checksum
   `0x9446d366c168a324`, matching the archived badref report. This also confirms
   the loader reads stencil byte 4 of the D32S8 texel.
8. Adversarial temp-copy runs: foreign VS hash, 100x100 viewport, topology 5,
   scissor 1 and read mask 0x13 all produced **GATE PASS, exit 0** with the note
   still claiming Lethal Company/fullscreen/0x12; these are the Medium findings.
9. Reviewed all early returns, cleanup paths, barriers, layout transitions and
   pipeline/framebuffer creation in `RenderCapturedStencilPass`; found no leak,
   use-after-free, double-free or synchronization error.

## Decision

**Accept as experimental for the one-draw, seeded-state scope. No Critical or
High defects.** The D3D11-to-Vulkan stencil translation is correct (EQUAL,
ZERO/KEEP, read/write masks, reference, front/back equality, depth ALWAYS/no
write), the analytic 0/1/1 expectation is correct, and the archived seeded
checksum and all-zero reference checksum were independently reproduced. The
fail-closed behavior works for the actual capture and for the altered-stencil
tests, and the resource/barrier handling is sound.

The two Medium findings are about the **validation/report boundary**, not the
state math: the loader will pass a capture that is not the advertised fullscreen
draw, and the JSON note hard-codes 0x12/16 while the actual captured state is
not emitted. They should be fixed before the gate is used as evidence for any
other capture or quoted as proof of the game draw's fullscreen coverage. They do
not invalidate the archived T-118 result because that capture's manifest really
does have `topology=4`, `scissor=0`, the full 1920x1200 viewport, the stated
masks/reference and the recorded shader hashes; I reproduced its gate result
directly.

Recommended follow-ups, in order:

1. Require topology 4, scissor disabled, viewport equal to the target, and either
   the known VS/PS hashes or an explicit "generic state probe" label; emit the
   actual captured state (masks, reference, ops, viewport, topology, scissor,
   sample mask, DSV read-only flags) in the JSON and derive the note from it.
2. Check the loader outcome/error before the validation state in the gate so
   unsupported captures report the real reason.
3. Add pure-unit tests for the 16/17/1 expectation and the static/malformed
   loader rejection, plus the CLI flag validation.
4. Correct the "captured geometry"/"fullscreen coverage"/"stencil reference
   byte" wording and the ADR status, and add the synthetic-capture generator or
   archive the fixture.
5. Keep T-119 (nonzero D3D11 stencil readback) open; without it the replay
   cannot claim the proxy observes nonzero game stencil content.
