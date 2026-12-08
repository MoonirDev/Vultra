# Instanced draw capture and replay (T-124)

Status: experimental synthetic probe. Not a real-game instanced draw and not
indirect drawing.

## Scope

The probe validates that D3D11 `DrawInstanced` and `DrawIndexedInstanced` calls
with a vertex shader using `SV_InstanceID` can be captured through the proxy and
reproduced through Vulkan with a zero-based instance index and a matching draw
range.

Synthetic draws:

- `vultra_d3d11_app --instanced`: 6 vertices, 3 instances, no VB/IB;
- `vultra_d3d11_app --instanced-indexed`: 6 R16 indices into the same six
  vertices, 3 instances, no vertex buffer;
- both use `start_instance = 0`, a 640x360 `R8G8B8A8_UNORM` target cleared to
  black, no constant buffer, texture, depth or blend, and flat red/green/blue
  instance colors.

## Capture

The immediate-context `DrawInstanced` and `DrawIndexedInstanced` hooks now call
`BeginFullDrawCapture`/`EndFullDrawCapture`; indirect draws remain metadata-only.
The full-draw manifest adds:

```
type=DrawInstanced|DrawIndexedInstanced
vertex_count=...
instances=...
start_instance=...
```

`VULTRA_DRAW_FULL_MIN_INSTANCES=<n>` filters out draws below the requested
instance count. The existing `VULTRA_DRAW_FULL_INDEX` still selects the draw
ordinal. Shader hashes are captured as zero and the loader requires both to be
zero for this synthetic path; it does not pin real shader hashes.

## Replay

`vultra_bench --translation-instanced-replay --draw-capture-dir <dir>` reads the
manifest, accepts `type=DrawInstanced` or `DrawIndexedInstanced`, requires a
640x360 RGBA8 target and `instances >= 1`, and pins no depth/blend/MSAA/VB/
texture/scissor. The non-indexed path requires six vertices; the indexed path
requires six `R16_UINT` indices and an `ib.bin` of the recorded size; the loader also requires the synthetic indices to be exactly `0..5`. D3D
`SV_InstanceID` is zero-based; Vulkan `gl_InstanceIndex` includes `firstInstance`,
so the shader subtracts a push-constant `baseInstance`:

```
D3D11:  DrawInstanced(vertex_count, instance_count, 0, start_instance)
Vulkan: vkCmdDraw(vertex_count, instance_count, 0, start_instance)

D3D11:  DrawIndexedInstanced(index_count, instance_count, 0, 0, start_instance)
Vulkan: vkCmdDrawIndexed(index_count, instance_count, 0, 0, start_instance)

shader instance = gl_InstanceIndex - push.baseInstance
```

The rendered image is compared byte-for-byte with `rtv_after.bin`. Controls:

- `--instanced-replay-instances 2` changes the instance count and must mismatch;
- `--instanced-replay-start 1` is an equivalence control: the probe has no
  per-instance vertex inputs, so a shifted StartInstance must produce the same
  image under correct D3D `SV_InstanceID` semantics;
- `--gpus n` selects a replay GPU.

## Evidence

Synthetic capture: `instances=3`, `start_instance=0`, 640x360 RGBA8.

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

Reports are archived under `docs/benchmarks/2026-12-08-instanced-replay-*.json`;
the synthetic capture manifest is archived as
`docs/benchmarks/2026-12-08-instanced-replay-manifest.txt`.

## Limitations

- Indexed instancing is limited to six `R16_UINT` indices with the same six
  vertices; arbitrary index buffers, `R32_UINT`, per-instance vertex data,
  instance step rates and nonzero start with instance data are not exercised.
- No indirect draw arguments, `DrawAuto`, MSAA, depth, blending or multiple
  render targets.
- Nonzero `StartInstance` with per-instance vertex data is not exercised; the
  current probe has no per-instance inputs, so start=1 is an equivalence control.
- Immediate context only; the deferred-context path remains uninstalled (T-095).
- No real-game instanced draw has been captured or replayed.
- The loader requires both synthetic shader hashes to be zero; it does not pin
  real shader hashes.
