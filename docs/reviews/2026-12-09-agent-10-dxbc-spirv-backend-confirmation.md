# Agent 10 confirmation review — T-012 checked external DXBC-to-SPIR-V backend

## Scope

Final confirmation review of HEAD `90f2533` ("Refresh DXBC evidence on clean
follow-up build"), the source change `e7bb1b6` ("Correct vkd3d target and close
DXBC review Lows"), the follow-up-review record `26e8203`, and the refreshed
evidence in `90f2533`. The reviewed build reports:

```
Vultra 0.1.0 (Release, build 2026-12-09T15:28:52Z e7bb1b615b27)
```

At review start the tree was clean. `git diff e7bb1b6..HEAD` contains only the
four refreshed evidence JSON files; no source, test, CMake or documentation
changed after the build. `cmake --build build` reported `ninja: no work to do`.

Reviewed:

- `src/translate/dxbc_spirv.cpp` and
  `src/include/vultra/translate/dxbc_spirv.hpp`: corrected vkd3d target,
  default argument shapes, PATH candidates, temp directories and timing.
- `src/apps/dxbc_spirv.cpp`: exact CLI path-collision rejection, output/report
  I/O handling and exit codes.
- `src/core/platform.cpp`: suspended-child resume after job assignment failure.
- `tests/mock_dxbc_backend.cpp`, `tests/vultra_tests.cpp`: exact default-arg
  assertions, isolated PATH discovery, timeout, bad headers, CLI success and
  collision tests.
- `docs/DXBC_SPIRV.md`, TASKS, BENCHMARKS, CHANGELOG, PROJECT_STATE,
  GOAL_STATUS, K-060, DECISIONS ADR-053 and ARCHITECTURE.
- `docs/benchmarks/2026-12-09-dxbc-spirv-*`, including the new
  `...-mock-vkd3d-default.json` evidence.

No source code was modified by this review. Test artifacts, an independent
upstream-faithful `vkd3d-compiler.exe` stub and fresh reports were written only
under `%TEMP%`; the only repository change is this review file.

No DXBC-to-SPIR-V backend is installed on this machine. No real-game DXBC was
translated through this interface; mock translations remain plumbing-only
evidence.

## Findings by severity

### Critical

None.

### High

None.

### Medium

None.

### Low / non-blocking residuals

1. **Header-only SPIR-V validation remains accepted by design.** A 20-byte
   header is enough to report `translated`; semantic validation is deliberately
   out of scope and documented. This has not changed and is not a regression.
2. **Launch-failure and CLI output/report write failures remain manual-only
   tests.** `backend-launch-failed` is documented as code-inspected/manual, and
   the CLI failure paths are documented as manually verified. I confirmed both
   manually: a non-PE backend returned `backend-launch-failed` in 16 ms; an
   output path that is a directory returned exit 3 with a JSON report
   containing `output_error`; a JSON path that is a directory returned exit 3.
   The docs/K-060 disclosure is accurate.
3. **Collision detection is lexical, not canonical.** `SamePath` uses
   `absolute` + `lexically_normal` + `_wcsicmp`, so exact, case-different and
   relative/absolute spellings are rejected (verified), but 8.3 short names,
   symlinks, junctions or hardlinks are not resolved. A normalization error
   returns `false` rather than failing closed. This is a low-severity local CLI
   edge; the tested collision cases and the output-equal-input case work.
4. **Cosmetic documentation/help residuals.** The CLI `Usage()` text
   (`src/apps/dxbc_spirv.cpp:58-59`) and the status sentence in
   `docs/DXBC_SPIRV.md:4` still omit `dxbc_compiler.exe` in one place, although
   the backend-selection section and all other current docs include it.
   ADR-053 is unique and correct, but it remains appended after ADR-050 rather
   than inserted in descending order; ADR-052 was already in use by the
   scheduler decision, so 053 was the right number. ADR-053 still describes the
   timeout as fixed at 30 seconds rather than configurable as documented
   elsewhere. These do not affect behavior or evidence.

## Prior finding status

| Prior finding | Status |
|---|---|
| Medium 1 — vkd3d target was `spirv` instead of `spirv-binary` | **Fixed.** `src/translate/dxbc_spirv.cpp:248` now emits `-b spirv-binary -o <output> <input>`; the mock requires `spirv-binary`; the tests assert the exact prefix/order. The new evidence records the corrected shape. |
| Low 1 — header-only/partial SPIR-V accepted | **Accepted residual.** Docs explicitly state header-only validation and that the 20-byte mock header is accepted by design; short/zero-bound/nonzero-schema cases now have tests. |
| Low 2 — temp uniqueness/cleanup | **Fixed.** Random plus `create_directory` unique run directory; cleanup removes the directory; docs state removal errors are ignored. Six concurrent runs produced unique names and no new leftovers. |
| Low 3 — tests/`ScopedEnv` | **Fixed/partially accepted.** `ScopedEnv` now deletes an absent variable; default shapes and isolated PATH discovery are exact; timeout/header/CLI/collision tests added. Launch-failure and CLI I/O failure remain explicitly documented manual-only residuals. |
| Low 4 — docs bookkeeping | **Mostly fixed.** GOAL_STATUS now says “No real-game DXBC has been translated through this interface”; backend names and BENCHMARKS updated; ADR duplicate fixed as ADR-053. Remaining ordering/help-text nits are non-blocking. |
| Low 5 — CLI I/O exit/report behavior | **Fixed.** Output and report write failures emit the report/exit 3; collisions exit 2 before writing. Verified. |

## Verification performed

### Tree, build and tests

- HEAD `90f2533`; source/build commit `e7bb1b615b27`; build string
  `Vultra 0.1.0 (Release, build 2026-12-09T15:28:52Z e7bb1b615b27)`.
- `git diff e7bb1b6..HEAD` lists only the four evidence JSON files;
  `git status --porcelain` was clean at review start.
- `cmake --build build`: `ninja: no work to do`.
- Sequential CTest: **1/1 test target passed (0.91-0.95 s)**.
  `vultra_tests.exe`: **120 test(s), 0 failure(s)**. All nine
  `dxbc_spirv_*` tests pass, including the new exact-default and collision
  cases.
- Note: an initial CTest invocation was accidentally run concurrently with a
  second test process and failed the unrelated `shader_inventory_manifest`
  test on a shared timestamp temp name. Sequential reruns passed; this is not a
  T-012 regression.

### Upstream syntax and regression sensitivity

- Official vkd3d 2.1/2.2 `programs/vkd3d-compiler/main.c` lists the SPIR-V
  binary target as `"spirv-binary"` and uses exact `strcmp` in
  `parse_target_type()`.
- A temporary independent stub that accepts only
  `-b spirv-binary -o <output> <input>` translated the captured synthetic DXBC
  successfully through the wrapper's default invocation (20-byte SPIR-V
  header). This verifies the corrected target independently of the project's
  mock.
