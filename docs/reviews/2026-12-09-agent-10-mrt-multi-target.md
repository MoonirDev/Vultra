# Agent 10 review — T-121 synthetic 2/3/4-target MRT extension

## Scope

Independent review of HEAD `376e0ac` ("Allow the synthetic multi-target MRT
DXBC"), source commit `e2b1a44` ("Add synthetic 3- and 4-target MRT capture and
replay"), evidence commit `68a0e5a`, and cleanup allowlist `376e0ac`. The
reviewed build reports:

```
Vultra 0.1.0 (Release, build 2026-12-09T13:53:43Z e2b1a44d4f0f)
```

Reviewed targets: `src/apps/d3d11_test_app.cpp` (`--mrt-count`), the
`VULTRA_DRAW_FULL_MRT` filter and slot manifest in
`src/translate/device_wrapper.hpp`, the dynamic loader/replay/report/gate in
`src/translate/shader_probe.cpp`, the report vectors in
`src/include/vultra/translate/shader_probe.hpp`, `shaders/mrt_probe_multi.frag`,
the updated control shader, CMake embedding, `tests/vultra_tests.cpp`,
`docs/MRT_REPLAY.md`, TASKS/BENCHMARKS/CHANGELOG/PROJECT_STATE/GOAL_STATUS/K-054,
the archived 2/3/4-target evidence, and `scripts/verify-cleanup.ps1`.

This is one synthetic 640x360 RGBA8 probe, not a real-game G-buffer replay and
not a general DXBC-to-SPIR-V translator. No source code was modified; fresh
captures and reports were created only under `%TEMP%`.

## Findings by severity

### Critical

None.

### High

None.

### Medium

None.

### Low 1 — extra slot metadata is ignored, so a failed fourth slot can read as a
three-target capture

`CaptureRTVs` stops the loop before incrementing `rtv_count` when a slot capture
fails (`device_wrapper.hpp:673-697`), but `EndFullDrawCapture` still emits
`rtv2_*`/`rtv3_*` from the requested vector size
(`device_wrapper.hpp:1562-1577`). The loader uses `rtv_count` as authoritative
and reads only slots `0..rtv_count-1`; it does not reject the extra
`rtv3_ok=0` state (`shader_probe.cpp:8882-8919`, `8970-9008`).

I reproduced the consequence from a fresh four-target capture by writing the
manifest a failed slot 3 would produce: `rtv_count=3`, `rtv3_ok=0`, rtv3 fields
present, rtv3 before/after/probe files removed. The gate exited **0** and
reported **"3 MRT targets exact"**. The replayed three targets were genuinely
exact, but the requested fourth target was silently omitted.

This is not reachable with the current synthetic app because all four targets are
identical RGBA8, and a real-game pixel shader is rejected by the pinned
multi-target hash. It is still a fail-closed gap against the "rejects extra
slots" requirement and the design statement that a differing count is refused
rather than truncated. Recommended: record the requested count in the manifest
and require `rtv_count == requested`, or abort/omit the whole capture when any
requested slot fails; additionally have the loader reject `rtvN_*` state for
`N >= rtv_count`, with a unit case.

### Low 2 — stale two-target wording after the 3/4-target extension

The main T-121 document (`docs/MRT_REPLAY.md`) and K-054 correctly describe the
synthetic 2–4-target scope and the remaining gaps. Several supporting documents
and comments still describe only the old two-target path:

- `DECISIONS.md:392,407-409` says the filter requires exactly two bound targets
  and "a three-target probe is not captured". That is now factually false.
- `BENCHMARKS.md:2541` says "T-121 covers only the synthetic two-target probe".
- `TASKS.md:16` and the T-094 row (`:162`) say "synthetic two-target MRT".
- `PROJECT_STATE.md:330` says "a synthetic two-target MRT capture/replay".
- `docs/GOAL_STATUS.md:114-118` says the eighth path "replays both attachments"
  and lists only the two-target checksums.
- `src/cli/main.cpp:147,153` and
  `src/include/vultra/translate/shader_probe.hpp:312,390` describe the CLI and
  gate as two-target only.
- `CHANGELOG.md:913` still says "the two synthetic MRT DXBC files" (there are
  now three).
- `docs/benchmarks/2026-12-09-real-mrt-capture-search.json:35` still says the
  path needs approval "to extend ... to 3+ targets".

This understates rather than overstates coverage, so it does not invalidate the
evidence, but the ADR contradiction should be corrected. Low documentation
polish.

### Low 3 — the gate relies on result-vector shapes it does not validate

`CheckCapturedMrtReplayGate` indexes `mrt_slot_mismatched[i]` and
`mrt_slot_max_delta[i]` for every element of `mrt_slot_match` without checking
those vectors' lengths (`shader_probe.cpp:10330-10338`). It also treats
`mrt_slot_count > 0` with an empty `mrt_slot_changed` as "all changed" because
`std::all_of` over an empty range is true (`:10320-10325`). The report serializer
already bounds-checks optional vectors (`:10112-10135`).

`RunCapturedMrtReplay` keeps all vectors in lockstep, so this is not reachable
through the normal loader/replay path and the fresh gates are unaffected. It is a
defensive API gap: add the same bounds checks in the gate and a small unit case
for mismatched vector shapes. Low.

## Verification performed

### Tree, build and tests

- `git status --short` is clean; HEAD is `376e0ac`. The diff from `e2b1a44` to
  HEAD contains only evidence files, BENCHMARKS.md and the cleanup allowlist;
  no runtime source, shader or test changes. The build therefore matches the
  source commit, and `cmake --build build` reported `ninja: no work to do`.
- `vultra_bench --list-gpus` printed the build string above and found GPU 0
  RTX 5060, GPU 1 RTX 3050, GPU 2 AMD Radeon(TM) Graphics.
- CTest: **1/1 test target passed**. `vultra_tests.exe`: **111 tests, 0
  failures**, including `mrt_replay_gate_policy`,
  `mrt_multi_target_gate_policy`, `mrt_multi_target_report_shape` and
  `mrt_replay_rejects_unsupported_capture`.

### Fresh 2/3/4-target captures

I staged `vultra_d3d11_app.exe` with the d3d11/dxgi/d3dcompiler proxies in fresh
`%TEMP%` directories and ran:

```powershell
vultra_d3d11_app.exe --mrt --mrt-count N --mrt-output-dir <direct>
# VULTRA_DRAW_FULL_DIR=<capture> VULTRA_DRAW_FULL_MRT=N VULTRA_DRAW_FULL_INDEX=0
```

For N=2/3/4 all runs exited 0 and produced complete capture directories
(11/14/17 files). Manifests contain `rtv_count=N`, format 28, 640x360, samples 1,
`rtvN_ok=1` for every slot, the expected pinned hashes
(`vs=0xc24cda9fb6e606e2`, `ps=0xa8a7d9a6f76dc561` for two targets,
`ps=0x12eccd4ccf645a7b` for three/four), and no `rtv2_*`/`rtv3_*` fields for the
two-target case. Every probe reports format 28/640x360/samples 1.

The capture after-images match the app's own staging readbacks byte-for-byte
(SHA-256) for all nine slots, and those hashes also match every archived
`mrt-direct-check.txt` slot. Pixel values are exactly red, blue, green and white
as documented.

### Fresh replays and gates on all three GPUs

`--translation-mrt-replay-gate --draw-capture-dir <capture> --gpus G` was run for
N=2/3/4 and G=0/1/2. All nine runs exited **0**, with
`validation_enabled=true`, `validation_error_count=0`, every slot `changed=true`
and `match=true`, and these references/rendered checksums:

| N | GPUs | checksums |
|---|------|-----------|
| 2 | 5060 / 3050 / AMD | `0x9d121f29b37f2b25`, `0x459a5e98ca69cb25` |
| 3 | 5060 / 3050 / AMD | plus `0x24ec3681a1754325` |
| 4 | 5060 / 3050 / AMD | plus `0xb3f01229fd7df325` |

All mismatched-pixel counts and max deltas are 0. The `mrt_slots` arrays have
exactly N entries with per-slot index/changed/match/mismatch/max-delta/checksums,
and the legacy `mrt_*0/1` fields are still present.

### Controls, negative cases and filters

- Controls (`--translation-mrt-replay --draw-replay-control --validation`) exited
  0 with `control-detected` for N=2/3/4 on GPU 0/1/2. Every slot reports
  230,400 mismatched pixels and max delta 255, with zero validation errors.
- One-byte after-image mutations produced gate exit **3** with one mismatched
  byte/max 255: target1 for N=2, target2 for N=3, target3 for N=4.
- Removing `rtv2_after.bin`, `rtv2_before.bin` or `rtv2_probe.txt` from the
  three-target capture exited **2** with
  `MRT replay requires before/after files for every slot` or
  `MRT replay requires an RGBA8 RTV probe for every slot`.
- Filter mismatches produced no `manifest.txt` and no capture files: app 3 with
  filter 2, app 2 with filter 3, app 4 with filter 3, and app 3 with filter 4.
  The app still wrote its direct `mrtN.bin` outputs, as expected. App 2 with
  legacy filter 1 captured two slots, and its gate exited 0 with both exact
  checksums.
- Loader mutations were rejected with exit 2 and specific reasons: count 5,
  missing slot 2/3 state, legacy PS on a three-target manifest, multi PS on a
  two-target manifest, format 29, width 321, samples 2, `rtv2_ok=0`, bad VS hash,
  duplicate after-images, truncated after-image, and unchanged target.
- Backward compatibility: replacing a fresh two-target manifest with the older
  `e2b1a44^` manifest (which predates the current instance fields) still loaded
  and gated exactly, with both checksums and zero validation errors.

### Shader evidence and cleanup

The freshly captured VS, legacy PS and multi PS DXBC files are byte-identical to
the archived `2026-12-08-mrt-synthetic-*.dxbc` files, whose SHA-256 values match
the cleanup allowlist. `scripts/verify-cleanup.ps1` exited 0:
`cleanup-check=ok`, no staged proxies/processes/tracked DXBC/temp outputs.

### Code review notes

- Capture indices are bounded by
  `D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT` and the loader/replay arrays are
  fixed at four with loops bounded by `rtv_count <= 4`. Capture files are read
  with a 64 MiB cap and manifests with a 16 MiB cap; the loader constructs file
  names only from the slot index, so manifest values cannot inject paths.
- The replay creates N images/views, uploads, an N-attachment render pass and
  framebuffer, an N-attachment pipeline and N readbacks. The upload barrier
  includes `VK_ACCESS_COLOR_ATTACHMENT_READ_BIT`, the render pass uses
  `loadOp=LOAD`, and the post-render barriers correctly move each attachment to
  `TRANSFER_SRC_OPTIMAL` before the copy. Pipeline, framebuffer, render pass,
  layout, images, buffers and both shader modules are destroyed on every
  failure return and on success; the command buffer/fence are freed on the
  submit/wait failure path and on success.
- The 2-target load/replay result is unchanged; the only visible additions are
  the `mrt_slots` array and a gate reason now reading "2 MRT targets exact" when
  per-slot vectors are present. The legacy gate unit still covers the old
  "both targets" fallback shape.

## Decision

**Accept as experimental for the synthetic 640x360 RGBA8 two-, three- and
four-target probe. No Critical, High or Medium defects were found.** All claimed
checksums, mismatch counts, controls, exit codes, filter rejections and the
111-test count were independently reproduced, including all three GPUs and both
legacy and multi shader paths. The evidence is consistent with an
`e2b1a44`-derived build whose only later changes are evidence and cleanup-script
updates.

Low 1 is a fail-closed hardening gap, not a defect in the validated synthetic
evidence: it should be closed before heterogeneous attachment formats are
captured or the gate is treated as a general MRT validator. Low 2 is stale
two-target wording, and Low 3 is defensive gate/vector handling; neither
invalidates the current results.

Still open and correctly documented: real-game G-buffer capture/replay, encoded
formats, per-slot blending, MSAA, more than four targets, variable attachment
formats, real-game captures, and a general DXBC-to-SPIR-V translation path. This
review is one synthetic draw, not a game translator.
