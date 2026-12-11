# General vertex input and depth carry

Status: experimental, executed on the live 2593-2602 capture. GPU: NVIDIA
GeForce RTX 5060. Backend: `%TEMP%\dxbc-spirv-src\build\tools\dxbc_compiler.exe`.
Build `2026-12-11T00:33:07Z eb006199b778` plus the working-tree changes.

## Change

- `LoadCapturedDraw` reads every vertex slot from `vb_slots.txt`
  (`CapturedVertexBinding` with slot/stride/offset/data), validates the files
  and slot references, and falls back to a single slot-0 binding from
  `vb.bin`/`stride`.
- Index buffers accept `R16_UINT` (57) and `R32_UINT` (42); the draw binds
  `VK_INDEX_TYPE_UINT16`/`UINT32` and the max-index scan respects the width.
- The external path now matches VS inputs to captured elements by semantic
  name and index (`ParseSemanticName`, e.g. `TEXCOORD1`) instead of a fixed
  POSITION/COLOR/TEXCOORD/TEXCOORD1 table, so VS input register order and
  additional semantics are supported. The matched element's slot, offset and
  format are bound at the VS location.
- Per-element `classification` selects `VK_VERTEX_INPUT_RATE_VERTEX` or
  `VK_VERTEX_INPUT_RATE_INSTANCE`; a slot mixing both fails closed.
- The pipeline uses one binding description per captured slot and binds each
  slot's buffer. The live resource bundle still supports one slot-0 binding.
- `ToVkVertexFormat` supports DXGI 2, 6, 10, 11, 16, 17, 28, 34, 35, 41, 42 and
  57; other formats fail closed.
- The legacy hand-written path keeps its slot-0 attribute requirement, now
  enforced in `RunCapturedDrawReplay`; the loader only skips other slots.
- Frame-sequence depth carry: after a draw, its rendered depth plane is kept
  and written into the next draw's `depth_before.bin` (the depth word is
  replaced; captured stencil bytes are preserved). Per-draw JSON reports
  `depth_carried`, `carried_depth_checksum` and `rendered_depth_checksum`.

## Executed evidence

- Multi-stream + R32 index variant of draw 2602 (`scripts/build-multistream-draw.py`):
  slot 0 holds POSITION/COLOR (stride 60), slot 1 holds packed TEXCOORD0/1
  (stride 8), and the index buffer is converted from R16 to R32.

  ```text
  outcome=game-draw-replayed success=True pixels_match=True max_delta=0
  mismatched=0 validation_errors=0
  rendered=0x062c7872e145356d reference=0x062c7872e145356d
  ```

- Per-instance rate: the same fixture with `classification=1 step=1` on slot 1
  renders `0x4d3d30ff1197f2dd` (0 validation errors). This differs from the
  per-vertex exact match, showing the instance rate is honored: with a single
  instance every vertex receives the same TEXCOORD values, so the output is
  expected to differ. Ignoring the rate would have reproduced
  `0x062c7872e145356d`.
- Live 2593-2602 chain: `frame-sequence-replayed`, 10/10 matched, 0 validation
  errors, identical per-draw checksums. Depth carry is active: draw 2593 renders
  the zero plane (`0xc438adc49dd5f325`) and every later draw reports
  `depth_carried=true` with the same carried checksum, still matching its
  captured depth reference.
- Write-enabled carry fixture (draw 0 = 2602 with `depth_write=1` and no depth
  reference, draw 1 = no-op 2594 with no depth reference):

  ```text
  outcome=frame-sequence-replayed success=True matched=2 validation_errors=0
  draw 0: carried=False carried_ck=0x0 rendered_ck=0xb1ed37939c49facd
  draw 1: carried=True  carried_ck=0xb1ed37939c49facd rendered_ck=0xb1ed37939c49facd
  ```

  Draw 1 received exactly the depth draw 0 rendered (a nonzero plane), proving
  the carry transfers written depth, not just the initial capture.
- Unity textured draw: external and hand-written both exact, 0 validation
  errors.
- Unit suite: 169 tests, 0 failures.

## Limits

- The multi-stream fixture is synthetic (split from a real one-stream capture),
  not a fresh live capture from a game using multiple streams.
- One title/adapter. At most four VS input locations are supported; vertex
  formats outside the list above fail closed.
- Per-instance data is validated only for one instance; instanced draws with
  multiple instances are not covered.
- The live resource bundle path supports a single slot-0 binding.
- Depth carry assumes consecutive draws share the same depth attachment (it
  checks only the packed plane size). A draw without a depth attachment keeps
  the last known depth plane for the next draw.

## Files

- `multistream-replay.json` - multi-stream/R32 report.
- `multistream-instance-replay.json` - per-instance-rate report.
- `chain-report.json` - live chain regression with depth carry.
- `depth-carry-write-report.json` - write-enabled two-draw depth carry.
- `tests-output.txt` - 169/0 suite.
