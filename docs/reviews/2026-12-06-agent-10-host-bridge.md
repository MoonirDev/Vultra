# Independent review — Host-staged cross-device baseline

- Date: 2026-12-06
- Reviewer role: Agent 10 (Security / Compatibility / Review)
- Reviewed commits: `d70a3f1` (implementation), `83b8a04` (docs/reports)
- Verdict at review time: **Conditional acceptance as an experimental
  host-staged baseline**. No Critical/High mechanism defect. Two Medium launcher
  defects, one Medium provenance claim and several Low findings required fixes
  before merge.

This is **not** a peer-to-peer path. The reviewer confirmed the implementation
uses source GPU readback -> host copy -> destination GPU upload, verifies the
destination bytes, and never attempts cross-device `OPAQUE_WIN32` imports.

## Verified at review time

- Source/destination are distinct physical devices with distinct UUIDs.
- All buffers use `TRANSFER_SRC | TRANSFER_DST` where required; staging is
  `HOST_VISIBLE | HOST_COHERENT` and persistently mapped.
- Each GPU copy is submitted and `vkDeviceWaitIdle` is called before host access.
- Cleanup waits both devices idle before destroying buffers.
- One uncounted warm-up and five measured iterations; setup upload and final
  verification readback excluded from timing.
- `mib_per_s = 4 MiB / total median`; a fresh rerun's components summed exactly
  to its total (0.2459 + 0.4828 + 0.7861 = 1.5148 ms; 2,640.6 MiB/s).
- Archived reports include source/destination index, name, UUID, driver,
  mechanism, pair kind, bytes, iterations, warm-up, validation flag, component
  medians/rates, outcome and error. Build ID
  `2026-12-06T18:16:57Z d70a3f16844b` matched `d70a3f1`.
- Fresh `--gpus 1,0 --iterations 5 --validation` run: exit 0, content match,
  no VUID/validation errors.
- CLI matrix: unknown/one/duplicate/three GPU indices and all mode conflicts
  return exit 2; success returns 0; `failed` maps to 3 by inspection.
- `vultra_tests`: 19/19; CTest 1/1.
- Launcher integration was code-inspected only; the UI was not launched.

## Findings and disposition

| ID | Severity | Finding | Disposition |
|----|----------|---------|-------------|
| M1 | Medium | Host-bridge reports were named `benchmark-*.json`; `LoadLatestReport` scanned that prefix and could not parse a host-bridge report, so a restart could hide the previous benchmark summary. | **Fixed.** Reports now use a distinct `bridge-host-` prefix; discovery is prefix-based and skips unreadable newest files; the launcher also loads the latest host-bridge report. Regression test added. |
| M2 | Medium | Stale text in `BENCHMARKS.md` and `DECISIONS.md` still said a valid cross-device mechanism was unimplemented or pointed at T-037. | **Fixed at review time.** Direct mechanisms then pointed to T-040; T-037 is described as the measured host-staged fallback. T-040 is now shared host memory and true P2P is T-042. Historical changelog wording corrected. |
| M3 | Medium | The docs claimed the archived report was the median of three runs, but only one JSON per direction was archived. | **Fixed.** All three runs per direction are archived; the median run is identified and the run-by-run rates are recorded. |
| L1 | Low | Unsupported reports still wrote `pair_kind=cross-physical-device`, `mechanism=host-staged` and `iterations=5` with no pair/iteration. | **Fixed.** Unsupported reports use `mechanism=none`, `pair_kind=none`; reports now include `completed_iterations` (0 on unsupported). |
| L2 | Low | Distinct-device enforcement compared only GPU indices. | **Fixed.** The probe rejects equal physical-device handles, equal UUIDs or equal LUIDs. |
| L3 | Low | `ParseHostBridgeReport` accepted any JSON object and a failed new run could leave an old validated card visible. | **Fixed.** The parser requires `tool=vultra_bridge_host` and a schema; parse failure clears the card. |
| L4 | Low | The host-bridge action was only on the Benchmark page, while the commit message said dashboard. | **Fixed.** A `Run bridge` action is now on the Dashboard as well. |
| L5 | Low | Content verification covers only the final iteration. | **Accepted as documented.** The docs say the final destination buffer is verified; per-iteration verification would add overhead and is future work. |
| L6 | Low | No runtime content-mismatch injection or CLI exit-code tests; launcher parser/auto-load coverage was missing. | **Partially fixed.** Report prefix/discovery regression test added; runtime failure injection and full CLI tests remain backlog. |
| L7 | Low | Reports record validation enabled but not a VUID-clean flag; logs are not archived. | **Accepted as a documented limitation.** The review rerun and all archived run logs were checked manually. |
| L8 | Low | Component medians may not sum to the total median; summary docs rounded MiB/s to GiB/s too high. | **Fixed.** Docs explain independent component medians and use measured MiB/s values. |

## Remaining gaps

- The reviewer reran one direction with validation; the final archived set
  contains three runs per direction from the fixed build, all content-exact
  with validation enabled.
- No runtime content-mismatch/failure injection; exit 3 is code-inspected.
- Launcher UI was not exercised by the reviewer; report prefix/selection is
  unit-tested, while the parser and auto-load fallback are code-inspected and
  manual.
- Hardware coverage is one machine with three GPUs; 4+ GPUs, discrete
  AMD/Intel, eGPU and hybrid configurations are untested.
- Validation logs are not archived, so "no VUID errors" is not reproducible
  from the JSON alone.

## Follow-up review (T-041)

Verdict: **Accept as an experimental host-staged cross-device baseline.** No
Critical, High or Medium findings remained. The reviewer verified:

- `bridge-host-` report naming, prefix discovery, newest-first selection,
  unreadable-report fallback and startup loading; the regression test passes.
- Stale T-037 wording is gone; direct mechanisms pointed to T-040 at review
  time. T-040 is now shared host memory; true P2P is T-042.
- All 12 run files exist, match the documented rates, and the median reports
  are byte-identical to the selected runs.
- Unsupported reports use `mechanism/pair_kind = none` and
  `completed_iterations = 0`; duplicate physical devices are rejected by
  handle/UUID/LUID; the parser requires `tool`/`schema`; the Dashboard action
  exists; component-median and unit wording are correct.
- Release build, 20/20 tests, CTest 1/1, and a fresh validation run with no
  VUID/validation errors.

Remaining Low residuals: the missing-report path could leave a stale card
(fixed after the follow-up), the review record's parser-test wording was
broader than the actual test (corrected), equal-mtime ordering used ascending
filenames (changed to newest-first), and summary ranges were slightly low
(updated to 2,400-2,720 MiB/s). Runtime failure injection, UI click-path
testing, archived validation logs and wider hardware coverage remain backlog.
