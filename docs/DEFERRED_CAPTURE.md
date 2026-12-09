# Deferred-context draw capture (T-095)

Status: experimental, accepted by independent review
(`docs/reviews/2026-12-09-agent-10-deferred-context-t095.md`). Validated with the
synthetic standalone probe on the installed Windows/NVIDIA runtime; no real game
deferred-context capture has been performed yet. Review findings N1/N2/N3/N5/N8
are fixed; N4/N6 and the remaining test-breadth gaps are documented limitations.

## Opt-in

Deferred capture is disabled by default. It requires all of:

- `VULTRA_DRAW_FULL_DIR=<absolute directory>` - capture output directory.
- `VULTRA_DRAW_FULL_DEFERRED=1` - enables the deferred path. `0`, empty or a
  missing value leaves it disabled.

`VULTRA_DRAW_CAPTURE=<file>` additionally writes a draw log and is useful for
diagnosing hook installation; it is not required.

The existing immediate-context full capture (`VULTRA_DRAW_FULL_DIR` without
`VULTRA_DRAW_FULL_DEFERRED`) is unchanged.

## Hook model

Earlier code kept one process-wide set of original draw pointers. That is unsafe
because an immediate context and a deferred context can have different vtables,
and the D3D11 runtime may restore vtable entries after installation (review H1).
T-095 replaces the globals with a table per patched vtable:

- `ContextHookOriginals` stores the original draw, state-binding, indirect,
  `ExecuteCommandList` and `FinishCommandList` pointers for one vtable.
- `OriginalsForContext` resolves the table from the live vtable each call. It
  does not cache by context address, so an address reused by a different
  context/vtable cannot forward through stale pointers.
- The proxy installs immediate-context hooks after device creation.
  `VultraDevice::CreateDeferredContext` installs the same hooks on each deferred
  context.
- State-binding hooks (`VSSetShader`, `IASetVertexBuffers`,
  `OMSetRenderTargets`) re-patch the vtable if the runtime or an overlay restored
  any entry, and preserve the current original pointers.

## Record and execute sequence

For a deferred `DrawIndexed` that is selected for capture:

1. `BeginDeferredDrawCapture` checks the bound RTV/SRV/depth state and claims the
   single diagnostic slot.
2. It records `CopyResource` into staging resources for vertex buffer 0, the
   index buffer, VS/PS constant buffers 0-7, the PS texture and the RTV before
   image. These copies are part of the game's command list and execute later.
3. The original `DrawIndexed` is forwarded, then the hook records the RTV after
   image.
4. `FinishCommandList` attaches the returned command list. The manifest is not
   written yet.
5. `ExecuteCommandList` on an immediate context forwards first. Only after the
   original call returns does the hook check that the executed list is the one
   attached by `FinishCommandList`.
6. For the matching list, staging resources are mapped and written to disk, then
   `manifest.txt` and `deferred_status.txt` are written. An unrelated command
   list never completes or publishes the capture.
7. The capture slot is released and can be claimed by a later deferred draw.

`deferred_status.txt` records `draw_index`, `finished=1`, `executed=1`, the
blend state and the number of constant buffers written. A directory without this
file is an incomplete capture.

## Captured state

- Draw kind, counts, start index/vertex, base vertex, instance fields, stride,
  VB/IB offsets and byte counts.
- Input layout elements, viewport, scissor rectangle and topology.
- VS/PS shader hashes when the shader hash map has an entry (the compiler proxy
  is needed for real shader hashes).
- VS/PS constant buffers 0-7.
- PS texture 0, sampler 0 and its filter/address/LOD state.
- Full blend state: enable, write mask, source/destination factors, operations,
  alpha factors/operations, blend factor, independent-blend second target and
  sample mask.
- Depth/stencil state: depth enable/write/func, stencil masks/reference and
  front/back operations. No depth resource is read back on the deferred path.
- Rasterizer state: fill, cull, front face, depth bias, scissor enable.
- RTV before/after bytes and the PS texture bytes.

## Limits

- One diagnostic capture slot at a time. A command list that is recorded but
  never executed keeps the slot claimed and its staging resources alive until
  process exit. Only the first `FinishCommandList` after the selected draw is
  associated; a later list from the same context is ignored while that
  association is held.
- The capture keeps a reference on the recording context until completion, so
  releasing the app's context reference before `ExecuteCommandList` is safe
  (exercised by the probe). The slot and staging resources still live until
  execution or process exit.
- Staging copies execute when the command list executes, not when the draw is
  recorded. A dynamic/constant-buffer update between `FinishCommandList` and
  `ExecuteCommandList` changes the bytes the capture reads. This is the same
  buffer content the draw consumes at execution time.
- Immediate and deferred full capture share `VULTRA_DRAW_FULL_DIR` and output
  file names. Do not enable both at once; the deferred claim clears stale
  deferred files and can remove an immediate capture's files.
- The candidate filter requires a single-mip, single-array-slice
  `Texture2D` SRV/RTV pair. Multi-mip, array, 3D and cube views are rejected
  rather than captured with a mismatched subresource.
- Only deferred contexts created through the base
  `ID3D11Device::CreateDeferredContext` are hooked. `VultraDevice::QueryInterface`
  forwards `ID3D11Device1/2/3` to the real device, so contexts created through
  `CreateDeferredContext1/2/3` bypass the wrapper.
- Only vertex-buffer slot 0 is captured on the deferred path; the immediate path
  captures all 16 bound slots.
- Deferred instanced and indirect draws are forwarded but explicitly not
  captured (`defer-unsupported-instanced` in the draw log).
- Draw ordinals are assigned at record time, not at `ExecuteCommandList` time.
- `VULTRA_DRAW_FULL_INDEX` and the immediate-only filters do not select deferred
  draws; the first candidate draw that passes the RTV/SRV/depth checks is
  captured.
- Depth/stencil resources are not read back, so deferred captures do not yet
  replay depth-tested draws.
- No real game has exercised the deferred path. Compatibility with overlays,
  deferred contexts shared across threads, command lists executed more than
  once, or a context destroyed before `FinishCommandList` is untested.
- Validated on the installed NVIDIA RTX 5060 runtime only.

## Verification

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\build.ps1 -Configuration Release
powershell -ExecutionPolicy Bypass -File .\scripts\verify-deferred-capture.ps1 `
  -EvidenceDir docs\benchmarks\2026-12-09-t095-deferred-capture
```

The script stages the opt-in proxies next to `vultra_d3d11_app.exe`, records a
deferred indexed draw with a blend-factor state, executes a decoy command list
first, then executes the recording list. It asserts:

- the decoy list does not write `manifest.txt` or `deferred_status.txt`;
- the recording list does;
- VS/PS constant-buffer bytes match the expected tint;
- the captured blend fields and blend factor match the recorded state;
- the depth/stencil/rasterizer fields match the recorded states (including the
  runtime's normalized unused depth fields);
- `rtv_before` is the black clear and `rtv_after`/target centre pixel is
  `64,0,191,255`, proving per-channel `BLEND_FACTOR` application;
- releasing the app's deferred-context reference before execution does not
  break completion (the capture holds its own reference).

The existing VGIR loader also accepts the resulting manifest
(`vultra_bench --translation-vgir --draw-capture-dir <capture>` reports
`valid=true` with `vb0`, `ib0`, `cb_vs_0`, `cb_ps_0`, `srv0` and `rtv0`).
That is a structural load, not a Vulkan replay.

Archived evidence:
`docs/benchmarks/2026-12-09-t095-deferred-capture/`.
