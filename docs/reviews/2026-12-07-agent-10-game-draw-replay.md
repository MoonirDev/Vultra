# Agent 10 review — real-game D3D11 draw capture and Vulkan replay (T-091)

Date: 2026-12-07
Reviewer: Agent 10 (independent)
Scope: T-091 implementation `29eec3d`, refreshed evidence `4f30c4b`, HEAD
`4624223`; capture `%TEMP%\vultra-20mtd-draw1-final`; evidence
`docs/benchmarks/2026-12-07-translation-game-draw-replay*.json` and `.txt`.
Verdict: **accepted (experimental) for the scoped immediate-context 20MTD draw
replay; not accepted for deferred-context capture.** No Critical finding. One
High defect in deferred-context hook dispatch and two Medium scope/cleanup
items must be resolved before deferred contexts or general game capture are
claimed.

## Verified

- Release build passes with `scripts/build.ps1 -Configuration Release`
  (MSVC `/W4 /WX` configuration); `vultra_tests.exe` reports 64/64 pass and
  CTest 1/1 passes.
- The replay reproduces the expected result against the refreshed capture:

| Run | Outcome | Rendered checksum | max_delta | Mismatched pixels |
|---|---|---|---|---|
| main | `game-draw-replayed` | `0xd3bee66eb0f86325` | 0 | 0 |
| control (magenta PS) | `control-detected` | `0x943d4ba54321c325` | 223 | 2,073,600 |
| texture perturb (main PS) | `perturbation-detected` | `0x7da76a5755f46b25` | 31 | 2,073,600 |
| UBO perturb (main shaders) | `ubo-perturbation-detected` | `0x7c4a05e1206ae325` | 255 | 1,036,800 |

  All runs exit 0, report `validation_enabled=true`, and use the RTX 5060.
  The main reference and rendered checksum both equal
  `0xd3bee66eb0f86325`.
- The reference checksum is the FNV-1a-64 of the captured `rtv_after.bin`
  (8,294,400 bytes). I independently reconstructed the three control outputs:
  magenta (`0x943d4ba54321c325`), magenta texture through the translated PS
  (`0x7da76a5755f46b25`), and the left-half UBO-perturbed image
  (`0x7c4a05e1206ae325`). All match. The checksums are genuine output, not
  copies of the reference.
- Captured DXBC disassembly matches the hand-written translations:
  - VS `shader_4_vs.dxbc`: `mul/mad` by `cb1[0..3]`, then `cb2[17..20]`;
    `mad o2.xy, v2.xyxx, cb0[2].xyxx, cb0[2].zwzz`. `unity_sprite.vert`
    implements exactly that row-vector transform and UV expression.
  - PS `shader_5_ps.dxbc`: `sample`, `add r0,r0,r0`, `mul o0,r0,v1`;
    `unity_sprite.frag` implements `(sampled + sampled) * v_color`.
- The refreshed manifest records `topology=4`, `ib_format=57`,
  `viewport=0,0,1920x1080`, `depth=1/write=0/func=8` (ALWAYS/no write),
  `fill=3`, `cull=1` (NONE), and the captured blend fields. The parser now
  requires/validates topology, index format, fill mode, depth mode and
  viewport, and uses the captured viewport with a negative-height Vulkan
  viewport (`shader_probe.cpp:773-809`, `:1419-1427`).
- I tested the new rejection paths with temporary capture copies. Unsupported
  topology (5), index format (58), depth write (1), fill (2) and zero viewport
  all exit 2 with explicit `unsupported-capture` errors. The captured values
  are accepted.
- I also ran a reviewer-only viewport sanity test: a temporary copy with
  `viewport=0,0,960x540` and a synthetic matching `rtv_after` (top-left
  960x540 filled, remainder black) produced `max_delta=0`. This confirms the
  captured viewport is actually used and the negative-height viewport maps
  D3D's top-left origin correctly. It is not part of the archived evidence.
