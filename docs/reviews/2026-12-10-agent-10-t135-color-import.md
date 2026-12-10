# Independent review — T-135 increment 2 Aperture KMT color import

Reviewer: Agent 10 (independent review)
Date: 2026-12-10
Scope: ABI 10 `VultraLiveRenderProbeColorKmt`, Aperture preflight D3D11
readback/compare, evidence and docs.

## Round 1 — accept with required fixes

The import/readback path itself was accepted: format mapping, external-memory
import, D3D11-GENERAL transition, host readback, cleanup, handle lifetime,
D3D11 staging readback and the optional ABI 10 proxy gate were sound. Normal
paths are unchanged without the preflight flag.

Required fixes:

1. **Medium — standalone harness rejected ABI 10.** `live_shared_harness.cpp`
   still capped the helper at ABI 9, so `vultra_bench --translation-live-shared`
   could not use the shipped helper. It returned `helper ABI is not 3-9`.
2. **Medium — evidence provenance.** The reviewed evidence commit used a dirty
   build and lacked the raw environment file. A later re-pin provided a clean
   build (`acc052391138`) and `run-environment.txt`.
3. **Low/Medium — review acceptance wording.** T-135 combined increment 1 and
   increment 2 but carried increment 1’s “review accepted round 3” into the
   color-import row.

Low findings: ignored `vkInvalidateMappedMemoryRanges` result, untested
DXGI→VK format mapping, missing overflow guard, ambiguous `shader-report.json`
exit code, stale ABI-3/4 CLI labels.

## Fixes applied

- `LiveSharedHelperAbiSupported(3-10)` is shared by the harness and tests;
  ABI 2 and 11 are rejected. CLI/help/error labels now say ABI-3+/4+.
- 20MTD standalone harness run with the ABI 10 helper: `outcome=validated`,
  `helper_abi=10`, `checksum_match=true`, `reference_match=true`,
  `validation_errors=0`.
- `vkInvalidateMappedMemoryRanges` is checked and fails closed.
- DXGI→VK mapping is extracted as `DxgiColorFormatToVk` and unit-tested for
  formats 28/29/87/88 and unsupported/null input.
- KMT color dimensions are bounds/overflow checked.
- Color-import evidence re-pinned to clean build `acc052391138`;
  `run-environment.txt` records staging and validation.
- Shader report’s game-termination `exit_code=1` is documented as the harness
  threshold, not a helper failure.
- 146/146 unit tests pass. CTest is 2/3 because Smart App Control blocks the
  unsigned bad-ABI addon test DLL; this is an environment policy block.

## Evidence

- `docs/benchmarks/2026-12-10-aperture-color-import/` — clean import run,
  match=1, 0 validation errors, harness ABI 10 JSON.
- `docs/benchmarks/2026-12-10-aperture-msaa-preflight/` — increment 1.

## Round 2 — evidence fixes applied

- The committed harness JSON now comes from clean build `6611ee6f0e26` with
  `--validation`: `validation_requested=true`, `validation_enabled=true`,
  `checksum_match=true`, `reference_match=true`, `validation_errors=0`.
- 146/146 unit tests pass; CTest is 2/3 because Smart App Control blocks the
  unsigned bad-ABI addon test DLL.
- TASKS/PROJECT scope “round 3” to increment 1 and record increment 2 review
  fixes separately.
- BENCHMARKS/CHANGELOG test counts and fixture naming corrected.
- The Aperture sprite is still not rendered into the imported image, written
  back or compared against the live post-draw target.

## Round 3 — accept

Final evidence check accepted with no material findings. The committed
validation-enabled harness JSON, clean import build, test-count/CTest caveat and
scope wording match the evidence. T-135 increment 2 is accepted as experimental;
the sprite render/writeback and final-frame comparison remain future work.
