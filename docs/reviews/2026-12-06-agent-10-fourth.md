# Independent fourth review — residual launcher participation

- Date: 2026-12-06
- Reviewer role: Agent 10 (Security / Compatibility / Review)
- Reviewed commits: `ca004e1` (third-review fixes), `6da0668` (evidence)
- Verdict at review time: **conditional experimental acceptance**. No Critical
  or High findings. T3-1/T3-2/T3-3/T3-6/T3-7/T3-8/T3-9/T3-10 were confirmed
  fixed; T3-5 was only partially fixed in the launcher, and several Low
  documentation/UI residuals remained.

This record summarizes the reviewer's findings and the implementer's response.
The reviewer did not approve the response; a focused fifth pass is still
required before the milestone is described as fully reviewed.

## Findings and disposition

| ID | Severity | Finding | Disposition |
|----|----------|---------|-------------|
| T4-1 | Medium | Participation merge ran report→live only; a startup/Detect-again scan replaced the live GPUs and lost participation. Matching by enumeration index could attach the flag to the wrong GPU after an order swap. | **Fixed.** The launcher now merges by UUID, then PCI, with index only as a legacy fallback. The merge runs after every scan/Detect-again and after report loads. A H-1 participation screenshot shows only the RTX 5060 marked. |
| T4-2 | Low | `--single-only` marked every usable GPU as `selected`. | **Fixed.** Harness selects only the PCI-first reference GPU when multi-GPU is disabled. |
| T4-3 | Low | Participation was populated before distributed validation; allocation/coverage failures could leave inconsistent `tiles`/`participating_gpus`/`weights`. | **Fixed/document clarified.** `participated` is documented as work submitted, not validated. Reference participation is unioned with active tiles. Allocation failure clears tiles; weights are only recorded after coverage succeeds. |
| T4-4 | Low | H-1 report exposed calibration weights with no tiles. | **Fixed.** Weights are assigned only after the coverage check; H-1 has empty weights/tiles. |
| T4-5 | Low | Participation text was truncated in the UI. | **Fixed.** Shortened to `Graphics + compute, timestamps / last run`; screenshot shows the full suffix. |
| T4-6 | Low | Stale docs: test counts, review headers, changelog test claim, T3 review wording, job wording, K-024/K-013. | **Fixed.** Documentation refreshed; no test is claimed for `--list-gpus --validation` unless one exists. |
| T4-7 | Low | `--list-gpus` ignored a second enumeration error. | **Fixed.** Empty/error snapshots now exit 2. |
| T4-8 | Low | Exit-code priority when validation and report-write both fail. | **Fixed.** Report-write failure returns 2 before validation code 3. |
| T4-9 | Low | Unique CLI report path is check-then-write (TOCTOU). | **Documented.** K-025 records the concurrent-process race; explicit `--json` paths are recommended for automation. |
| T4-10 | Low | No evidence of the legacy UNKNOWN state. | **Fixed evidence.** A no-live-scan screenshot shows both GPU cards as UNKNOWN with the "GPU usability unknown" panel. |
| T4-11 | Low | Config/CLI minima differed (256 vs 1). | **Fixed.** Both now accept 1..8192; the full-suite verification uses 320x64. |

## Confirmed fixed from earlier reviews

- H-1 coverage and exit code.
- T3-1 participation for H-1/reference-only/skipped runs.
- T3-2 list-snapshot write failure.
- T3-3 profile case collisions.
- T3-6 maximum dimension agreement.
- T3-7 list validation request.
- T3-8/T3-9 test/report filename isolation.
- T3-10 job failure logging/surfacing.

## Verification of the response

- Release build with `/W4 /WX`: pass.
- Unit tests: 15/15 pass; CTest 1/1 pass.
- H-1 report: exit 3, `participating_gpus=[reference]`, other GPU
  `participated=false`, empty weights/tiles.
- Launcher H-1 screenshot: only RTX 5060 shows `last run` after the live scan.
- Launcher legacy/no-scan screenshot: both GPUs show UNKNOWN, panel says
  usability unknown.
- `--list-gpus --json` write failure: exit 2.
- Final schema-2 reports record build
  `2026-12-06T15:40:57Z 8efea45a117f`.

## Remaining gaps

- Automated coverage still lacks launcher parser/legacy presentation,
  full-suite argument construction, job-attach failure, H-1 CLI exit and
  list-write failure (T-024/T-028/K-023).
- Cross-vendor, split graphics/compute queue families, 3+ GPUs, eGPU and
  high-DPI layouts remain untested.
- Build ID is configure-time, not link-time.
- Profile environment variables are stored but not applied.
- A focused independent pass over this response (T-033) is still required
  before the milestone is called fully reviewed or approved.