- The project mock now also requires `spirv-binary`; a deliberate regression
  invocation with `-b spirv` failed as `backend-failed` (mock exit 2), showing
  the test/mock would catch the prior defect.
- doitsujin/dxbc-spirv README syntax `dxbc_compiler shader.dxbc --spv
  shader.spv` matches the wrapper's dxbc default; the isolated PATH test covers
  `vkd3d-compiler.exe`, `dxbc_compiler.exe` and `dxbc-spirv.exe`.

### CLI reruns

Input: `docs/benchmarks/2026-12-08-mrt-synthetic-vs.dxbc`, 736 bytes,
FNV-1a `0xc24cda9fb6e606e2`.

| Case | Exit | Outcome | Result |
|---|---:|---|---|
| No backend installed/configured | 2 | `unsupported-backend` | `no DXBC-to-SPIR-V backend is installed`; input bytes/hash match; `timeout_ms=30000` |
| Mock as `dxbc_compiler.exe`, default args | 0 | `translated` | `<input> --spv <output>`; 20 bytes, checksum `0x0806a8c99179cfc2` |
| Mock as `vkd3d-compiler.exe`, default args | 0 | `translated` | `-b spirv-binary -o <output> <input>`; 20 bytes, same checksum |
| Upstream-faithful independent stub, default args | 0 | `translated` | only accepts `spirv-binary`; 20 bytes |
| `--timeout-ms 100`, mock sleeps 1 s | 3 | `backend-timeout` | ~104-123 ms; error names the 100 ms timeout |
| Mock `short`, `bad-bound`, `bad-schema` | 3 each | `invalid-output` | expected header errors |
| `--output`/`--json` same file | 2 | invalid usage | no file created |
| `--output` equals input | 2 | invalid usage | input size unchanged |
| `--json` equals input | 2 | invalid usage | no overwrite |
| Case/relative alias of input as output | 2 | invalid usage | rejected before reading/writing |
| `--output` is a directory | 3 | `translated` outcome, report written | `output_error` present; no `output` field |
| `--json` is a directory | 3 | translation succeeded | stdout report emitted; file write failed |
| `--timeout-ms 99` | 2 | invalid usage | rejected |

The six stale `run-*` directories in `%TEMP%\Vultra\dxbc-spirv` predate this
build and were not created by the current runs; current concurrent and CLI runs
added no entries and left no `shader.spv` files.

### Evidence and docs

- All four refreshed evidence files carry build
  `Vultra 0.1.0 (Release, build 2026-12-09T15:28:52Z e7bb1b615b27)` and the
  expected input checksum `0xc24cda9fb6e606e2`.
- The new `...-mock-vkd3d-default.json` records backend name
  `vkd3d-compiler.exe` and arguments `-b spirv-binary -o ...`; this is mock
  plumbing, not translation evidence.
- The no-backend evidence reports `unsupported-backend`; the mock-plumbing
  evidence uses the dxbc `--spv` shape; the garbage evidence reports
  `invalid-output` with the SPIR-V magic error.
- No backend is installed or bundled, and no real-game DXBC was translated
  through this interface. Docs, K-060, GOAL_STATUS and evidence consistently
  say so. The mock still writes a 20-byte header-only SPIR-V file and is
  explicitly not translation evidence.
- Remaining docs nits are the `Usage()`/status omission of `dxbc_compiler.exe`
  and ADR-053 list ordering; neither affects the claims or behavior.

## Decision

**Clean for the reviewed scope: no Critical, High or Medium findings.** The
prior Medium is fixed and the prior Lows are fixed or explicitly accepted as
non-blocking residuals.

The checked external DXBC-to-SPIR-V wrapper is acceptable as an **experimental
integration point** despite the absence of a real installed backend. It has a
correct upstream-compatible default for vkd3d 2.1/2.2 and dxbc_compiler,
isolated PATH discovery, a configurable timeout, unique temp directories,
header-level output checks, explicit fail-closed outcomes, collision-safe CLI
writes and reproducible mock/evidence plumbing. It does not translate shader
code itself, does not provide semantic SPIR-V validation, and has no
real-game/pipeline/cache integration evidence; those limitations remain
documented and must not be promoted into stronger claims.
