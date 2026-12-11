# Generic external draw replay: live 2593-2602 chain

Status: experimental. This increment generalizes the external DXBC-to-SPIR-V
draw replay beyond the hand-written Unity fixture. The live 2593-2602 range now
replays all ten draws exactly through Vulkan with validation enabled.

## Change

- `CapturedDrawData`/`LoadCapturedDraw` now carry:
  - VS CB0-CB3 with their captured sizes (no fixed 48/64/336-byte layout),
  - PS CB0 (`ps_cb0.bin`),
  - single-sample `D32_FLOAT_S8X24` depth (`depth_before.bin`, 8 bytes per
    texel) plus `depth_func`/`depth_write`,
  - up to four captured 2D single-mip SRV slots from `texture_slots.txt`,
  - the optional TEXCOORD1 vertex attribute (location 3).
- `RenderCapturedDrawVulkan` now:
  - uploads the packed 4-byte depth plane and binds a D32S8 depth attachment
    with the captured comparison/write state,
  - binds VS CB0-CB3 as vertex UBOs and PS CB0 as fragment UBO 0,
  - binds external pixel-stage samplers/images through descriptor set 1,
  - expands `A8_UNORM` textures to RGBA8 `(0,0,0,A)` so D3D11 sampling matches
    without requiring `VK_KHR_maintenance5`.
- `CanonicalizeExternalVertexBindings`/`CanonicalizeExternalPixelBindings` key
  the external resource bindings by the D3D `cbN`/`sN`/`tN` register in the
  backend's `OpName`, not by declaration order: VS `cbN` -> binding N, PS
  `cbN` -> N (only slot 0 is captured), `sN` -> 4+N and `tN` -> 8+N. Missing or
  mismatched names, storage buffers/images, partial set/binding pairs, sets
  above 1 and duplicate registers fail closed. Uniform block sizes are derived
  from member offsets and types; a captured CB must cover the used block.
- The external VS input variables are enumerated from SPIR-V (`Location` +
  `OpName`) and must match the supported POSITION/COLOR/TEXCOORD/TEXCOORD1
  locations; any other signature order fails closed.
- Multi-RTV/independent blend, sample masks, scissor, depth bias, depth
  read-only/mip-slice and multisample captures are rejected instead of being
  silently ignored.
- Stencil is accepted only when it is an `ALWAYS`/`KEEP` no-op. Older captures
  without depth-attachment fields are accepted only when the depth test is
  `ALWAYS` with writes disabled.
- The frame-sequence caveat and external replay note now describe the generic
  path instead of the textured-Unity-only limitation.

## Executed evidence

Captured draw metadata:

- Draw 2593: 12 indices, VS `0x09bbfd619056e9af`, PS `0x9ca60359f206f3ed`,
  depth `GREATER_EQUAL` with writes disabled, 4x4 RGBA8 texture, 1600x900
  RGBA8 target. `depth_before.bin` is 11,520,000 bytes (8 bytes per texel).
- Draw 2602: 180 indices (`start_index=216`, `base_vertex=144`), VS
  `0x330ecd09407e1d6d`, PS `0xc0e1e2447ccea77e`, VS CB0-CB3, sampler slots 0/1,
  texture slot 0 A8_UNORM 1024x1024, slot 1 RGBA8 4x4, TEXCOORD1 input.

Build: `2026-12-11T00:33:07Z eb006199b778` plus the working-tree changes. The
replay evidence below was rerun with the register-keyed canonicalizer and
fail-closed checks. The final case-insensitive input-name, image-dimension and
`sampler_ok` follow-up was committed after that rerun; those checks do not
change valid captures, but the final-source replay rerun was SAC-blocked. GPU:
NVIDIA GeForce RTX 5060. Backend:
`%TEMP%\dxbc-spirv-src\build\tools\dxbc_compiler.exe` via
`VULTRA_DXBC_SPIRV_BACKEND`.

Full live chain, validation enabled:

```text
vultra_bench --translation-frame-sequence
  --draw-capture-dir %TEMP%\vultra-20mtd-2593b
  --draw-replay-external-backend
  --draw-replay-shader-dir %TEMP%\vultra-20mtd-2593b\shaders
  --validation --frame-sequence-image <bmp>
```

- `outcome=frame-sequence-replayed`, `success=true`, `matched_draws=10`,
  `target_groups=1`, `skipped_clears=1`, `unhandled_events=0`.
- Every draw `pixels_match=true`, `max_delta=0`, `mismatched_pixels=0`,
  `validation_error_count=0`.
- The intermediate checksums show the chain progression: draws 2593-2597 leave
  the target at `0x09c2effd458a1525`, draw 2598 changes it to
  `0x31112d700f9cd55d`, draws 2599-2601 to `0x4d3d30ff1197f2dd`, and draw 2602
  to `0x062c7872e145356d`. The unchanged 2593-2597 target is not by itself
  proof of depth rejection; see the depth controls below.
- Final `final_match=true`, `final_checksum=0x062c7872e145356d`,
  `validation_clean=true`, `validation_error_count=0`.
- BMP: 1600x900, 5,760,054 bytes, SHA-256
  `B6F5132AE3833286273A04B50B90D33C0D1A5B81D27EF180F1BF7A10A403E1A1`.
  An independent decoder converts the bottom-up BGRA pixels to top-down RGBA
  and computes FNV-1a 64 `0x062c7872e145356d`, matching `image_checksum`.

Single-draw controls:

- Draw 2593: exact (`0x09c2effd458a1525`), `rtv_changed=false`. A
  depth-disabled replay also matches, so this draw is invisible in the capture
  for reasons other than the depth test; it is a chain/no-op control, not proof
  of depth rejection.