- Validation layer is actually enabled (`VK_LAYER_KHRONOS_validation`), and the
  review-run logs contain no validation warnings/errors.
- The 20MTD draw is a full-screen quad covering all 2,073,600 pixels. The
  captured texture is a uniform 4x4 white RGBA8 texture (all bytes 255), the
  vertex-color alpha is 0.5, and the PS produces alpha 1.0. The captured
  RTV-before is all zero; RTV-after is uniform `(35,31,32,255)`.
- No `.dxbc` file is tracked; no game or Vultra process was left running; the
  20MTD game directory is clean at the final check (see M1 for an intermediate
  observation).

## Findings

### High

**H1 — one global original-function slot is shared by immediate and deferred
contexts with different vtables.** `device_wrapper.hpp:1404-1421` and
`:1611-1612` store one `g_draw_*`, `g_om_set_render_targets`,
`g_vs_set_shader`, `g_ia_set_vertex_buffers`, `g_execute_command_list` and
`g_finish_command_list` for every context. `InstallDrawHooks` (`:1644-1718`)
and the deferred-context creation hooks (`:1730-1775`) install on both context
types and overwrite those globals with whichever vtable was installed last.
A reviewer probe against the installed Windows/NVIDIA D3D11 runtime created an
immediate and a deferred context from one device and showed different vtables
and different function pointers for the draw, state-binding and command-list
slots that matter here:

| Slot | Method | Immediate vs deferred |
|---|---|---|
| 11 | `VSSetShader` | different |
| 12 | `DrawIndexed` | different |
| 13 | `Draw` | different |
| 58 | `ExecuteCommandList` | different |
| 114 | `FinishCommandList` | different |

Consequently, if a game creates a deferred context and then calls a draw,
state-binding call or `ExecuteCommandList` on the immediate context (or the
reverse), the hook invokes the other context type's implementation with the
wrong `this` pointer. That is an ABI mismatch and can crash or corrupt the
capture run. The archived T-091 run is not invalidated: the capture log I
inspected (`%TEMP%\vultra-20mtd-draw1-final.log`, from the earlier run) shows
only immediate installs and no `deferred-create`/`commandlist-execute` lines.
But the change simultaneously adds and advertises deferred-context
instrumentation (`DECISIONS.md` ADR-039, K-047), so this is a High defect in
the delivered change.

Required change: key the original function pointers by vtable (or by context
with an owned reference) and have every hook look up the record for the
context it received; do the same for the device `CreateDeferredContext*`
originals. Alternatively, remove the deferred `InstallDrawHooks` calls and
device hooks from T-091 and state that deferred contexts are not instrumented.
Add a probe/test that creates both context types and verifies the forwarded
call reaches the matching vtable entry before deferred capture is called
supported. The fixed numeric slot indices themselves were checked against the
Windows SDK 10.0.26100 headers and are correct for the standard interfaces.

### Medium

**M1 — staged proxy DLLs were left in the game directory for about sixteen
minutes.** During the first cleanup check (before the final state was cleaned),
`G:\SteamLibrary\steamapps\common\20MinuteTillDawn` contained
`d3d11.dll` (240,128 bytes, 12:36:01) and `dxgi.dll` (164,352 bytes, 07:48:56).
Those sizes and timestamps match `build\bin\vultra_d3d11_proxy.dll` and
`build\bin\vultra_dxgi_proxy.dll`; they were Vultra staging copies, not game
files. The directory timestamp changed to 12:52:53 when they were removed, and
the final state (directory timestamp 12:57:05) is clean. The earlier capture at
12:36 did not clean up immediately, contrary to the documented "removes them
afterwards" contract. This temporarily modified the game install and could
affect a subsequent launch. Required change: verify cleanup immediately after
every capture
(`ProxyGuard`, `cleanup_ok`, plus an explicit post-run check that no
`d3d11.dll`/`dxgi.dll` remains), and do not claim cleanup succeeded from a
manual capture until a fresh run demonstrates it.

