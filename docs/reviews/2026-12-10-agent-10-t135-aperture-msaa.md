# Independent review — T-135 Aperture 4x MSAA sRGB capture/preflight

Reviewer: Agent 10 (independent review)
Date: 2026-12-10
Scope: `swapchain_wrapper.hpp` MSAA capture, `device_wrapper.hpp` Aperture
preflight, evidence and documentation.

## Round 1 — accept with required fixes

Source findings: none material. MSAA is resolved only when
`SampleDesc.Count > 1`; resolve/staging descriptors are single-sample; resources
are released; `TEXTURE2DMS` is accepted only for the opt-in preflight; normal
postdraw behavior is unchanged when the flag is absent; NT handles are closed,
the legacy KMT handle stays resource-owned, and the original draw still runs.
`vultra_tests.exe`: 145/145 pass.

Required fixes were evidence/claim precision:

1. The raw preflight log was named in the README but ignored by `.gitignore`.
2. “Source 2 presents after every draw” was not evidenced by the preflight run.
3. “Proves D3D11 resolve” overstated the void `ResolveSubresource` call.
4. “0 errors” needed to be scoped to “0 capture errors.”
5. The tested-adapter claim needed to be recorded in the artifacts.
6. T-135 was in Completed without a review link.

Lower notes: commit message said 12 frames while docs said 11; README said the
preflight ran after the real draw when it prepares before it; `preflight.json`
is a shader report, not a preflight record; failure HRESULTs could be
misleading; no synthetic MSAA regression test.

## Fixes applied

- `preflight-draw.txt` is a tracked raw log; `.txt` avoids the `*.log` ignore.
- `run-environment.txt` records the exact commands/environment; `run-summary.json`
  records build, adapter, capture, preflight and test results.
- The preflight logs `start` parameters, adapter LUID/vendor/device, and the
  failing stage for NT/legacy handle attempts.
- Docs say the preflight calls `ResolveSubresource` and obtains a shared handle,
  but does not read back or validate resolved contents. It uses global ordinal
  10; no claim is made about why frame matching would fail.
- Aperture “0 errors” is scoped to “0 capture errors.”
- The adapter is recorded as RTX 5060, LUID `00000000:000104dd`, vendor
  `0x10de`, device `0x2d05`.
- `preflight-draw.txt` and `run-summary.json` give the raw and structured run
  record; `preflight.json` is labeled as the shader-capture report.
- Commit message frame-count mismatch is documented in this review; history is
  not rewritten.

Final clean evidence build: `2026-12-10T13:42:04Z 26a05ec9144c`. Real run:
12 frames, format 29, 0 capture errors, checksums
`0xd395e456e4e72325`/`0x3f6f41105ca8d063`; full draw-10 manifest with
`rtv_samples=4` and full-target scissor; preflight
`nt-unavailable stage=create-texture hr=0x80070057` then
`resolved-legacy 1280x720 format=29 samples=4`.

Remaining limits: no Vulkan import/open, no sprite replacement, no
final-frame comparison, one adapter/title, and no synthetic MSAA regression
test.

## Round 2 — accept with required fixes (comment/documentation only)

Re-review confirmed the six evidence/claim fixes. The implementation is
accepted as experimental; two residual wording/provenance fixes were required
and were applied in the final documentation/evidence commit. A round-3 final
check was requested. Aperture remains a D3D11 capture + resolve +
shared-handle milestone, not a Vulkan import or sprite replacement.

## Round 3 — accept

Final check confirmed all required evidence/claim fixes are closed: neutral
source comment, scoped resolve wording, per-run timestamps/provenance, precise
NT-handle rejection wording, accurate failure HRESULTs and recorded review
status. `vultra_tests.exe`: 145/145 pass. T-135 is accepted as experimental;
the documented limits remain (no Vulkan import, sprite replacement,
final-frame comparison, cross-vendor coverage or synthetic MSAA test).

