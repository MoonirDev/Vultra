# Agent 10 follow-up review — T-124 instanced replay fixes

## Scope

Follow-up verification of commit `e8e05fe` ("Fix instanced StartInstance
semantics (T-124 review)"), its review commit `d409cbb`, and the refreshed
evidence commit `4ec448b` at HEAD `4ec448b`. The reviewed binaries report
`Vultra 0.1.0 (Release, build 2026-12-08T23:23:02Z d409cbbd6e7c)`; the tree is
clean and the suite reports 107 tests.

This follow-up targets the findings in
`docs/reviews/2026-12-08-agent-10-instanced-replay.md`:

- the Medium nonzero-`start_instance` / `SV_InstanceID` mapping issue;
- the Low loader state-pinning, validation-count, filter parsing, report
  metadata, test-coverage, `PROJECT_STATE` corruption and `RenderSpirv` buffer
  residuals.

The scope is still the synthetic, non-indexed, immediate-context
`DrawInstanced(6,3,0,0)` probe on a 640x360 RGBA8 target. It is not a
real-game, indexed, indirect or per-instance-buffer replay. No source code was
modified; reproduction used disposable `%TEMP%` directories.

## Verification

### Tree, commits and provenance

- `git status --short` is empty; HEAD is `4ec448b` ("Refresh instanced replay
  evidence after semantics fix").
- `git show e8e05fe` changes the shader to use a zero-based instance index,
  adds the loader state pins, adds `validation_error_count` plumbing, checks
  the `VULTRA_DRAW_FULL_MIN_INSTANCES` end pointer, adds the unsupported-capture
  test, and repairs `PROJECT_STATE.md`. `d409cbb` records the prior review;
  `4ec448b` refreshes the evidence reports and renames the start control.
- `build\bin\vultra_bench.exe --list-gpus` prints
  `build 2026-12-08T23:23:02Z d409cbbd6e7c`, matching the archived report build.
  GPUs 0/1/2 are RTX 5060, RTX 3050 and AMD Radeon(TM) Graphics, all usable.
- `build\bin\vultra_tests.exe` → **107 test(s), 0 failure(s)**, exit 0.

### Shader mapping and validation

`shaders/instanced_probe.vert:4-6,14` now declares a `uint baseInstance` push
constant and computes:

```glsl
const uint instance = gl_InstanceIndex - pc.baseInstance;
```

`RenderSpirv` creates a 4-byte vertex-stage push-constant range
(`shader_probe.cpp:381-390`), sets `base_instance = first_instance` and calls
`vkCmdPushConstants` before `vkCmdDraw(..., first_instance)` (`:529-533`). This
matches D3D11's zero-based `SV_InstanceID` for a nonzero `StartInstance` when
there are no per-instance inputs.

I verified this with validation enabled on all three GPUs:

- `--instanced-replay-start 1` on the start=0 capture: exit 0,
  `instanced-replay-validated`, 0 mismatches, checksum
  `0xb4475d7c25a9e625`, `start_instance=1`, on RTX 5060/3050/AMD.
- A copy of the capture manifest changed to `start_instance=1`, with the same
  zero-based reference image: exit 0, 0 mismatches, same checksum, validation
  enabled on GPU 0.
- A fabricated `start_instance=0xFFFFFFFF` manifest also validates exactly;
  the unsigned subtraction wraps consistently for this input. This is an edge
  case, not a claim of general nonzero per-instance-data support.

No validation-layer `VUID`/`Validation Error` text was observed in the exact
and equivalence runs.
The Medium mapping issue is functionally closed for the synthetic probe.

### Fresh capture

I staged `d3d11.dll`/`dxgi.dll` through `scripts\run-with-proxies.ps1` and ran
`vultra_d3d11_app.exe --instanced` with a fresh `VULTRA_DRAW_FULL_DIR`.

- `VULTRA_DRAW_FULL_MIN_INSTANCES=4`: no manifest (draw filtered); the app's
  direct `instanced.bin` was still written.
- `VULTRA_DRAW_FULL_MIN_INSTANCES=2x`: no manifest (invalid suffix rejected by
  the new end-pointer check); the app still wrote its direct output.
- `VULTRA_DRAW_FULL_MIN_INSTANCES=2`: captured manifest is **byte-identical**
  to `docs/benchmarks/2026-12-08-instanced-replay-manifest.txt` (SHA-256
  `88A8773C05B6269F21AEE3BE82BC34CF2ED27BF924759497FDBC4B131FB9B066`).
  It records `type=DrawInstanced`, `vertex_count=6`, `instances=3`,
  `start_instance=0`, 640x360, format 28, samples 1, `rtv_count=1`, no
  VB/IB/texture, depth 0, blend 0, scissor 0, full viewport, cull 1/fill 3.
- Captured `rtv_after.bin` FNV-1a is `0xb4475d7c25a9e625`; its SHA-256 is
  `0962150A709FC94FEC525345055C80B28E22EDE282D15A3B10F327035C5082D0`,
  identical to the app's direct `instanced.bin`. `rtv_before.bin` is uniformly
  black (`00 00 00 FF`).

### Replay and controls

All replay commands used `--validation` unless noted:

| GPU / run | Exit | Outcome | Mismatched | Max delta | Checksum |
|---|---:|---|---:|---:|---|
| RTX 5060, start=0 | 0 | `instanced-replay-validated` | 0 | 0 | `0xb4475d7c25a9e625` |
| RTX 3050, start=0 | 0 | `instanced-replay-validated` | 0 | 0 | `0xb4475d7c25a9e625` |
| AMD iGPU, start=0 | 0 | `instanced-replay-validated` | 0 | 0 | `0xb4475d7c25a9e625` |
| RTX 5060, start=1 override | 0 | `instanced-replay-validated` | 0 | 0 | `0xb4475d7c25a9e625` |
| RTX 3050, start=1 override | 0 | `instanced-replay-validated` | 0 | 0 | `0xb4475d7c25a9e625` |
| AMD iGPU, start=1 override | 0 | `instanced-replay-validated` | 0 | 0 | `0xb4475d7c25a9e625` |
| RTX 5060, instances=2 | 3 | `instanced-replay-mismatch` | 43,200 | 255 | `0x03d27ef23d6d19a5` |
| RTX 3050, instances=2 | 3 | `instanced-replay-mismatch` | 43,200 | 255 | `0x03d27ef23d6d19a5` |
| AMD iGPU, instances=2 | 3 | `instanced-replay-mismatch` | 43,200 | 255 | `0x03d27ef23d6d19a5` |

The start=1 equivalence result is the important change: the previous
56,160-pixel mismatch is gone, and the zero-based reference is reproduced
exactly. The instance-count control remains a real mismatch.

### Pinned state rejection

The new loader checks (`shader_probe.cpp:9414-9465`) reject mismatched
`rtv_samples`, `rtv_count`, depth, blend, topology, scissor, VB/IB bytes,
input elements, texture, cull, fill and viewport, plus the existing type,
format, six-vertex and 640x360 checks. I copied the valid capture and changed
each field in turn:

| Mutation | Exit | Outcome |
|---|---:|---|
| `type=DrawIndexedInstanced` | 2 | `unsupported-instanced-capture` |
| `instances=0` | 2 | `unsupported-instanced-capture` |
| `rtv_format=29` | 2 | `unsupported-instanced-capture` |
| `rtv_samples=2` | 2 | `unsupported-instanced-capture` |
| `rtv_count=2` | 2 | `unsupported-instanced-capture` |
| `depth=1` | 2 | `unsupported-instanced-capture` |
| `blend=1` | 2 | `unsupported-instanced-capture` |
| `topology=5` | 2 | `unsupported-instanced-capture` |
| `scissor=1` | 2 | `unsupported-instanced-capture` |
| `vb_bytes=4` | 2 | `unsupported-instanced-capture` |
| `ib_bytes=4` | 2 | `unsupported-instanced-capture` |
| `input_elements=1` | 2 | `unsupported-instanced-capture` |
| `texture_ok=1` | 2 | `unsupported-instanced-capture` |
| `cull=0` | 2 | `unsupported-instanced-capture` |
| `fill=1` | 2 | `unsupported-instanced-capture` |
| `viewport=0,0,320x180` | 2 | `unsupported-instanced-capture` |
| `rtv_width/height=320x180` | 2 | `unsupported-instanced-capture` |

The new unit test `instanced_replay_rejects_unsupported_capture`
(`tests/vultra_tests.cpp:1183-1218`) covers the wrong-type, zero-instance and
missing-state-field paths. It does not cover the fully populated wrong-value
paths above, but those are code-verified and they reject correctly.

## Findings

### Critical

None.

### High

None.

### Medium

None. The previous Medium is **closed** for the synthetic probe: the shader
now computes a zero-based instance index by subtracting the push-constant
base, and both the `--instanced-replay-start 1` override and a captured
`start_instance=1` manifest replay exactly under validation. The docs now
describe start=1 as an equivalence control and explicitly limit nonzero
`StartInstance` support to the no-per-instance-input case
(`docs/INSTANCED_REPLAY.md:42-58,82-83`).

### Low residuals

**L1 — `VULTRA_DRAW_FULL_MIN_INSTANCES` end-pointer check is fixed, but the
16-wchar buffer length is still unchecked.** The new code rejects trailing
characters and empty values (`device_wrapper.hpp:1263-1269`), which I verified
with `2x`. It still reads into `wchar_t[16]` without checking the
`GetEnvironmentVariableW` return value against the buffer size. A value of 16
or more characters can leave the buffer without a terminating NUL (the API
documents the buffer as undefined when too small), so `wcstoul` can read past
it. Add the same `length >= 16` rejection used by the older filters. Also, the
filter still applies only to instanced draws; a plain `Draw` with
`instance_count=1` bypasses `MIN_INSTANCES=2` (verified: the plain `Draw(3,0)`
capture still succeeded).

**L2 — `validation_error_count` is still recorded too early.** The fix adds
the field to `VulkanRenderResult` and copies it into the instanced report
(`shader_probe.cpp:179,214,9516`), but the count is read immediately after
instance creation and before GPU enumeration, device/pipeline creation, the
draw and the fence wait (`:214`); there is no later read before `destroy()` at
`:589`. It therefore cannot reflect render-time validation errors and will
normally stay 0. The archived reports' `validation_error_count: 0` is not
substantiated by this plumbing. Move the read to just before `destroy()` (and
to the error-return paths) or drop the field from the acceptance claim. The
independent runs did emit no validation-layer error text, but that is separate
from the stale counter.

**L3 — the probe-state pins are substantially closed, with a few remaining
unpinned fields.** The loader now pins the documented dimensions, samples,
RTV count, depth, blend, topology, scissor, VB/IB bytes, input elements,
texture, cull, fill and full-target viewport. I verified that changing any of
those rejects with exit 2. It still does not pin `rtv_ok`, sample mask, write
mask, stencil state, `index_count`, the zero shader hashes, or `rtv_before.bin`
(the file is never read). Copies with `rtv_ok=0`, `sample_mask=0`,
`write_mask=0`, `stencil=1`, `vs=0x1`, `index_count=1`, or with
`rtv_before.bin` deleted all still return `instanced-replay-validated` exit 0.
The shader-hash gap is documented (`docs/INSTANCED_REPLAY.md:86`), and most of
the others are benign for this probe, but `rtv_ok=0` and a missing before
image are consistency loopholes. Pin them or explicitly document the accepted
subset.

**L4 — report metadata is improved but not complete.** `format` and
`rtv_samples` are now populated (`shader_probe.cpp:9463-9464`), and the loader
enforces 640x360. `result.draw_type = "DrawInstanced"` is still assigned
before the manifest type check (`:9368`), so a `DrawIndexedInstanced` manifest
is reported as `draw_type=DrawInstanced` (verified). Captured `instances > 1024`
still returns `instanced-replay-failed` rather than unsupported, and captured
`start_instance` remains unbounded (the shader handles it, but there is no
up-front validation). The report's `viewport_x/y/width/height` fields also
remain 0/0/0x0 even though the loader parses and pins the viewport; the JSON
should carry 0/0/640x360. Separately, `BENCHMARKS.md:2414-2415` and
`TASKS.md:132` still use the shorthand "with `gl_InstanceIndex`" while
`docs/INSTANCED_REPLAY.md:42-49` explains the push-constant subtraction; this
is minor doc polish.

**L5 — test coverage is improved but still incomplete.** The new test covers
type, zero instances and missing state fields; there is no unit test for a
fully populated manifest with a wrong state value, for the new
`MIN_INSTANCES` parsing, or for the start-equivalence path. My external
mutation runs cover the state values, but the repository test remains a
smoke/shape test.

**L6 — `PROJECT_STATE.md` control bytes are fixed.** I verified zero `0x00`
and zero `0x0B` bytes in the current file; the T-124 row now reads
`` `vkCmdDraw(6,3,0,0)` `` and `` `0xb4475d7c25a9e625` `` normally. The
previous file was treated as binary; the repaired blob is `d400929...` in the
current tree. This Low is closed.

**L7 — `RenderSpirv` still draws six vertices against its three-vertex
default buffer.** The instanced call passes `uniform_data={}`, so
`RenderSpirv` builds the default 3-vertex/36-byte buffer
(`shader_probe.cpp:257,280-282`) and still declares vertex binding 0/attribute
0 (`:397-408`) while `vkCmdDraw` requests six vertices (`:533`). The probe
shader consumes no vertex inputs, so no fetch occurs and no validation error
text was observed, but a future input or stricter implementation would be out
of bounds. Size the buffer from `vertex_count` or zero the vertex-input state
for the instanced path. This Low is unchanged.

**L8 — evidence validation coverage is still asymmetric.** The archived RTX
5060 report requested validation; the RTX 3050 and AMD reports do not
(`validation_requested=false` in
`docs/benchmarks/2026-12-08-instanced-replay-3050.json` and `-amd.json`, and
the start-equivalence report). I re-ran the base and start=1 paths on all three
GPUs with `--validation` and no debug error text appeared, but the archived
evidence alone does not demonstrate validation for those two GPUs. This is an
evidence-completeness residual, not a code defect.

## Decision

**Accept as experimental** for the synthetic non-indexed
`DrawInstanced(6,3,0,0)` probe, including nonzero `StartInstance` values that
have no per-instance vertex inputs. The Medium finding is closed: the
zero-based instance shader, the push-constant plumbing and the start=1
equivalence control are exact on RTX 5060, RTX 3050 and the AMD iGPU under
validation, and the instance-count control still fails as intended.

The remaining Low residuals do not invalidate the evidence, but they should
be fixed before this path is promoted as a validation gate or extended to real
captures. The two most concrete are L2 (the validation counter is read before
the work it is supposed to measure) and L3 (unpinned `rtv_ok`/sample-mask/
write-mask/stencil/hash/before-image state). L1's long-value length check, L4's
early `draw_type` assignment, L5's wrong-state tests, L7's vertex-buffer size
and L8's validation-enabled 3050/AMD reports are cheap follow-ups.
