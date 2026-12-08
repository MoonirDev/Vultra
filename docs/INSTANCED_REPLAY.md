# Instanced draw capture and replay (T-124)

Status: experimental synthetic probe. Not a real-game instanced draw, not
indexed instancing and not indirect drawing.

## Scope

The probe validates that a D3D11 `DrawInstanced` call with a vertex shader using
`SV_InstanceID` can be captured through the proxy and reproduced through Vulkan
with `gl_InstanceIndex` and a matching `vkCmdDraw` instance range.

Synthetic draw (`vultra_d3d11_app --instanced`):

- 6 vertices, 3 instances, `start_instance = 0`;
- no vertex buffer, index buffer, constant buffer, texture, depth or blend;
- 640x360 `R8G8B8A8_UNORM` render target cleared to black;
- VS places three non-overlapping quads using `SV_InstanceID` and colors them
  red/green/blue; the PS returns the flat color.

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
manifest, requires `type=DrawInstanced`, six vertices, a 640x360 RGBA8 target,
no depth/blend/MSAA/VB/IB/texture/scissor and `instances >= 1`, then renders with
the embedded `instanced_probe` SPIR-V pair. D3D `SV_InstanceID` is zero-based;
Vulkan `gl_InstanceIndex` includes `firstInstance`, so the shader subtracts a
push-constant `baseInstance`:

```
D3D11:  DrawInstanced(vertex_count, instance_count, 0, start_instance)
Vulkan: vkCmdDraw(vertex_count, instance_count, 0, start_instance)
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

Reports are archived under `docs/benchmarks/2026-12-08-instanced-replay-*.json`;
the synthetic capture manifest is archived as
`docs/benchmarks/2026-12-08-instanced-replay-manifest.txt`.

## Limitations

- Non-indexed `DrawInstanced` only; `DrawIndexedInstanced` capture is recorded but
  has no replay path yet.
- No indirect draw arguments, `DrawAuto`, per-instance vertex buffers, instance
  step-rate semantics, MSAA, depth, blending or multiple render targets.
- Nonzero `StartInstance` with per-instance vertex data is not exercised; the
  current probe has no per-instance inputs, so start=1 is an equivalence control.
- Immediate context only; the deferred-context path remains uninstalled (T-095).
- No real-game instanced draw has been captured or replayed.
- The loader requires both synthetic shader hashes to be zero; it does not pin
  real shader hashes.