**M2 — the deferred full-capture path cannot produce a replayable capture.**
`BeginDeferredDrawCapture` (`device_wrapper.hpp:1088`) records VB/IB,
texture/sampler, input layout, shader hashes and RTV readbacks, but never calls
`CaptureConstantBuffers`; `EndDeferredDrawCapture` (`:1265`) writes the
manifest with only blend enable/write mask, leaving blend factors/ops and cull
at defaults. The deferred path is also the path affected by H1. K-047 already
says there is no accepted deferred end-to-end capture, which is honest, but
ADR-039 and the code imply more support than exists. Required change: either
complete the deferred state capture and validate it end-to-end (T-095), or mark
this path explicitly as association/staging-only and exclude it from T-091
claims.

### Low

- **L1 — the evidence `.txt` has not adopted the new honest limitation.**
  `BENCHMARKS.md:1201-1207` and K-048 now correctly say the uniform texture and
  effective alpha 1.0 leave filtering and the blend equation bound but not
  independently observable, and Y orientation is indistinguishable on the
  symmetric quad. The `.txt` scope section still says only "one sampler" and
  "captured blend state", and still says "Depth-enabled draws ... are out of
  scope" even though this draw has depth enabled (ALWAYS, no write). Mirror the
  BENCHMARKS/K-048 wording in the `.txt`, and say "depth-tested or
  depth-writing draws / depth attachments" for the exclusion.
- **L2 — `control_detected` is `true` for the resource-perturbation runs even
  though `control=false`.** The JSON for the texture and UBO controls reports
  `control_detected=true`; a consumer could read that as the magenta-PS control
  having run. The specific `perturbation_detected` and
  `ubo_perturbation_detected` fields are correct. Either set
  `control_detected` only for the PS control or add a single
  `any_control_detected` field and document the distinction.
- **L3 — several pipeline values are bound but not captured or rejected.**
  Sampler `MinLOD`/`MaxLOD`/`MipLODBias`/`BorderColor` and captured
  `MaxAnisotropy` are not mapped (filter/address are); front-face is hardcoded
  clockwise and D3D `FrontCounterClockwise` is not captured; scissor is always
  the full RTV; input element slot/classification are ignored and only slot 0,
  per-vertex data is supported. The accepted capture uses filter 20, wrap, cull
  NONE, full viewport/scissor, and slot-0 per-vertex data, so the result is
  unaffected. The new parser correctly rejects non-triangle-list topology,
  non-R16 index buffers, depth writes/tests, non-solid fill and bad viewports;
  reject or document the remaining fields the same way.
- **L4 — there are no unit tests for the new manifest rejection and viewport
  mapping behavior.** The two new tests cover only pixel comparison and JSON
  shape; I verified the rejections and viewport path manually. Add tests for
  topology/index/depth/fill/viewport rejection and for the negative-height
  viewport calculation.
- **L5 — no explicit Vulkan memory barrier between end-of-render-pass and the
  readback copy.** The render pass ends in `TRANSFER_SRC_OPTIMAL` and the copy
  follows immediately (`shader_probe.cpp:1428-1435`). It is validation-clean
  and exact on the RTX 5060, but an explicit barrier/dependency would make the
  readback ordering portable and self-documenting.
- **L6 — shader hashes are only captured through the base `ID3D11Device`
  methods.** `VultraDevice::QueryInterface` forwards `ID3D11Device1/2/3` to the
  real device (`device_wrapper.hpp:1823-1831`), so a game that creates shaders
  through those interfaces bypasses `RememberShaderHash`, and the full-capture
  path would record hash 0 and fail the replay. The 20MTD capture used base
  methods and is unaffected; note the limitation or wrap/forward those
  creation methods too.

## Exact-match meaningfulness and honest limits

