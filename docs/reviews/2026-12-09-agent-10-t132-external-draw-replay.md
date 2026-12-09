# Independent review - T-132 external-backend full-draw replay

Date: 2026-12-09
Reviewer: independent Agent 10 review pass
Scope: T-132 implementation (`8b23687`) and evidence (`5356a0b`), with follow-up
hardening applied after the review.

## Verdict

Conditional accept for the documented one-draw experimental scope. No Critical
or High findings. The review independently reproduced the external replay
(`max_delta=0`, zero mismatched pixels, both checksums `0xd3bee66eb0f86325`,
`validation_clean=true`, `denorm_flush_fallback=true`), the hand-written replay,
the fail-closed no-backend case and the missing-inventory case. It also verified
the backend identity, DXBC sizes/hashes and committed SPIR-V hashes.

## Findings and resolution

| ID | Finding | Resolution |
|---|---|---|
| M1 | `replay.json` reported zero `start_index`, `base_vertex` and viewport despite the capture using 6, 768 and 1920x1080. | `RunCapturedDrawReplay` now copies all four fields (plus `rtv_samples`) from `CapturedDrawData`; the report test checks them. |
| M2 | Docs said the bound UBOs were 48/176/368 bytes, but `LoadCapturedDraw` truncates to the declared 48/64/336-byte views. | Corrected BENCHMARKS, CHANGELOG, TASKS, DXBC_BACKEND and the evidence README; captured files are noted separately. |
| M3 | Inventory matching trusted the manifest hash without verifying the loaded file. | `LoadShaderFromInventory` now requires a complete `ReadShaderInventory`, parses and checks the declared size, recomputes FNV-1a and compares the hash, and rejects unsafe filenames. |
| M4 | `validation_clean` defaulted true and was not set on early failures; early render failure could leave `outcome="game-draw-replay"`. | It starts as `!validation`, is computed again on success, early render failure sets `failed`, and normal validation failure no longer reports `game-draw-replayed`. Added a missing-inventory regression test. |
| L1 | The run log did not contain validation/exit results. | The evidence README now states that `replay.json` is the machine result record and the log records Vulkan setup/denorm handling; a derived `verification.txt` records the key result fields. |
| L2 | Path safety was weaker than the existing inventory helper. | Reuses `ReadShaderInventory` and rejects `.`/`..`/separators/`:`. |
| L3 | Stale “no real game draw” wording. | Updated PROJECT_STATE and DXBC_BACKEND. |
| L4 | “Hand-written path unchanged” was too broad because validation now gates both branches. | Evidence README now says the render path is unchanged while `validation_clean` gates both branches. |
| L5 | `--gpus` is ignored by the textured/external draw replay. | Documented as a current limitation; selection remains the first usable GPU. |
| L6 | Coverage gaps in report fields and early-failure validation state. | Added report-field checks, a missing-inventory test and more remap boundary cases. |
| L7 | Validation count is vacuous if the debug messenger is unavailable. | Not changed; the successful run reports `validation_enabled=true` and count 0. Tracking remains for a future validation-messenger check. |

## Remaining limits

- One draw from one game; not a full frame or general compatibility.
- Secondary MIT `dxbc-spirv`; `vkd3d-compiler` remains unexercised.
- The PS remap and UBO layout assumptions are specific to this dxbc-spirv output.
- The denorm fix-up is a compatibility path, not exact float-control semantics.