- Draw 2602: exact (`0x062c7872e145356d`), `rtv_changed=true`. This draw uses
  VS CB0-CB3, two samplers, an `A8_UNORM` 1024x1024 texture, an RGBA8 4x4
  texture and TEXCOORD1, and produces visible pixels.
- Depth controls: changing draw 2602's captured `GREATER_EQUAL` comparison to
  `LESS` rejects its visible fragments and mismatches 1,748 pixels (max delta
  107; rendered `0x4d3d30ff1197f2dd` vs reference `0x062c7872e145356d`). The
  same inversion on draw 2598 mismatches 41,140 pixels (max delta 53; rendered
  `0x09c2effd458a1525` vs reference `0x31112d700f9cd55d`). Replacing the
  captured depth plane with 1.0 produces the same 1,748/41,140 mismatches,
  proving the uploaded depth plane is consumed and compared. The controls
  copy the draw directory and edit only `depth_func` or the depth plane; the
  captured `rtv_after.bin` is unchanged.
- Disabling depth entirely for draws 2593, 2598 and 2602 still matches exactly,
  because all visible fragments pass the captured `GREATER_EQUAL` test. The
  exact chain match alone therefore does not prove that any fragment is
  depth-rejected; the inverted-comparison controls are the depth proof.
- Unity textured draw, external backend: exact, 0 validation errors.
- Unity textured draw, hand-written path: exact, 0 validation errors (the
  texture-array refactor did not regress the existing fixture).

Tests: the last executed run was 168 tests, 2 failures, both `process.launched`
checks for `vultra_dxbc_spirv.exe` (the two DXBC CLI tests); Windows Smart App
Control blocked that freshly linked helper. The `vultra_bench` launch and
live-render tests passed in that run, as did
`dxbc_spirv_canonicalizes_pixel_bindings`,
`dxbc_spirv_enumerates_vertex_inputs` and
`captured_draw_depth_attachment_gate`. The current tree adds a 169th test,
`captured_draw_rejects_unsupported_render_state`; the freshly linked test
binary was SAC-blocked on every attempt after that addition, so the 169th test
is committed but not executed. The render-state gates it covers were reviewed
statically and the loader paths are unchanged by the later valid-capture
replays.

## Limits

- One title, one adapter and one captured range. Exact matches are byte-for-byte
  for this run, not a cross-vendor or multi-title guarantee.
- Depth is single-sample `D32_FLOAT_S8X24` only. Depth writes are applied but
  the resulting depth buffer is not read back or compared. All visible
  fragments in this live range pass the captured `GREATER_EQUAL` test; the
  inverted-comparison controls prove the test is active, but no live draw
  currently exercises a fragment rejected by the captured comparison. The live
  depth planes are uniformly zero and every draw uses `depth_write=0`; nonzero
  original depth values and depth writes remain untested.
- Stencil state with observable effects is rejected. No live between-draw clear
  was applied in this range: the only clear is at the first draw and is skipped.
- Only sampler slot 0 is captured; every sampler binding reuses it. If a draw
  uses a different sampler in another slot, the exact comparison will fail.
- Up to four textures/samplers are bound; only single-mip 2D non-array SRVs are
  accepted. A8_UNORM is expanded to RGBA8; other compressed/typed formats are
  not added here. The loader still requires one captured SRV (`texture.bin`)
  and VS CB0-CB2 files, so a draw with no SRV or only `cb3` is rejected.
  Texture slots must be contiguous from 0, so a PS using only `t1` with `t0`
  unbound is rejected.
- Matrix/array block members are sized by element size without
  `MatrixStride`/`ArrayStride` padding; the live layouts are vectors and fit.
  Nested struct members are rejected.
- The external backend is an external process and is not bundled or
  redistributed. The captured DXBC is not committed. The register-keyed
  binding/input mapping relies on the configured `dxbc-spirv` backend naming
  resources `cbN`/`sN`/`tN` and inputs by semantic; another backend or a
  renamed module fails closed. Uniform blocks with nested struct members are
  also rejected by the size derivation. The VS input format is taken from the
  captured input layout; the SPIR-V input type is not independently compared
  beyond Vulkan pipeline validation.
- Specialized hand-written captures (depth-background, aperture, color) are
  still rejected in external mode.
- The `A8_UNORM` expansion is CPU-side and increases that texture's upload
  memory 4x; this is a correctness-first choice, not a production path.

## Files

- `chain-report.json` - full sequence report.
- `chain-output.txt` - console output from the full chain.
- `draw-2593-report.json`, `draw-2593-output.txt` - unchanged-target control.
- `draw-2602-report.json`, `draw-2602-output.txt` - visible draw with two
  textures and two samplers.
- `draw-2593-depth-disabled-*`, `draw-2598-depth-disabled-*`,
  `draw-2602-depth-disabled-*` - depth-disabled controls (still exact).
- `draw-2598-depth-less-*`, `draw-2602-depth-less-*` - inverted-comparison
  negative controls (41,140 and 1,748 mismatched pixels).
- `draw-2598-depth-one-*`, `draw-2602-depth-one-*` - captured depth plane
  replaced with 1.0; same 41,140/1,748 mismatches, proving the depth values are
  imported.
- `unity-external-report.json`, `unity-handwritten-report.json` - regression
  controls for the existing fixture.
- `tests-output.txt` - 168-test run including the two SAC-blocked DXBC helper
  tests.
- `sac-block.txt` - Smart App Control evidence for the two failures.
- `bmp-verification.txt` - BMP header, SHA-256 and independent FNV decode.
