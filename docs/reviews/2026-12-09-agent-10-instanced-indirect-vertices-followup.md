# Agent 10 follow-up review — T-124 non-indexed indirect instanced replay

## Scope

Follow-up review of `64f9c6c` ("Close non-indexed indirect review Lows") and
its evidence refresh `bc2a459` at HEAD `bc2a459`. The tree is clean. The
binaries report `Vultra 0.1.0 (Release, build 2026-12-09T13:20:39Z
64f9c6c25dd9)`; `bc2a459` changes only the 22 archived instanced reports, and
`git diff 64f9c6c..HEAD` contains no source, test or documentation changes
beyond that evidence. This follows
`docs/reviews/2026-12-09-agent-10-instanced-indirect-vertices.md`, which
accepted the non-indexed indirect extension as experimental with four Lows.

The delta under review:

- `src/translate/shader_probe.cpp`: `zero_hash` now requires full-string
  consumption in addition to a zero value.
- `src/include/vultra/translate/shader_probe.hpp`: the public
  `RunCapturedInstancedReplay` comment now mentions all four draw types, the
  16/20-byte argument formats and the per-type overrides.
- `tests/vultra_tests.cpp`: new rejection assertions for missing
  `start_vertex`, nonzero `start_vertex`, `indirect=0` on an indirect capture,
  instance override 0 and `vs=0junk`.
- `TASKS.md`: records the accepted prior review.
- `docs/benchmarks/2026-12-08-instanced-replay-*`: refresh of all 22 instanced
  reports on build `64f9c6c25dd9`, including validation on all three GPUs.

The reviewed feature scope is unchanged: the synthetic immediate-context probe
with six vertices, three instances, one 16-byte non-indexed indirect record at
offset 0 and a 640x360 RGBA8 target. No source code was modified by this
review.

## Verification

### Build, tests and provenance

- Clean tree at `bc2a4597a0832264f273622845782d4d65d8bf5a`.
- `build\bin\vultra_tests.exe` → **109 test(s), 0 failure(s)**, exit 0.
- CTest → **1/1 passed**.
- `vultra_bench --list-gpus` reports build `64f9c6c25dd9`; GPUs 0/1/2 enumerate
  as RTX 5060, RTX 3050 and AMD Radeon(TM) Graphics, all benchmark-usable.
- `git show bc2a459` contains only evidence files; the reviewed source is
  `64f9c6c`.

### Evidence refresh

All 22 archived `2026-12-08-instanced-replay-*.json` reports carry
`Vultra 0.1.0 (Release, build 2026-12-09T13:20:39Z 64f9c6c25dd9)` and have
`validation_requested=true`, `validation_enabled=true` and
`validation_error_count=0`. Checksums and control results are unchanged:

| Report set | Base result | Control result |
|---|---|---|
| Direct | exact `0xb4475d7c25a9e625`, 0/230,400 | instances=2: 43,200 px/max 255; start=1: exact |
| Indexed | exact `0xb4475d7c25a9e625`, 0/230,400 | instances=2: 43,200 px/max 255; start=1: exact |
| Indexed indirect | exact `0xb4475d7c25a9e625`, 0/230,400 | instances=2: 43,200 px/max 255; index=3: 64,800 px/max 255; start=1: exact |
| Non-indexed indirect | exact `0xb4475d7c25a9e625`, 0/230,400 | instances=2: 43,200 px/max 255; vertex=3: 64,800 px/max 255; start=1: exact |

Every control report also has validation enabled with zero errors; this closes
the earlier evidence-hygiene asymmetry where controls were unvalidated.

### Fresh captures and replays

I staged the current `d3d11.dll`, `dxgi.dll` and `d3dcompiler_47.dll` in fresh
directories and captured all four modes with fresh empty
`VULTRA_DRAW_FULL_DIR` values. Every capture exited 0, and all four manifests
are byte-identical to the archived manifests:

- direct: `7A866757F162A4D3CF58CD981479DC0ABE9F87F6783233452BD2D2CA39A2A195`
- indexed: `73F7FBC0FFEC1A434CBDA0B26DEB0C1EC9AA454AE738CC0E57B3376BFECFBE55`
- indexed indirect: `50221EF778A165C8EFFF48CE34E25ACC97D6CC38224F297AC1CEA922DCD2B61B`
- non-indexed indirect: `BAAD8458DA4585052D4E78FBBC5D468EE68252887AE1A4DBC8FCE45F8058B265`

The non-indexed indirect capture still records `vertex_count=6`,
`start_vertex=0`, `instances=3`, `indirect=1`, `indirect_bytes=16`,
`ib_format=0`, `ib_bytes=0`, no `ib.bin`, and a 16-byte
`indirect_args.bin` containing `06 00 00 00 03 00 00 00 00 00 00 00 00 00 00 00`.

Replays used `--translation-instanced-replay --validation`:

| Mode | GPUs | Exit | Outcome | Mismatch | Max delta | Checksum | Validation |
|---|---|---:|---|---:|---:|---|---:|
| DrawInstanced | 5060 / 3050 / AMD | 0 | validated | 0 | 0 | `0xb4475d7c25a9e625` | 0 errors |
| DrawIndexedInstanced | 5060 / 3050 / AMD | 0 | validated | 0 | 0 | `0xb4475d7c25a9e625` | 0 errors |
| DrawIndexedInstancedIndirect | 5060 / 3050 / AMD | 0 | validated | 0 | 0 | `0xb4475d7c25a9e625` | 0 errors |
| DrawInstancedIndirect | 5060 / 3050 / AMD | 0 | validated | 0 | 0 | `0xb4475d7c25a9e625` | 0 errors |

Controls reproduced: instances=2 mismatched 43,200 px/max 255/exit 3 in all
four modes; indexed index-count=3 and non-indexed vertex-count=3 mismatched
64,800 px/max 255/exit 3; start=1 was exact/exit 0 in all four modes. All
control runs reported zero validation errors. No valid direct, indexed,
indexed-indirect or non-indexed-indirect capture regressed.

### Fix-specific verification

| Mutation / input | Exit | Result |
|---|---:|---|
| `vs=0junk` on non-indexed indirect | 2 | `unsupported-instanced-capture`, `synthetic shader pair` |
| `ps=0x0junk` on non-indexed indirect | 2 | `synthetic shader pair` |
| missing `start_vertex` | 2 | `missing required fields` |
| `start_vertex=1` | 2 | `requires exactly six vertices and start_vertex 0` |
| `indirect=0` on an indirect type | 2 | `indirect capture requires indirect=1 and a 16/20-byte argument buffer` |
| direct manifest with `indirect=1` | 2 | `indirect flag does not match the draw type` |
| 8-byte truncated `indirect_args.bin` | 2 | `missing or has the wrong size` |

The `zero_hash` fix is correct: `std::stoull` now receives a consumed count and
requires `consumed == value.size()` before accepting a zero synthetic hash
(`shader_probe.cpp:9573-9582`). Valid hex hashes such as
`vs=0x0000000000000000` still consume fully and replay exactly, so the stricter
parser did not regress the archived manifests. The new tests in
`instanced_replay_rejects_unsupported_capture` cover the instance-override 0
case, missing/nonzero `start_vertex`, `indirect=0` and `vs=0junk`.

### Prior Low disposition

| Prior Low | Status |
|---|---|
| 1. Controls do not uniquely isolate the indirect command | **Open; accepted as residual.** The controls still patch both `indirect_args.bin` and the derived values passed to `RenderSpirv`, so code inspection remains the proof that the `vkCmdDrawIndirect(...,1,16)` branch is selected. The implementation is correct; the design doc still says the controls "prov[e] the indirect path consumes the captured buffer" and should be softened. No new code defect. |
| 2. Missing loader-path unit tests | **Partially closed.** New assertions cover missing/nonzero `start_vertex`, `indirect=0`, instance override 0 and `vs=0junk`. Truncated 8/12-byte arguments and direct `indirect=1` are still not unit-tested; I re-verified both manually (exit 2). Accepted as a residual test-coverage gap. |
| 3. `zero_hash` accepted trailing characters | **Closed.** `vs=0junk` and `ps=0x0junk` now exit 2; full-string consumption is enforced, and valid zero hashes still replay. |
| 4. Public replay comment stale | **Closed in substance** — the comment now names all four draw types, the 16/20-byte formats and the per-type overrides — but the edit left a duplicated stale first line; see new Low 1. |

