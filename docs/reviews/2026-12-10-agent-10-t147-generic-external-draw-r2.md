# Independent review r2 - T-147 generic external draw pipeline

Reviewer: Agent 10 (independent review)
Date: 2026-12-10
Scope: `6c5d6da..00ad86d`, covering the T-147 implementation commits
`c66c1ea`, `1378462`, `266636c`, `00ad86d` and the follow-up documentation
commits `96a3d19`/`b35d025`.

Context: the first review required changes on two High findings: external
resource bindings were keyed by declaration index rather than D3D register, and
VS input locations were inferred from semantics rather than the shader
signature. It also raised Medium findings on storage descriptors, constant
buffer sizes, silently ignored render state and test coverage, plus Low
findings on late fragment tests, stencil defaults, TEXCOORD truncation, texture
filenames and latent array bounds.

## Verdict: accept as experimental

Accepted for the captured 2593-2602 one-title scope. The High findings are
fixed: bindings are keyed by the backend's `cbN`/`sN`/`tN` `OpName`, the VS
input signature is verified, storage descriptors are rejected, uniform block
sizes are checked, and descriptor writes follow the register masks. No
Critical or High finding remains.

The remaining Medium items are fail-closed scope/documentation restrictions and
test gaps, not wrong-render paths for the captured evidence. The path must not
be described as general translation beyond the tested title until they are
fixed or explicitly documented.

## Fixes verified

- H1: `ParseExternalStageBindings` reads `OpName`, maps VS `cbN` to binding N,
  PS `cbN`/`sN`/`tN` to 0/4+N/8+N, rejects VS samplers/images, duplicate
  registers, registers above 3, missing/mismatched names, storage buffers/
  images, partial decorations and sets above 1. Descriptor writes iterate the
  sampler/image register masks.
- H2: `EnumerateExternalVertexInputs` collects Location-decorated Input
  variables and their `OpName`; the render checks every VS input against the
  captured locations and the supported semantic name.
- M1: `OpVariable` storage classes and `OpTypeImage` `Sampled` are checked;
  StorageBuffer blocks and `Sampled=2` images fail closed.
- M2: Member offsets and member type sizes produce
  `required_uniform_bytes`; used-but-uncaptured or too-small CBs fail.
- M3: Multi-RTV/independent blend, sample masks, scissor, depth bias, depth
  read-only/mip-slice and multisample captures are rejected.
- M4: The `depth_one` and `LESS` controls both produce the 41,140/1,748-pixel
  mismatches, demonstrating that the uploaded depth plane is consumed and
  compared.
- M5: The new canonicalizer, vertex-input enumeration and depth-gate tests pass;
  the only test failures are the two SAC-blocked `vultra_dxbc_spirv.exe`
  launches.
- L1-L5: LATE_FRAGMENT_TESTS is added when depth writes are enabled; stencil
  fields are required; format 6 maps to R32G32B32; filename checks cover
  reserved names/wildcards/trailing characters; the attribute count is clamped
  and the generic depth format gate is explicit.

## Remaining Medium findings

1. The generic loader still requires one captured SRV and VS CB0-CB2 files.
   A draw with no PS SRV, or a VS using only `cb3`, is rejected before
   translation even though the register-keyed canonicalizer and mask-driven
   writes could handle it. Texture slots must be contiguous from 0, so a PS
   using only `t1` with `t0` unbound is rejected. This is fail-closed, not a
   wrong render, but it is narrower than "up to four textures" / "VS CB0-CB3".
2. The M3 gates and block-size derivation had little direct unit coverage in
   the reviewed commit. The live capture exercises only cb0-cb3, t0/t1, zero
   masks and zero depth.

## Remaining Low findings

- Input-name comparison was case-sensitive while the capture loader is
  case-insensitive.
- `OpTypeImage` dimension/array/MS were not checked by the canonicalizer, so a
  typed Buffer SRV could be accepted as a sampled image.
- Sampler state remains one captured slot; `sampler_ok` was not parsed
  explicitly.
- Block-size derivation can understate matrix/array padding (`MatrixStride`/
  `ArrayStride`).
- Texture slot 0 holes are unsupported.
- The reports record the build ID plus working-tree changes, not the commit
  hash; the README explains this.
- "Replacing the captured depth plane with 1.0 ... proving the captured depth
  values are imported" was slightly stronger than the zero-plane evidence.
- Filename hardening does not reject control characters or quotes (no
  traversal remains).

## Implementer follow-up (after the r2 review)

The cheap Low/Medium items were addressed in a follow-up commit:

- VS input names are compared case-insensitively with `SemanticIs`.
- `OpTypeImage` now requires `Dim=2D`, `Arrayed=0`, `MS=0`, `Sampled=1`.
- `sampler_ok=1` is required explicitly.
- Added `captured_draw_rejects_unsupported_render_state` covering multi-RTV,
  independent blend, sample mask, scissor, depth bias, depth read-only and
  multisample rejection. The test is committed; the freshly linked test binary
  was SAC-blocked on every retry after the addition, so it has not been
  executed yet.
- Added a cb2-only vertex canonicalization case checking the nonzero register
  mask and required block size.
- Documented the loader scope (one SRV, VS CB0-CB2, contiguous slots), the
  zero-depth-plane/depth-write gap, matrix/array padding and nested-struct
  rejection.
- Reworded the depth control to "the uploaded depth plane is consumed".

The remaining Medium loader-scope item is documented as a fail-closed limit,
not claimed as general support. The path remains experimental and one-title.
