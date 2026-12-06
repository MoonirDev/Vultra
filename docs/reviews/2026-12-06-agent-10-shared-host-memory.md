# Independent review — Shared-host-memory cross-device baseline

- Date: 2026-12-06
- Reviewer role: Agent 10 (Security / Compatibility / Review)
- Reviewed commits: `6a2057e` (implementation), `27a9e57` (docs/reports)
- Verdict at review time: **Conditional acceptance as an experimental
  shared-host-memory baseline**. No Critical or High findings. Two Medium
  launcher/documentation issues required fixes before merge.

This is a direct shared-host-memory path, not peer-to-peer. Both GPUs still
access host memory over PCIe.

## Verified at review time

- Both logical devices enable `VK_EXT_external_memory_host`.
- Host pointer and allocation size are aligned to
  `minImportedHostPointerAlignment` (4,096 bytes here).
- Memory type is the intersection of host-pointer properties and buffer
  requirements, requiring `HOST_VISIBLE | HOST_COHERENT`.
- `VkExternalMemoryBufferCreateInfo` uses `HOST_ALLOCATION_BIT_EXT`;
  `VkImportMemoryHostPointerInfoEXT` is chained to `VkMemoryAllocateInfo`.
- `SamePhysicalDevice` rejects physical-device/UUID/LUID matches, so the same
  allocation is imported into two different physical devices.
- Imported memory is freed before the `VirtualAlloc` block; cleanup waits for
  both devices and destroys buffers before freeing memory.
- Shared host bytes and destination staging are both compared byte-for-byte.
- One uncounted warm-up, five measured iterations; write = source GPU -> shared
  host, read = shared host -> destination GPU; setup and verification excluded.
- All 16 archived reports: validation enabled, both content flags true, 5/5
  iterations, 1 warm-up, alignment 4096, build
  `2026-12-06T18:55:00Z 6a2057e25320`.
- After the fixes, the reports were regenerated from build
  `2026-12-06T19:17:55Z 651338a0e52d`; the current archived set uses that build.
- Tests: 22/22; CTest 1/1.
- Hardware re-runs on all four directions: exit 0, both content flags true, no
  VUID/validation output. Rates varied 3,555-4,173 MiB/s.
- CLI: success 0; unknown/duplicate/one/three GPUs and mode mixes exit 2.

## Findings and disposition

| ID | Severity | Finding | Disposition |
|----|----------|---------|-------------|
| M1 | Medium | `bridge-host-` is a prefix of `bridge-host-memory-`; `FindReportsByPrefix` matched both, so HostBridge discovery read shared-host-memory reports, rejected them by `tool`, and logged misleading warnings. | **Fixed.** Discovery now requires a timestamp digit after the prefix, so the two selectors are disjoint. A regression test creates both report types and asserts HostBridge discovery returns only `bridge-host-*`. |
| M2 | Medium | Stale text in the host-staged BENCHMARKS section and ADR-020 still said shared system-memory heaps were unimplemented. | **Fixed.** Shared host memory now points to T-040; true P2P points to T-042. |
| L1 | Low | Final-state verification could be masked by warm-up data if a measured copy silently did nothing. | **Fixed.** After warm-up, shared host memory and the destination buffer are poisoned; measured copies must overwrite the poison. |
| L2 | Low | `attempted` was set before extension/importability checks, so unsupported reports claimed `shared-host-memory` identity. | **Fixed.** `attempted` is set after support/alignment checks; unsupported reports use `mechanism/pair_kind/handle_type = none`. |
| L3 | Low | Launcher parser accepted any nonzero schema and did not validate identity fields; the card used `content_match` alone. | **Fixed.** Schema must be 1; mechanism/pair/handle must be consistent with `attempted`; the card uses `success`. |
| L4 | Low | ADR-021 was marked accepted while README/ROADMAP/PROJECT_STATE said pending review; README called shared host memory a fallback; historical review record had stale T-040 text. | **Fixed.** ADR-021 was made conditional pending T-043 and is now accepted after the follow-up; wording distinguishes the host-staging fallback from the alternative shared-host path; historical T-040 text corrected. |
| L5 | Low | No parser, CLI exit-code, prefix-collision or forced failure tests. | **Partially fixed.** Prefix-collision regression added; parser/CLI/failure-injection remain backlog. |
| L6 | Low | Destination host-pointer properties were queried before the source import. | **Fixed.** Destination properties are queried after the source import. |
| L7 | Low | 4 MiB synchronous copies are latency/cache-influenced; docs did not state this; AMD has no UUID. | **Fixed.** Docs call the rates effective probe rates, note the 4 MiB/cache/latency caveat and AMD UUID gap. |
| L8 | Low | Validation logs are not archived, so "no VUID" is not reproducible from JSON alone. | **Documented.** The docs state that no-VUID claims come from run logs and review re-runs. |

## Remaining gaps

- Launcher GUI button/card behavior was code-reviewed, not exercised
  interactively.
- Failure exit 3 and setup-failed exit 2 were code-reviewed, not forced.
- Non-coherent memory, multiple imports into one physical device, 4+ GPUs and
  non-Windows hosts remain untested.
- Validation logs are not archived.
- The 4 MiB working set is small and cache/latency-influenced; rates are not
  steady-state link bandwidth.

## Follow-up review (T-043)

Verdict: **Accept as an experimental shared-host-memory baseline.** No
Critical, High or Medium findings remained.

Verified:

- `bridge-host-` discovery no longer matches `bridge-host-memory-`; the
  prefix-collision regression test passes.
- Host-staged BENCHMARKS text and ADR-020 point shared host memory to T-040 and
  true P2P to T-042.
- Post-warm-up poisoning is present; all 16 reports still show both content
  flags true.
- Unsupported reports use `attempted=false` and
  `mechanism/pair_kind/handle_type = none`; successful reports use the
  shared-host-memory identity.
- Parser requires schema 1 and consistent identity fields; the card uses
  `success`.
- Destination host-pointer properties are re-queried after the source import.
- Docs record the 4 MiB/cache/latency caveat, AMD UUID gap and unarchived
  validation logs.
- Build, 22/22 tests, CTest 1/1, a fresh validation run and all 16 archived
  reports (build `651338a0e52d`) are consistent.

Remaining Low residuals: the launcher status line still keys off
`content_match` rather than `success`; the parser does not cross-check
`success` against `outcome` and content flags; old schema-1 unsupported reports
from build `6a2057e` use `handle_type=HOST_ALLOCATION` and would be rejected by
the stricter parser (no such archived report exists); the ADR-021 title was
ambiguous and has been renamed. These do not block experimental acceptance.