### Documentation

`TASKS.md` records the prior accepted review. The refreshed evidence is
consistent with build `64f9c6c`, all 22 reports are validation-enabled with zero
errors, and the exact checksums/control counts are unchanged. The remaining
scope limitations (multiple indirect records, arbitrary arguments,
per-instance data, real-game draws, offset 0 only, deferred context) remain
documented in `docs/INSTANCED_REPLAY.md`, K-059 and the related status docs.

## Findings

### Critical

None.

### High

None.

### Medium

None. The `zero_hash` fix is correct, the new tests pass, the comment update is
substantively complete, and fresh replays of all four modes are exact on all
three GPUs with zero validation errors. No valid capture regressed.

### Low

1. **The updated public comment retains a duplicated stale first line.**
   `src/include/vultra/translate/shader_probe.hpp:314` still starts with
   `// Replays the synthetic DrawInstanced probe (six vertices, three instances by`
   immediately before the new comment at `:315`. The block now reads
   ungrammatically and duplicates the opening. Also, the new text says
   `instance_override/start_override` "act as mismatch controls"; `start_override`
   is an equivalence control, not a mismatch control. Delete the leftover line
   and describe `start_override` as an equivalence/first-instance control.
   Documentation-only; no behavior change. New in `64f9c6c`.

2. **Residual test-coverage gap for truncated args and direct `indirect=1`.**
   The new tests close most of the prior Low 2, but not truncated 8/12-byte
   `indirect_args.bin` or a direct capture with `indirect=1`. Both fail closed
   (exit 2) in manual reruns. Low; add them to the existing rejection test when
   convenient.

3. **Prior Low 1 remains an accepted evidence-strength residual.** The
   instances/vertex-count/start controls patch both the argument buffer and the
   derived values, so they do not distinguish `vkCmdDrawIndirect` from a direct
   `vkCmdDraw`; the command selection is established by code inspection
   (`shader_probe.cpp:580-587`). This does not affect correctness. The design
   doc's "proving" wording remains; soften it or add a test that mutates only
   the argument file after loader validation.

Residual accepted risks from the prior review remain unchanged: the shared
`RenderSpirv` dummy vertex buffer, `rtv_before.bin` size-only validation with a
black clear, offset-0-only captures, and capability-dependent nonzero
`StartInstance`. None affects the documented synthetic result.

## Decision

The delta is **clean for acceptance**. The four prior Lows are closed or
explicitly accepted as residual: Low 3 is fully closed, Low 4 is closed in
substance with the new cosmetic comment defect noted above, Low 2 is closed for
the cases it added with the remaining truncation/direct-flag tests accepted as
a low coverage gap, and Low 1 remains an accepted evidence-strength residual
with no implementation defect.

The non-indexed indirect extension remains **accepted as experimental** for the
documented synthetic scope: immediate context, six vertices, one 16-byte
`DrawInstancedIndirect` record `{6,3,0,0}` at offset 0, three instances,
640x360 RGBA8, no VB/IB, constant buffer, texture, depth, blending or MSAA.
Fresh captures are byte-identical to the archived manifests; all four modes
replay exactly `0xb4475d7c25a9e625` with 0/230,400 mismatches and zero
validation errors on the RTX 5060, RTX 3050 and AMD iGPU; the controls and
`zero_hash` rejection behave as claimed. No Critical, High or Medium findings
were introduced. Multiple argument records, arbitrary arguments, per-instance
data, real-game draws and deferred-context capture remain open. TASKS should
link this follow-up alongside the prior review and the new comment Low.
