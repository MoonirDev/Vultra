# Agent 10 final closure review — T-124 instanced replay residual Lows

## Scope

Closure check for `94bd959` ("Harden instanced replay loader and validation
reporting (T-124 follow-up)"), its review commit `62b03ca`, and the refreshed
evidence commit `22a8ee9` at HEAD `22a8ee9`. The tree is clean and the binaries
report `Vultra 0.1.0 (Release, build 2026-12-08T23:32:51Z 62b03ca71e81)`.

This is still the synthetic, non-indexed, immediate-context
`DrawInstanced(6,3,0,0)` probe on a 640x360 RGBA8 target. No source code was
modified.

## Verification

### Commit and build

- `git show 94bd959` confirms:
  - `RenderSpirv` reads `validation_error_count` after rendering, just before
    returning (`shader_probe.cpp:589-591`), in addition to the early snapshot.
  - `VULTRA_DRAW_FULL_MIN_INSTANCES` now rejects `GetEnvironmentVariableW`
    lengths of 16 or more before parsing and keeps the end-pointer check
    (`device_wrapper.hpp:1263-1273`).
  - the instanced loader parses and pins `rtv_ok=1`, `write_mask=15`,
    `stencil=0`, `sample_mask=0xFFFFFFFF`, zero `vs`/`ps` hashes, the exact
    viewport and a correctly sized `rtv_before.bin`
    (`shader_probe.cpp:9427-9489,9520-9526`).
  - `format`, `rtv_samples` and the viewport fields are copied into the report
    (`:9487-9492`).
- `build\bin\vultra_tests.exe` → **107 test(s), 0 failure(s)**, exit 0.
- `vultra_bench --list-gpus` prints build `62b03ca71e81`; evidence reports
  carry the same build string.

### Replay and controls

One validation replay on the fresh synthetic capture (GPU 0) produced:

```
exit=0 outcome=instanced-replay-validated mismatch=0 max=0
reference/rendered=0xb4475d7c25a9e625
format=R8G8B8A8_UNORM rtv_samples=1 viewport=0,0,640x360
validation_requested/enabled=true/true validation_error_count=0
```

A start=1 override still validates exactly (exit 0, 0 mismatches,
`start_instance=1`, same checksum). The instances=2 control still mismatches
43,200 pixels/max delta 255 and exits 3. The archived manifest is byte-identical
to the fresh capture (SHA-256 `88A8773C...`), and the archived reports carry the
same build and checksum.

### Hardened loader

I mutated copies of the valid capture and confirmed:

| Mutation | Exit | Outcome |
|---|---:|---|
| `rtv_ok=0` | 2 | `unsupported-instanced-capture` |
| `write_mask=0` | 2 | `unsupported-instanced-capture` |
| `stencil=1` | 2 | `unsupported-instanced-capture` |
| `sample_mask=0` | 2 | `unsupported-instanced-capture` |
| `vs=0x1` | 2 | `unsupported-instanced-capture` |
| missing `rtv_before.bin` | 2 | `unsupported-instanced-capture` |

Overlong and suffixed `VULTRA_DRAW_FULL_MIN_INSTANCES` values (`30` digits,
`2x`) produced no capture; the valid `MIN_INSTANCES=2` capture succeeded. The
previously fixed type/state/dimension pins still reject with exit 2.

## Findings

No Critical, High or Medium findings. The specific residual Lows claimed in
this commit are closed: validation counting is now taken after rendering,
`MIN_INSTANCES` is length-safe, and the listed loader fields, before-image
presence and viewport metadata are pinned/reported.

Residual non-blocking items:

- `docs/INSTANCED_REPLAY.md:35,86` and KNOWN_ISSUES K-059
  (`KNOWN_ISSUES.md:588`) still describe the shader hashes as not required or
  not pinned, but the loader now requires both synthetic hashes to be zero
  (`shader_probe.cpp:9451-9464`). Update those statements.
- `result.draw_type` is still assigned before the manifest type check
  (`shader_probe.cpp:9368`), so an unsupported indexed-instanced manifest is
  reported as `DrawInstanced`. Captured `instances > 1024` still reports
  `instanced-replay-failed` rather than unsupported.
- The loader requires a correctly sized `rtv_before.bin` but does not check
  that it is the expected black clear; the synthetic replay clears black
  instead of uploading the before image.
- The new test still covers only wrong-type, zero-instance and missing-state
  paths; fully populated wrong-state values, `MIN_INSTANCES` parsing and the
  start-equivalence path have no repository unit tests.
- `RenderSpirv` still draws six vertices against the default three-vertex
  buffer; safe only because the probe shader consumes no vertex inputs.
- The archived RTX 3050/AMD reports still do not request validation; my
  validation replay on GPU 0 is clean, but the archived evidence does not
  demonstrate validation for those two GPUs.

## Decision

**Accept as experimental.** The Medium and the addressed residual Lows are
closed for the documented synthetic scope, and the fresh validation replay
reproduces the exact checksum and control behavior. The remaining items are
documentation and polish; they do not block acceptance of the synthetic
probe. The stale shader-hash statements in `docs/INSTANCED_REPLAY.md` and
`KNOWN_ISSUES.md` should be corrected in the next docs commit.
