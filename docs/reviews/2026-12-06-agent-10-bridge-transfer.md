# Independent review — Bridge transfer probe

- Date: 2026-12-06
- Reviewer role: Agent 10 (Security / Compatibility / Review)
- Reviewed commits: `9ad26eb` (transfer probe), `6c3fab6` (reports/docs)
- Verdict at review time: **Reject in current form**. The probe used an invalid
  `vkGetMemoryWin32HandlePropertiesKHR` call for `OPAQUE_WIN32` and attempted
  cross-physical-device imports that Vulkan forbids. The negative result was
  therefore not a valid driver finding.

This record summarizes the findings and the implementer's response. The
reviewer did not approve the response; a follow-up review is still required.

## Findings and disposition

| ID | Severity | Finding | Disposition |
|----|----------|---------|-------------|
| C1 | Critical | `vkGetMemoryWin32HandlePropertiesKHR` was called with `OPAQUE_WIN32`, forbidden by VUID 00666. NVIDIA returned `-3`; import was never attempted. | **Fixed.** The call is removed. Same-device import reuses the source allocation size/memory type per VUID 01743. |
| C2 | Critical | Cross-physical-device `OPAQUE_WIN32` import is invalid (VUID 00659/00644). The default pair attempted it. | **Fixed.** The probe now requires same-physical-device pairs; cross-device is rejected with an explicit unsupported result. Cross-device needs a different mechanism (T-037). |
| H1 | High | Import allocation size/type were not guaranteed to match the export. | **Fixed.** `BufferResource` records the source allocation size/type; import uses them and checks destination requirements. |
| H2 | High | CPU fallback copied into a `TRANSFER_SRC`-only buffer (VUID 00120). | **Fixed.** Source staging now has `TRANSFER_SRC | TRANSFER_DST`; all three same-device reports are validation-clean. |
| H3 | High | Docs propagated the invalid negative result. | **Fixed.** Docs now state `OPAQUE_WIN32` is same-device only and report positive same-device results. |
| H4 | High | Setup failures returned exit 3 instead of 2. | **Fixed.** `setup_complete`/`outcome` distinguish setup failure; CLI maps setup/unsupported to 2. |
| H5 | High | CPU baseline errors could invalidate external success or falsely verify fallback. | **Fixed.** External success is computed before the baseline; baseline errors are separate; fallback is valid only after all iterations complete. |
| M1 | Medium | No external-buffer capability/dedicated-only check. | **Partially addressed.** The probe is restricted to same-device OPAQUE_WIN32 and reuses allocation metadata; a future capability check remains backlog. |
| M2 | Medium | Source properties failure was overwritten. | **Fixed.** The invalid properties call is removed; source/destination outcomes are separate fields. |
| M3 | Medium | `fallback_used` was true on external success. | **Fixed.** `cpu_baseline_measured` and `fallback_used` are separate; fallback_used is true only when external fails. |
| M4 | Medium | Missing reproducibility metadata. | **Fixed.** Reports include iterations, handle type, pair kind, UUIDs, driver versions, validation state, import memory type/size and outcome. |
| M5 | Medium | Units/timing mismatch. | **Fixed.** Reports use `*_mib_per_s` and `*_median_ms`; docs explain the two-copy round trip. |
| M6 | Medium | Tests only covered JSON shape. | **Improved.** Failure/fallback JSON and outcome are tested; hardware paths remain manual. |
| M7 | Medium | Import could be copy-on-import rather than sharing. | **Open.** The probe validates import/readback, not aliasing. Documented as such. |
| M8 | Medium | Same-device control used one logical device. | **Fixed.** The control now creates two logical devices from the same physical GPU. |

## Verification of the corrected probe

- Release build with `/W4 /WX`: pass.
- Unit tests: 17/17 pass; CTest 1/1 pass.
- Same-device AMD, RTX 5060 and RTX 3050: export/import success, content match,
  validation enabled, no VUID errors.
- Reports: `docs/benchmarks/2026-12-06-bridge-transfer-*-same-device.json`.
- Invalid cross-device reports were removed; cross-device `OPAQUE_WIN32` is not
  attempted.

## Follow-up review (T-038)

The corrected same-device probe was re-reviewed. Verdict: **conditional
experimental acceptance**. The reviewer confirmed:

- no `vkGetMemoryWin32HandlePropertiesKHR` call remains;
- `OPAQUE_WIN32` is same-physical-device only and cross-device is never
  attempted;
- source allocation size/type are reused for import;
- staging usage is validation-clean; all three same-device runs report
  `validation_enabled=true` and no VUID errors;
- outcome/exit mapping, external-vs-baseline error separation and metadata are
  correct;
- no Critical/High code issue remains.

The only condition was two stale `BENCHMARKS.md` cross-device claims, which have
been corrected, plus distinguishing the benchmark/launcher review status from
the Bridge probe review. The probe is accepted as an experimental same-device
probe, not a production or cross-device transfer path.

## Remaining gaps

- Aliasing vs copy-on-import is not proven (M7). Describe the result as
  import/readback validation, not payload sharing.
- No external-buffer capability/dedicated-only precheck; current GPUs are
  compatible, but this is a portability gap.
- Cross-device transfer needs a different mechanism (T-037); CPU staging remains
  the fallback.
- Hardware fallback-only/failed paths are not exercised; tests cover success and
  fallback JSON only.
- Hardware path has no automated test.
