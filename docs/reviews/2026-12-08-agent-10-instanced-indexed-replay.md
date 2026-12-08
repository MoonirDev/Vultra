# Agent 10 review — T-124 indexed instanced replay

## Scope

Independent review of commit `371a50c` ("Add indexed instanced draw replay
(T-124 indexed)") and its evidence commit `e52d725`, at HEAD `e52d725`. The
binaries report `Vultra 0.1.0 (Release, build 2026-12-08T23:43:38Z
371a50c7a929)`; the tree is clean and the suite reports 107 tests.

Reviewed:

- `src/apps/d3d11_test_app.cpp`: `--instanced-indexed`, the R16 index buffer and
  `DrawIndexedInstanced(6,3,0,0,0)`.
- `src/translate/shader_probe.cpp/.hpp`: `RenderSpirv` optional index buffer
  and `vkCmdDrawIndexed`, the indexed loader path, index-field/report handling.
- `src/translate/device_wrapper.hpp`: indexed-instanced manifest capture.
- `docs/INSTANCED_REPLAY.md`, BENCHMARKS, TASKS, CHANGELOG, PROJECT_STATE,
  GOAL_STATUS and KNOWN_ISSUES K-059.
- `docs/benchmarks/2026-12-08-instanced-replay-indexed-*` plus the refreshed
  non-indexed evidence.

Scope is still the synthetic six-vertex, three-instance probe. The indexed mode
uses six `R16_UINT` indices (12-byte `ib.bin`), no vertex buffer, a 640x360
RGBA8 target and zero-based `SV_InstanceID`. It is not arbitrary index-buffer
translation, indirect drawing or real-game instancing. No source code was
modified.

## Verification

### Build and tests

- `git status --short` is empty at HEAD; the build string is
  `371a50c7a929`, matching every archived indexed and refreshed non-indexed
  report.
- `build\bin\vultra_tests.exe` → **107 test(s), 0 failure(s)**, exit 0.
- GPUs 0/1/2 enumerate as RTX 5060, RTX 3050 and AMD Radeon(TM) Graphics, all
  benchmark-usable.

### Indexed capture

Fresh staged-proxy runs of `vultra_d3d11_app --instanced-indexed` and
`--instanced`, with `VULTRA_DRAW_FULL_MIN_INSTANCES=2`, produced:

- indexed manifest byte-identical to
  `docs/benchmarks/2026-12-08-instanced-replay-indexed-manifest.txt`
  (SHA-256 `52A16F91...`): `type=DrawIndexedInstanced`, `index_count=6`,
  `start_index=0`, `base_vertex=0`, `vertex_count=0`, `ib_format=57`,
  `ib_bytes=12`, `vb_bytes=0`, `instances=3`, `start_instance=0`, 640x360;
- non-indexed manifest byte-identical to the archived
  `2026-12-08-instanced-replay-manifest.txt` (SHA-256 `88A8773C...`);
- `ib.bin` is 12 bytes containing six little-endian R16 indices `0,1,2,3,4,5`;
- both `rtv_after.bin` files are 921,600 bytes with FNV-1a
  `0xb4475d7c25a9e625`, and both match the app's direct `instanced.bin` by
  SHA-256.

The capture path records the bound index buffer via `IAGetIndexBuffer`, its
format/offset and `ib.bin` (`device_wrapper.hpp:1318-1325`); the immediate
`DrawIndexedInstanced` hook passes the indexed/instance flags
(`:2364-2381`), and the manifest writes `type=DrawIndexedInstanced` with the
instance fields. There is no vertex buffer or input layout in the synthetic
indexed draw.

### Replay

Both modes replay exactly on all three GPUs with `--validation`:

| Mode | GPU | Exit | Outcome | Mismatch | Max delta | Checksum |
|---|---|---:|---|---:|---:|---|
| DrawInstanced | RTX 5060 | 0 | validated | 0 | 0 | `0xb4475d7c25a9e625` |
| DrawInstanced | RTX 3050 | 0 | validated | 0 | 0 | `0xb4475d7c25a9e625` |
| DrawInstanced | AMD iGPU | 0 | validated | 0 | 0 | `0xb4475d7c25a9e625` |
| DrawIndexedInstanced | RTX 5060 | 0 | validated | 0 | 0 | `0xb4475d7c25a9e625` |
| DrawIndexedInstanced | RTX 3050 | 0 | validated | 0 | 0 | `0xb4475d7c25a9e625` |
| DrawIndexedInstanced | AMD iGPU | 0 | validated | 0 | 0 | `0xb4475d7c25a9e625` |

Controls on both modes (independently repeated on GPUs 0/1/2):
`--instanced-replay-instances 2` → exit 3, 43,200 pixels/max 255;
`--instanced-replay-start 1` → exit 0, 0 mismatches, exact checksum. The
non-indexed evidence refresh still matches the former result. No
validation-layer `VUID`/`Validation Error` text was observed in the
validation-enabled runs.

### Index-buffer handling, cleanup and safety

- `RenderSpirv` appends `index_data/index_count/start_index/base_vertex` after
  the existing parameters with defaults (`shader_probe.cpp:188-197`), so the
  non-indexed callers at `:4153` and `:4542` are unchanged. The refreshed
  non-indexed evidence is exact.
- The index buffer is created with `VK_BUFFER_USAGE_INDEX_BUFFER_BIT`, mapped
  and filled from the captured bytes (`:290-315`), bound with
  `VK_INDEX_TYPE_UINT16` and drawn with
  `vkCmdDrawIndexed(index_count, instance_count, start_index, base_vertex,
  first_instance)` (`:550-558`). Parameter order is correct.
- The creation-failure path destroys the index allocation explicitly
  (`:298-310`); every later failure path calls the `destroy()` lambda, which
  also destroys `index_buffer` (`:317-338`). I found no leaked or double-freed
  index allocation. The host-coherent upload follows the existing
  vertex/uniform-buffer pattern; validation was clean.
- The loader uses the constant `ib.bin` name (no manifest-provided path),
  rejects missing/truncated files, pins `ib_format=57`,
  `ib_bytes=index_count*2=12`, `index_count=6`, `start_index=0`,
  `base_vertex=0` and `vb_bytes=0` (`shader_probe.cpp:9508-9533,9585-9593`).
  Mutations to `ib_format=58`, a 10-byte `ib.bin`, `start_index=1`,
  `base_vertex=1` or `index_count=5` all reject with exit 2.
- The report records `draw_type`, `index_count`, `start_index` and `base_vertex`;
  the archived indexed reports show `DrawIndexedInstanced`, 6, 0, 0.

### App and manifest

`RunInstancedProbe` creates a 12-byte immutable `D3D11_BIND_INDEX_BUFFER`,
binds it as `DXGI_FORMAT_R16_UINT` and calls
`DrawIndexedInstanced(6,3,0,0,0)`
(`d3d11_test_app.cpp:346-431`). `--instanced-indexed` selects that path
(`:468-471,589-591`). The index buffer is released on all returns. The capture
manifest contains no vertex-buffer bytes or input layout, as expected.

### Documentation and evidence

`docs/INSTANCED_REPLAY.md` now describes both synthetic draws, the R16/indexed
limits, `vkCmdDrawIndexed`, and the remaining gaps (arbitrary index buffers,
R32, per-instance data, step rates, indirect, real-game, deferred). K-059,
BENCHMARKS, CHANGELOG, PROJECT_STATE and GOAL_STATUS agree. The evidence reports
carry build `371a50c7a929`, exact checksums and the indexed controls. The
archived RTX 3050/AMD reports still set `validation_requested=false`; my
independent validation reruns were exact and emitted no layer errors.

## Findings

### Critical

None.

### High

None.

### Medium

None. The indexed path uses the captured 12-byte R16 buffer, draws with
`vkCmdDrawIndexed`, preserves the non-indexed path, and is exact on all three
GPUs with the expected controls.

### Low

1. **Index contents are not validated.** The loader pins index count, format
   and byte size, but not the six values. I replaced `ib.bin` with
   `6,7,8,9,10,11`, `12,13,14,15,16,17`, or reversed `5..0`; all still return
   `instanced-replay-validated`, exit 0, and the exact checksum, because the
   probe shader uses `gl_VertexIndex % 6` and has no vertex fetch. An all-zero
   IB does mismatch (so the buffer is used), but the loader cannot distinguish
   the documented indices `0..5` from out-of-range values. Validate the six
   indices (or a hash) if the synthetic state is meant to be fail-closed.
2. **No indexed unit coverage.** The suite remains 107 tests; the new indexed
   branch, R16 size/format pins, start/base rejection and indexed report fields
   have no repository test. The existing
   `instanced_replay_rejects_unsupported_capture` is non-indexed and does not
   exercise `ib.bin`.
3. **TASKS/ARCHITECTURE are stale.** `TASKS.md:162` still lists only a
   "synthetic non-indexed instanced replay" under T-094, and
   `ARCHITECTURE.md:357` still treats instanced captures as future work while
   `ARCHITECTURE.md:476-477` describes only `DrawInstanced`/`gl_InstanceIndex`.
   These should mention the indexed R16 mode or explicitly limit the statement.
4. **Archived validation coverage is asymmetric.** The 5060 indexed report
   requested validation; the 3050/AMD reports did not. My reruns with
   `--validation` were exact with no error text, but the archived evidence alone
   does not show validation for those two GPUs.
5. **The legacy vertex-buffer dummy remains.** `RenderSpirv` still binds a
   3-vertex/36-byte dummy vertex buffer while indexed draws request six indices
   (`shader_probe.cpp:261-315,540,553-554`). The probe shader consumes no vertex
   inputs, so no fetch occurs and validation is clean; a future attribute-reading
   shader or stricter implementation would read beyond that buffer. This is the
   same latent item carried from the non-indexed review.

## Decision

**Accept as experimental** for the synthetic six-vertex, six-R16-index,
three-instance scope. The indexed capture/replay is byte-exact on RTX 5060,
RTX 3050 and the AMD iGPU, the instance-count control fails as intended, the
start=1 equivalence control passes, and the non-indexed path remains exact. The
Low residuals are validation strength, test coverage and documentation polish;
they do not block acceptance of this synthetic probe. Arbitrary index buffers,
R32 indices, indirect draws, per-instance data and real-game instancing remain
open as the docs state.
