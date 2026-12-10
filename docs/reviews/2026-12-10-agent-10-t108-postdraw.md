# Agent 10 review: T-108 ABI 4 GPU flag and post-draw overwrite

Date: 2026-12-10
Reviewer: Agent 10 (independent review subagent)
Scope: commit `32fa0e1`, with `edf6a1b` noted as a partial fix
Verdict: **reject as-is** for postdraw acceptance. The ABI 4 flag helper and
harness were accepted as experimental; the opt-in post-draw proxy and evidence
required changes. Fix set `619b911` addresses the findings; re-review requested.

## High

### H1 - sRGB/typeless RTV corruption

The post-draw path accepted typeless/sRGB targets but created the SRV as UNORM,
so a typeless resource viewed through an sRGB RTV would be re-encoded. The
E-1 commit added RTV-format-aware SRV selection, but did not validate the RTV
format.

**Fix:** the post-draw path now rejects any RTV whose format does not equal the
captured format (`28`). sRGB postdraw is explicitly unsupported rather than
silently color-shifted. `edf6a1b` keeps the format-aware SRV selection for a
future supported path.

## Medium

### M1 - color texture bind flags

The post-draw shared color texture used `SHADER_RESOURCE` only while the helper
imported it for color attachment.

**Fix:** `D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE`, matching the
pre-draw path and harness.

### M2 - missing D3D adapter LUID

The flagged helper call passed `has_adapter_luid=0`.

**Fix:** query the D3D device's DXGI adapter LUID and pass it with
`has_adapter_luid=1`; fail prepare if it cannot be resolved.

### M3 - conditional branches not proven

Both the correct and wrong non-poison captures equal `rtv_after.bin`, so they
could not distinguish overwrite from discard.

**Fix:** added test-only `VULTRA_LIVE_RENDER_POSTDRAW_POISON=1` (clear the RTV
before the pass) and a test-only 1-byte flag read. Correct expected: flag=1 and
the target becomes the exact snapshot. Wrong expected: flag=0 and all
2,073,600 pixels remain the poison color. Production mode reads neither back.

### M4 - incomplete state save/restore

VS/PS class instances, GS/HS/DS, predication and zero-viewport state were not
restored.

**Fix:** save/restore class-instance arrays, GS/HS/DS, predication, viewport
count (including zero) and scissor rects around the injected draw.

### M5 - evidence provenance

The reviewed commit contained dirty-build evidence.

**Fix:** evidence is re-pinned to `edf6a1b` and will be re-pinned again after the
review fixes. The 8 MB target capture remains outside the repository; hashes
and mismatch counts are archived.

### M6 - K-053 heading corrupted

The K-052a insertion removed the K-053 heading.

**Fix:** restored K-053 and documented the postdraw limits under K-052a.

### M7 - "ABI 3 regression" wording

No live ABI 3 helper was run.

**Fix:** docs now say "pre-draw checksum gate under ABI 4" and the evidence
records `helper_abi=4`.

## Low findings addressed

- Harness JSON note now says ABI-3/4.
- BENCHMARKS distinguishes the default pre-draw 16-byte readback from the
  production postdraw path.
- POSTDRAW is documented as requiring `VULTRA_LIVE_RENDER=1`.
- Added flagged-export negative cases: null flag handle, bad format, bad extent
  and wrong LUID.
- `ExternalLiveAbiSupported` comment no longer says ABI 3 only.
- sRGB and non-`DrawIndexed` postdraw are documented as
  unsupported/untested.

## Re-review

The re-review of `619b911`/`26768f7` **accepted the fix set as experimental for
the T-108 one-draw scope** with no Critical/High/Medium findings. Remaining
Lows were addressed in the final pass (commit `07af3eb`):

- The injected fullscreen draw now calls the saved original `Draw`, so it no
  longer re-enters the hook, increments the draw ordinal or pollutes
  `VULTRA_DRAW_FULL_*` capture filters.
- Predication is disabled before the test poison clear, and the test target
  capture happens before predication is restored.
- The target now also requires `ArraySize == 1`.
- K-052a records the experimental acceptance.

Zero-viewport/class-instance restoration remains code-inspected without a
dedicated test (documented residual).

## sRGB expansion re-review (e1211bb)

Verdict: **conditional accept** of the ABI 4 sRGB/format-guard code; reject the
"second draw with depth/blend state coverage" claim as stated.

- sRGB helper/harness path is correct for one uniform opaque sRGB attachment
  encode. The fixture is a standard encoding, not circular, but narrow.
- Draw 4 has `rtv_changed=false`; its before/after and draw 1's after share the
  same SHA. The exact match proves draw-ordinal/argument matching and manifest
  parsing, not a distinct visual/state replay. Depth is ALWAYS/no-write and the
  generic replay has no depth attachment. Draw 4 must not satisfy ADR-061
  criterion 2 or 4.
- M1: the ABI 3 CPU shared path lacked the manifest-format guard. Fixed by an
  explicit UNORM-only capture check.
- M2: ADR-061 conflated zero-readback with zero-upload. Corrected.
- M3: K-052a's stale "sRGB rejected" text corrected.
- M4: this addendum separates the old one-draw acceptance from the sRGB
  expansion review.
- M5: added `SharedCaptureFormatMatches` tests for 28/29 mismatches and invalid
  formats.
- M6: draw-4/sRGB input fixtures remain outside the repository; manifests and
  commands are documented, and the 8 MB targets remain archived by hash only.

Residual Lows: the sRGB fixture is a uniform opaque color; sRGB sampling,
partial alpha and nonzero-before blending are untested; draw-4 lacks a poison
control; the future sRGB proxy poison clear needs sRGB-aware expectations.

Fix set `aae2475` closes M1-M6 and reclassifies draw 4; residual Lows remain as
documented.


## Re-review request

The ABI 4 flag helper/harness remains accepted as experimental. Re-review the
postdraw fix set for H1, M1-M4, M6-M7 and the poison-control evidence.
