# Instanced draw capture and replay (T-124)

Status: experimental synthetic probes. Not a real-game instanced draw. The
indexed and non-indexed indirect paths exercise a captured argument buffer,
but only for the synthetic probes.

## Scope

The probe validates that D3D11 `DrawInstanced`, `DrawIndexedInstanced`,
`DrawIndexedInstancedIndirect` and `DrawInstancedIndirect` calls with a vertex
shader using `SV_InstanceID` can be captured through the proxy and reproduced
through Vulkan with a zero-based instance index and a matching draw range.

Synthetic draws:

- `vultra_d3d11_app --instanced`: 6 vertices, 3 instances, no VB/IB;
- `vultra_d3d11_app --instanced-indexed`: 6 R16 indices into the same six
  vertices, 3 instances, no vertex buffer;
- `vultra_d3d11_app --instanced-indirect`: the same six indices plus a 20-byte
  `D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS` buffer `{6, 3, 0, 0, 0}` and
  `DrawIndexedInstancedIndirect`;
- `vultra_d3d11_app --instanced-indirect-vertices`: a 16-byte argument buffer
  `{6, 3, 0, 0}` and `DrawInstancedIndirect`, no index buffer;
- all use `start_instance = 0`, a 640x360 `R8G8B8A8_UNORM` target cleared to
  black, no constant buffer, texture, depth or blend, and flat red/green/blue
  instance colors.

## Capture

The immediate-context `DrawInstanced`, `DrawIndexedInstanced`,
`DrawIndexedInstancedIndirect` and `DrawInstancedIndirect` hooks call
`BeginFullDrawCapture`/`EndFullDrawCapture`. For indirect calls the hook reads
the first 20 (indexed) or 16 (non-indexed) bytes of the argument buffer into
`indirect_args.bin` and derives `index_count`/`vertex_count`, `instances`,
`start_index`/`start_vertex`, `base_vertex` and `start_instance` from it. The
full-draw manifest adds:

```
type=DrawInstanced|DrawIndexedInstanced|DrawIndexedInstancedIndirect|DrawInstancedIndirect
vertex_count=...
index_count=...
instances=...
start_instance=...
indirect=0|1
indirect_bytes=0|16|20
```

`VULTRA_DRAW_FULL_MIN_INSTANCES=<n>` filters out draws below the requested
instance count; for indirect draws the filter uses the count read from the
argument buffer, not the hook's placeholder count. The existing
`VULTRA_DRAW_FULL_INDEX` still selects the draw ordinal. Shader hashes are
captured as zero and the loader requires both to be zero for this synthetic
path; it does not pin real shader hashes.

Use a fresh empty `VULTRA_DRAW_FULL_DIR` for each capture: a filtered or
rejected attempt does not delete artifacts left by an earlier capture in the
same directory, and the loader reads the manifest that is present.

## Replay

`vultra_bench --translation-instanced-replay --draw-capture-dir <dir>` reads the
manifest and accepts `type=DrawInstanced`, `DrawIndexedInstanced`,
`DrawIndexedInstancedIndirect` or `DrawInstancedIndirect`. It requires a 640x360
RGBA8 target and `instances >= 1`, and pins no depth/blend/MSAA/VB/texture/
scissor. The non-indexed paths require six vertices and `start_vertex = 0`; the
indexed paths require six `R16_UINT` indices and an `ib.bin` of the recorded
size. The loader also requires the synthetic indices to be exactly `0..5`.

For an indirect capture the loader reads `indirect_args.bin`, requires exactly
16 (non-indexed) or 20 (indexed) bytes, and verifies that the argument words
match the manifest. It then uploads the buffer and uses:

```
D3D11:  DrawInstanced(vertex_count, instance_count, 0, start_instance)
Vulkan: vkCmdDraw(vertex_count, instance_count, 0, start_instance)

D3D11:  DrawIndexedInstanced(index_count, instance_count, 0, 0, start_instance)
Vulkan: vkCmdDrawIndexed(index_count, instance_count, 0, 0, start_instance)

D3D11:  DrawIndexedInstancedIndirect(args, 0)
        args = {index_count, instance_count, 0, 0, start_instance}
Vulkan: vkCmdDrawIndexedIndirect(args_buffer, 0, 1, 20)

D3D11:  DrawInstancedIndirect(args, 0)
        args = {vertex_count, instance_count, 0, start_instance}
Vulkan: vkCmdDrawIndirect(args_buffer, 0, 1, 16)

shader instance = gl_InstanceIndex - push.baseInstance
```