The exact match is meaningful for what the captured draw actually exercises:
the VS x/y/w transform and CB2[17] use (confirmed by the UBO control), the
vertex-color fetch and PS color math (confirmed by the expected
`(35,31,32,255)` output), indexed geometry/start/base selection, full-screen
coverage, and the byte-for-byte comparison. The magenta-PS control proves the
render/comparison path observes actual fragment output; the texture control
proves the main PS consumes the captured texture rather than hard-coding the
result; the UBO control proves CB2[17].x is used for the transform.

It is not a general pipeline validation. Because the texture is uniform white
and the effective source alpha is 1.0:

- sampler filtering, address modes, LOD selection and the UV transform cannot
  change the archived output; they are bound but not independently observable;
- the SRC_ALPHA/INV_SRC_ALPHA blend equation is bound but its factors are
  indistinguishable from ONE/ZERO for this draw; the docs now say this;
- Y orientation is indistinguishable on the symmetric full-screen quad (the
  reviewer-only 960x540 viewport test is what independently exercised the
  viewport/Y mapping);
- the captured RTV-before is all zeros and every pixel is overwritten, so
  starting from the captured before-image is implemented but not behaviorally
  distinguished from a black clear.

These limits are now documented in `BENCHMARKS.md` and K-048; the `.txt` needs
the same paragraph. This remains an offline replay of one draw, not in-process
replacement, D3D11 writeback, or a game frame rendered through Vultra.

## Commands run

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\build.ps1 -Configuration Release
.\build\bin\vultra_tests.exe
& 'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe' --test-dir build --output-on-failure -C Release

.\build\bin\vultra_bench.exe --translation-draw-replay --validation `
  --draw-capture-dir "$env:TEMP\vultra-20mtd-draw1-final" `
  --json "$env:TEMP\review-final-main.json"
.\build\bin\vultra_bench.exe --translation-draw-replay --validation `
  --draw-replay-control --draw-capture-dir "$env:TEMP\vultra-20mtd-draw1-final" `
  --json "$env:TEMP\review-final-control.json"
.\build\bin\vultra_bench.exe --translation-draw-replay --validation `
  --draw-replay-perturb-texture --draw-capture-dir "$env:TEMP\vultra-20mtd-draw1-final" `
  --json "$env:TEMP\review-final-texture.json"
.\build\bin\vultra_bench.exe --translation-draw-replay --validation `
  --draw-replay-perturb-ubo --draw-capture-dir "$env:TEMP\vultra-20mtd-draw1-final" `
  --json "$env:TEMP\review-final-ubo.json"

& 'C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\fxc.exe' /nologo /dumpbin `
  "$env:TEMP\vultra-20mtd-draw1-final-shaders\shader_4_vs.dxbc"
& 'C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\fxc.exe' /nologo /dumpbin `
  "$env:TEMP\vultra-20mtd-draw1-final-shaders\shader_5_ps.dxbc"

git ls-files '*.dxbc'
Get-Process | Where-Object { $_.ProcessName -match 'vultra|MinutesTillDawn|20Minute' }
Get-ChildItem 'G:\SteamLibrary\steamapps\common\20MinuteTillDawn' -Force
```

The reviewer vtable probe and the temporary parser/viewport tests were compiled
and run from `%TEMP%\opencode`; no implementation or evidence file was
modified by this review.

## Recommendation

Accept T-091 as an **experimental one-draw immediate-context result**: the
archived main replay and all three controls are genuine, reproducible, and now
honestly scoped. The shader translation, capture contents, comparison,
viewport handling and parser rejection paths check out.

Do not mark deferred-context capture accepted. Fix H1 (per-vtable/per-context
originals) and M2 (complete or explicitly demote the deferred path) before
claiming it, and re-verify M1 cleanup after a fresh capture. If T-091 is
intended to cover deferred contexts as well, keep it open; otherwise split that
work to T-095 and accept only the immediate replay evidence.
