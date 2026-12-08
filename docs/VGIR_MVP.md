# VGIR single-draw MVP

Status: experimental, 2026-12-08. This is the first VGIR (Vultra Graphics
Intermediate Representation) graph built from captured D3D11 command/resource
data. It is not a frame graph and not an automatic translator.

## Scope

`vultra_bench --translation-vgir --draw-capture-dir <dir>` reads the same
directory produced by `VULTRA_DRAW_FULL_DIR` / `VULTRA_DRAW_FULL_INDEX`:

- `manifest.txt` — draw type, geometry ranges, topology, viewport, RTV format and
  dimensions, sample count, blend/depth/cull/write-mask state, VS/PS hashes,
  texture metadata;
- `input_layout.txt` — input elements and offsets;
- `constant_buffers.txt` — VS/PS constant-buffer sizes and files;
- `vb.bin`, `ib.bin`, `texture.bin`, `texture_chain.bin`, `rtv_before.bin`,
  `rtv_after.bin`. When present, `texture_chain.bin` supplies the full mip chain
  size for `srv0`; `texture.bin` remains the top mip for older replay paths.

The output JSON contains:

- `frame_kind: "captured-single-draw"`;
- one `passes[]` entry (`pass0`) with draw type, counts, topology, shader
  hashes, viewport, input layout, blend/depth/cull/write-mask state, and
  `reads`/`writes` resource IDs;
- `resources[]` (`vb0..N`, `ib0` for indexed draws, `cb_<stage>_<slot>`,
  `srv0`, `depth0`, `rtv0`)
  with kind, usage, format, dimensions/stride, byte size, sample count,
  `resolved_on_capture`, `changed`, and before/after checksums. `depth0` is
  emitted when the capture contains a DSV; it is read by the pass and written
  only when the captured depth state writes depth.
- `edges[]` with conservative read/write edges from the pass to each resource;
- `notes[]` stating exactly what is not represented.

Dependencies are deliberately conservative:

- `rtv0` is both read (load) and written (store) by `pass0`;
- vertex/index/constant/SRV resources are read-only;
- no ordering, queue, barrier, aliasing, multi-pass or frame-boundary edges are
  inferred.

## Honesty boundaries

- The graph is built from a disk snapshot, not live in-process state.
- A multisampled RTV is resolved by the proxy before capture. `samples` records
  the source count and `resolved_on_capture=true` means the captured bytes are
  single-sample. Per-sample MSAA rasterization is not represented.
- Depth state is recorded. When `depth_before.bin` is present, `depth0` carries the
  captured depth-stencil attachment and `depth_after.bin` records whether the
  draw changed it. Stencil tests and per-sample depth are not represented.
- The captured DXBC is external; VGIR stores hashes only and embeds no game
  bytecode.
- `changed=false` means the RTV before/after checksums are identical. The graph
  still reports the draw, but it is not evidence of a visible effect.

## Next steps

1. Add stencil/scissor state and explicit per-resource presence flags; exact
   binary sizes (including each `vb_slots.txt` entry) and blend factors/ops are
   now emitted.
2. Represent sampled subresource ranges and arrays; the BC1/BC3 mip-chain
   capture is already emitted as one `srv0` resource.
3. Merge multiple captured draws into a pass/frame graph with ordered edges.
4. Add queue/submit and barrier nodes; derive hazards conservatively.
5. Feed the graph into scheduling and translation planning only after exact
   replay coverage exists for the represented state.