D3D `SV_InstanceID` is zero-based; Vulkan `gl_InstanceIndex` includes
`firstInstance`, so the shader subtracts a push-constant `baseInstance`. The
device enables `drawIndirectFirstInstance` when the GPU supports it, which the
start=1 control needs.

The rendered image is compared byte-for-byte with `rtv_after.bin`. Controls:

- `--instanced-replay-instances 2` changes the instance count and must mismatch;
  for indirect captures it patches the uploaded argument buffer, proving the
  indirect path consumes the captured buffer;
- `--instanced-replay-index-count 3` patches `indexCount` in an indexed
  indirect argument buffer and must mismatch;
- `--instanced-replay-vertex-count 3` patches `vertexCount` in a non-indexed
  indirect argument buffer and must mismatch;
- `--instanced-replay-start 1` is an equivalence control: the probe has no
  per-instance vertex inputs, so a shifted StartInstance must produce the same
  image under correct D3D `SV_InstanceID` semantics. For indirect captures it
  also verifies that `firstInstance` is honored;
- `--gpus n` selects a replay GPU.

## Evidence

Synthetic captures: `instances=3`, `start_instance=0`, 640x360 RGBA8.

| Replay | Outcome | Mismatched pixels | Max delta | Checksum |
|---|---|---:|---:|---|
| RTX 5060 | validated | 0 | 0 | `0xb4475d7c25a9e625` |
| RTX 3050 | validated | 0 | 0 | `0xb4475d7c25a9e625` |
| AMD iGPU | validated | 0 | 0 | `0xb4475d7c25a9e625` |
| instances=2 control | mismatch, exit 3 | 43,200 | 255 | n/a |
| start=1 equivalence control | validated, exit 0 | 0 | 0 | `0xb4475d7c25a9e625` |
| Indexed RTX 5060/3050/AMD | validated | 0 | 0 | `0xb4475d7c25a9e625` |
| Indexed instances=2 control | mismatch, exit 3 | 43,200 | 255 | n/a |
| Indexed start=1 equivalence | validated, exit 0 | 0 | 0 | `0xb4475d7c25a9e625` |
| Indexed indirect RTX 5060/3050/AMD | validated | 0 | 0 | `0xb4475d7c25a9e625` |
| Indexed indirect instances=2 | mismatch, exit 3 | 43,200 | 255 | n/a |
| Indexed indirect index-count=3 | mismatch, exit 3 | 64,800 | 255 | n/a |
| Indexed indirect start=1 | validated, exit 0 | 0 | 0 | `0xb4475d7c25a9e625` |
| Non-indexed indirect RTX 5060/3050/AMD | validated | 0 | 0 | `0xb4475d7c25a9e625` |
| Non-indexed indirect instances=2 | mismatch, exit 3 | 43,200 | 255 | n/a |
| Non-indexed indirect vertex-count=3 | mismatch, exit 3 | 64,800 | 255 | n/a |
| Non-indexed indirect start=1 | validated, exit 0 | 0 | 0 | `0xb4475d7c25a9e625` |

Reports are archived under `docs/benchmarks/2026-12-08-instanced-replay-*.json`;
the synthetic capture manifests are archived as
`docs/benchmarks/2026-12-08-instanced-replay-manifest.txt`,
`...-indirect-manifest.txt` and `...-indirect-vertices-manifest.txt`.

## Limitations

- Indexed instancing is limited to six `R16_UINT` indices with the same six
  vertices; arbitrary index buffers, `R32_UINT`, per-instance vertex data,
  instance step rates and nonzero start with instance data are not exercised.
- Indirect replay supports only one 16-byte `DrawInstancedIndirect` or 20-byte
  `DrawIndexedInstancedIndirect` record at offset 0. Multiple argument records,
  arbitrary argument values, `DrawAuto`, MSAA, depth, blending and multiple
  render targets are not supported.
- Nonzero `StartInstance` with per-instance vertex data is not exercised; the
  current probe has no per-instance inputs, so start=1 is an equivalence control.
- Immediate context only; the deferred-context path remains uninstalled (T-095).
- No real-game instanced draw has been captured or replayed.
- The loader requires both synthetic shader hashes to be zero; it does not pin
  real shader hashes.
