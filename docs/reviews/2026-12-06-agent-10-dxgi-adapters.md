# Independent review — read-only DXGI adapter probe

- Date: 2026-12-06
- Reviewer role: Agent 10 (Security / Compatibility / Review)
- Reviewed commits: `31ae24a` (probe), `5dada46` (report)
- Verdict: **Accept as a read-only DXGI adapter probe.** No Critical, High or
  Medium findings.

## Verified

- `CreateDXGIFactory1(IID_PPV_ARGS(...))`, `EnumAdapters1` termination on
  `DXGI_ERROR_NOT_FOUND`, `GetDesc1`, and COM release on success/error paths.
- LUID, memory-field widths, vendor/device/subsystem IDs, revision and
  software/remote flags are correct.
- No D3D device, swapchain, rendering context, window, hook, injection,
  registry write, system modification or game process.
- `--translation-adapters` is included in translation-mode conflict checks,
  exits 0 on success, 2 on report-write failure and 3 on enumeration failure;
  runs without Vulkan.
- Report fields, `adapter_count`, build ID and note are coherent; a fresh run
  reproduces the archived report except the timestamp.
- 34/34 tests and CTest 1/1 at the reviewed commit; `/W4 /WX`.
- Docs describe read-only enumeration; T-052 feature levels remain deferred.

## Findings and disposition

| ID | Severity | Finding | Disposition |
|----|----------|---------|-------------|
| L1 | Low | LUID used `%08X-%08X`, inconsistent with the existing `%016llX` project format. | **Fixed.** LUID is now a single 16-hex string; the JSON-shape test uses a nonzero high half. |
| L2 | Low | Coverage omitted several serialized fields and had no failure-shape test. | **Fixed.** Added assertions for index, device/subsystem IDs, revision, both system-memory fields and flags, plus a `dxgi_probe_failure_json` test. |
| L3 | Low | `dxgi_probe_runs` asserted a non-empty adapter list, which is environment-dependent. | **Fixed.** It checks successful enumeration and validates fields when adapters are present. |
| L4 | Low | CLI help omitted adapter failure exit 3; `GetDesc1` error omitted HRESULT; the adapter report prefix was a literal. | **Fixed.** Help text, HRESULT detail and the shared `reports::Prefix` constant are used. |

## Remaining gaps

- No device creation, feature-level query, proxy/interception or game
  execution.
- DXGI adapter VRAM is the adapter-reported dedicated/shared memory, not a
  Vulkan heap total.
- Zero adapters would be reported as `success=true` with an empty array and
  `adapter_count=0`; the count is explicit and no capability is implied.

No tracked files were modified during this review.
