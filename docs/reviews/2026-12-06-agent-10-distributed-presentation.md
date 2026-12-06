# Independent review — distributed presentation

- Date: 2026-12-06
- Reviewer role: Agent 10 (Security / Compatibility / Review)
- Reviewed commits: `e5553ae`, `7f2479d`, plus validation fixes `b9e0e4b`,
  `4a6464f`, docs `4da1d28`
- Verdict: **Conditional acceptance** as an experimental one-shot distributed
  presentation probe. No Critical/High issues; three Medium validation/reporting
  issues were fixed. Follow-up verification is T-059.

## Verified

- Release build `2026-12-06T22:46:29Z b9e0e4ba084e`; 41/41 tests and CTest 1/1 at
  review; `/W4 /WX`.
- Validation-layer run at 1280x720 exits 0, presents, readback matches, and the
  log has no VUID/validation errors after `b9e0e4b`.
- Archived report matches a fresh run except timestamp; build ID and validation
  fields are correct.
- Forced single-GPU fallback presents successfully and records
  `fallback_used=true`, `distributed_validated=false`.
- CLI exclusivity, dimensions, presentation support, lifecycle cleanup and
  no-game-process scope verified.

## Findings and disposition

| ID | Severity | Finding | Disposition |
|----|----------|---------|-------------|
| M1 | Medium | Readback was compared to the swizzled upload buffer, not the composed frame; a wrong swizzle could pass. | **Fixed.** The presenter computes `composed_checksum` from the input pixels and `upload_checksum` from the swizzled upload; readback is converted back to RGBA and compared to the composed source. The CLI also cross-checks `composed_checksum` against the render result's checksum (`composed_checksum_match`). |
| M2 | Medium | `presented-validated` could be emitted when readback was skipped. | **Fixed.** Added `validation_attempted`/`validated`; `success` requires presented + validated. Skipped readback yields `presented-unvalidated` and exit 3. |
| M3 | Medium | The fallback report discarded the distributed failure and mislabeled the fallback. | **Fixed.** The report preserves `distributed_status`/`message`/`mismatched_pixels` and adds `fallback_status`/`message`/`mismatched_pixels`, `presented_render_*`, `presented_reference_gpu` and `composed_checksum_match`. A successful fallback still exits 0 but clearly records `distributed_validated=false`. |
| L4 | Low | Stale docs said presentation was not implemented; K-036 described the fallback incorrectly; validation/readback wording was imprecise. | **Fixed.** README, BENCHMARKS, KNOWN_ISSUES, PROJECT_STATE and COMPATIBILITY now describe the one-shot host-composed probe, conditional readback and render-validation-only fallback. |
| L5 | Low | Swapchain capability guards were incomplete (composite alpha, zero extent, single-undefined format, TRANSFER_DST). | **Fixed.** Guards added; composite alpha is chosen from supported bits. |
| L6 | Low | Window class cleanup was success-path-only; image view creation was forced for transfer-only images; surface function pointers were not checked. | **Fixed.** A `WindowCleanup` guard destroys/unregisters on every path; `CreateImage2D` has an optional view; surface/device function pointers are checked. |
| L7 | Low | Fallback evidence/test gaps; `composed_output` not cleared; iterations/quick/GPU-index behavior undocumented or inconsistent. | **Fixed.** Fallback report archived; `composed_output` cleared on entry; `--quick` dimensions honored; GPU indices validated with exit 2; help text updated; unvalidated JSON test added (42 tests). |

## Remaining gaps

- One synchronous frame only; no continuous loop, frame pacing or
  resize/out-of-date recreation.
- Host round-trip composition is not a zero-copy production path.
- Readback is skipped when the extent/usage does not allow it; the outcome is
  then `presented-unvalidated`.
- No game process, translation, VGIR, AFR/SFR/RPD/AMGR/HDR, overlay, SDK or game
  compatibility is implemented or claimed.

## Follow-up

T-059 verified the M1-M3 and Low fixes:

- Composed-frame readback validation, composed/upload/readback checksums and
  `composed_checksum_match` are correct; a wrong swizzle cannot pass.
- `validation_attempted`/`validated` gate success; skipped readback yields
  `presented-unvalidated` and exit 3.
- Fallback reports preserve the distributed status/message/mismatch count and
  add explicit fallback/presented-render fields.
- Capability guards, `WindowCleanup`, optional image views, `--quick`
  dimensions, GPU-index exit 2 and the unvalidated test are present.
- 42/42 tests, CTest 1/1, `/W4 /WX`; both archived reports reproduce.

Three Low residuals were raised and fixed: device swapchain function pointers
are now checked, the `RegisterClassW`-success/`CreateWindowExW`-failure path
unregisters the class, and the fallback message no longer says multi-GPU was
disabled by configuration.

**Verdict: T-058 fixes verified; accepted as an experimental one-shot
distributed presentation probe.** No Critical/High/Medium findings remain.
