# D3D9 bytecode subset translator

Status: experimental. Translates the captured `vs_2_0`/`ps_2_0` token streams
to SPIR-V and drives the D3D9 replay instead of the single hand-mapped pair.

## Change

- New `vultra::translate::TranslateD3d9Shader` (`src/translate/d3d9_shader.cpp`,
  header in `src/include/vultra/translate/d3d9_shader.hpp`):
  - parses the D3D9 version token (shader type + major version), comment
    tokens and instruction tokens (opcode, length in following DWORDs);
  - decodes register operands with the split type field
    (`REGTYPE_MASK` plus `REGTYPE_MASK2`), register index, source swizzle,
    destination write mask and source modifier;
  - supports `mov`, `add`, `mul`, `mad`, `dp4`, `min`, `max`, `frc`, `rcp`,
    `rsq`, `exp`, `log`, `def` and `dcl` (skipped), with the negate and abs
    source modifiers (GLSL.std.450 is imported for min/max/frc/exp/log/rsq/abs,
    rcp is `1/x`);
    VS registers vN/oPos/oN/cN/rN and PS registers vN/oCN/cN/rN;
  - emits SPIR-V 1.0 with one Input/Output interface variable per register
    (Location decorations, `BuiltIn Position` for oPos), private temps and
    constants, `OpVectorShuffle` swizzles, `OpCompositeExtract`/`Construct`
    for partial write masks, `OpDot` splat for dp4 and the negate modifier;
    anything else fails closed with a described error;
  - declares all globals and materializes `def` constants in a first pass, then
    emits the arithmetic, so constants and variables sit in the required
    module sections.
- The D3D9 replay branch tries the subset translator on the captured bytecode
  from the shader inventory (`translator=d3d9-subset`) and falls back to the
  hand-mapped pair (`d3d9-hand-written`) only for that known pair.

## Executed evidence

- `spirv-val --target-env vulkan1.1` (also 1.2/1.3) accepts both translated
  modules (dumped through `VULTRA_D3D9_SUBSET_DUMP=1`).
- Replaying the proxy-captured D3D9 draw through the subset translator:

  ```text
  outcome=game-draw-replayed-tolerated success=True translator=d3d9-subset
  tolerated=16 mismatched=16 max_delta=229 validation_errors=0
  rendered=0x81ead10e39a72b25 reference=0xbd64bcf796614f25
  ```

  The rendered checksum equals the hand-mapped replay of the same capture,
  so the translated shaders reproduce the same image; the 16 edge pixels are
  the documented rasterizer tie-break.
- Unit tests `d3d9_subset_translates_probe_shaders` and
  `d3d9_subset_translates_extended_alu` translate the committed probe bytecode
  and a synthetic stream with the extended ALU ops and modifiers, and reject a
  wrong stage, truncated and garbage input. All three dumped modules (probe VS,
  probe PS, extended ALU) pass `spirv-val` for Vulkan 1.1. Suite: 175 tests,
  0 failures.

During development an invalid module (wrong `OpFMul` opcode and an entry-point
word count that excluded interface ids) hung the GPU process; both were fixed
and the modules are now `spirv-val` clean before execution.

## Limits

- Subset only: no texture sampling, no flow control, no loops/labels, no
  predication, no `m*` matrix macros (the compiler expands them to `dp*`),
  no PS texture registers, no TEXCRDOUT.
- The translated probe shaders are validated on one captured draw; the 16-pixel
  rasterizer tie-break still requires the documented edge tolerance.
- One adapter family.

## Files

- `replay-report.json` - subset-translated replay.
- `tests-output.txt` - 174/0 suite.
