# Agent 10 follow-up review — T-012 checked external DXBC-to-SPIR-V backend

## Scope

Independent follow-up of HEAD `968c76c` ("Refresh DXBC backend evidence on
fixed build"), the source change `4f1cf3c` ("Fix DXBC backend defaults and
review Lows"), the review-recording commit `5c287b2`, and the refreshed
evidence in `968c76c`. The reviewed build reports:

```
Vultra 0.1.0 (Release, build 2026-12-09T15:14:18Z 5c287b2ba2f5)
```

At review start the tree was clean. `git diff 5c287b2..HEAD` contains only the
three refreshed evidence JSON files; no source, test, CMake or documentation
changed after the build. `cmake --build build` reported `ninja: no work to do`.

Reviewed:

- The T-012 delta in `src/translate/dxbc_spirv.cpp`,
  `src/include/vultra/translate/dxbc_spirv.hpp`, `src/apps/dxbc_spirv.cpp`,
  `src/core/platform.cpp`, `tests/mock_dxbc_backend.cpp` and
  `tests/vultra_tests.cpp`.
- The updated `docs/DXBC_SPIRV.md`, TASKS, BENCHMARKS, CHANGELOG,
  PROJECT_STATE, GOAL_STATUS, K-060, DECISIONS ADR-053 and ARCHITECTURE.
- The refreshed `docs/benchmarks/2026-12-09-dxbc-spirv-*` evidence.

No source code was modified by this review. Test artifacts, a temporary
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

### Medium 1 — the vkd3d-compiler default target is still wrong: `spirv` is not
an upstream target name, and the test/evidence do not catch it

The repair correctly changed the vkd3d shape from `--target spirv` to
`-b <target> -o <output> <input>` and correctly changed the dxbc shape to
`<input> --spv <output>`. However,
`src/translate/dxbc_spirv.cpp:248` still emits:

```
-b spirv -o <output> <input>
```

The official vkd3d 2.1/2.2 source (extracted from the WineHQ release tarballs,
`programs/vkd3d-compiler/main.c`) lists the SPIR-V binary target as
`"spirv-binary"`, not `"spirv"`, and `parse_target_type()` compares the string
exactly. A real upstream `vkd3d-compiler` therefore rejects the wrapper's
default with `Invalid target type 'spirv' specified.` and exits nonzero.

I reproduced this with a temporary upstream-faithful stub named
`vkd3d-compiler.exe` that accepts only `-b spirv-binary -o <output> <input>`:

- the wrapper's default invocation produced
  `-b spirv -o <temp>.spv <temp>.dxbc`, the stub exited 2, and the wrapper
  reported `backend-failed` (exit 3);
- an explicit `VULTRA_DXBC_SPIRV_ARGS="-b spirv-binary -o {output} {input}"`
  invocation translated the same input successfully.

The new tests do not detect this because the mock accepts `-b spirv`
(`tests/mock_dxbc_backend.cpp:15-17`) and
`dxbc_spirv_default_backend_arguments` only checks that `-b` and `-o` appear
(`tests/vultra_tests.cpp:1648-1649`), not the target value or the exact
argument vector. The PATH case copies both `vkd3d-compiler.exe` and
`dxbc_compiler.exe` into one directory, and candidate order finds the vkd3d
copy first, so it does not isolate dxbc discovery either.

Several documents now repeat the incorrect claim that the defaults match
upstream: `docs/DXBC_SPIRV.md:40`, `BENCHMARKS.md:2179`, `TASKS.md:146`,
`CHANGELOG.md:856` and `KNOWN_ISSUES.md:606`. The evidence mock uses the dxbc
`--spv` shape, so it does not independently exercise the vkd3d default.

This is the same functional class as the prior Medium: with a real upstream
vkd3d-compiler installed, the built-in default still fails closed and requires
an explicit override. It does not corrupt data, so it remains Medium rather
than High. Fix: emit `-b spirv-binary`, update the mock to require that token,
assert the full argument list in the test, and correct every document that
claims `-b spirv` is upstream. If compatibility with a different vkd3d build is
intended, pin that variant explicitly and use `--print-target-types` rather
than calling `spirv` universal.

### Low 1 — the default-argument and PATH tests are weaker than their names

The vkd3d default test checks only `find("-b")` and `find("-o")`, so it passes
for the wrong target. The PATH test copies both backend names into the same
directory; `FindOnPath` checks `vkd3d-compiler.exe` first, so the test succeeds
without proving that `dxbc_compiler.exe` discovery was exercised. I verified
the latter separately with a PATH containing only `dxbc_compiler.exe`; it
translated correctly. Add exact-vector assertions and separate PATH cases for
each corrected name.

### Low 2 — launch-failure and CLI I/O failure remain manual-only coverage

`docs/DXBC_SPIRV.md:83-84` and K-060 explicitly state that the
`backend-launch-failed` mapping is code-inspected but not unit-tested; the
artificial invalid-EXE test was removed because it hung under CTest. I verified
the mapping manually: an existing non-PE file returned
`backend-launch-failed` (exit 3) in 16 ms, so the mapping and the resumed-child
lifecycle are at least consistent.

The new CLI test covers the success path, output file and JSON report, but not
the output-write or report-write failure paths. I verified both manually:
an output path that is a directory produced exit 3, a JSON report containing
`output_error`, and no `output` field; a JSON path that is a directory produced
exit 3 after the stdout report. Adding these cases would protect the intended
exit-code behavior. If the invalid-EXE case is retained as an accepted
residual, the current docs/K-060 disclosure is honest.

### Low 3 — `--output` and `--json` may name the same file and silently lose the
SPIR-V

`src/apps/dxbc_spirv.cpp:128-151` writes the SPIR-V output, then serializes and
writes the JSON report, with no path-collision check. I invoked the CLI with
`--output <same> --json <same>` and the mock; it exited 0, but the file
contained the JSON report (first byte `{`), not the SPIR-V header. The user
loses the translated module with a success exit code. This is a low-severity
CLI footgun: reject equal paths or document/avoid the collision.

### Low 4 — documentation bookkeeping residuals

- `docs/GOAL_STATUS.md:18` still says “No real-game translation” in the same
  row that records the manual Unity and 20MTD translations, without the prior
  requested qualification “through this interface/general compiler”. This was
  part of prior Low 4 and was not changed.
- `CHANGELOG.md:852` and `PROJECT_STATE.md:187` still list
  `vkd3d-compiler`/`dxbc-spirv` without `dxbc_compiler`; the corrected name is
  present elsewhere in the same documents, so this is only stale wording.
- The prior ADR duplicate is fixed: the DXBC entry is now ADR-053.
  ADR-052 was already used by the scheduler cost-model decision, so 053 was
  the correct next free number (the prior review's suggested 052 was not
  available). The entry is appended after ADR-050 rather than inserted before
  ADR-052 in the descending list; cosmetic ordering only.
- `src/core/platform.cpp:307-308` still says a job-setup failure falls back to
  a "normal unsuspended process"; the process is created suspended and is now
  resumed after assignment failure. Update the comment.

### Prior finding status

| Prior finding | Status |
|---|---|
| Medium 1 — wrong built-in backend arguments/discovery | **Partially fixed.** dxbc `--spv`, dxbc_compiler PATH names and `-b`/`-o` shape are correct. The vkd3d target value is still `spirv` instead of `spirv-binary`; the prior Medium remains. |
| Low 1 — header-only/partial SPIR-V accepted | **Accepted residual.** Docs explicitly state header-only validation and that the 20-byte mock header is accepted by design; bad short/bound/schema cases now have tests. |
| Low 2 — temp uniqueness/cleanup | **Fixed.** Random plus `create_directory` unique run directory; cleanup removes the directory; docs now say removal errors are ignored. Six concurrent runs produced unique names and no new leftovers. |
| Low 3 — test coverage and `ScopedEnv` | **Mostly fixed.** `ScopedEnv` now deletes an originally absent variable; timeout/header/CLI/default tests added. Launch failure is explicitly accepted as untested; the vkd3d default test is flawed (Medium 1) and PATH does not isolate dxbc (Low 1). |
| Low 4 — docs bookkeeping | **Partially fixed.** ADR duplicate and BENCHMARKS section fixed; GOAL_STATUS wording and some cross-document names remain (Low 4). |
| Low 5 — CLI I/O exit/report behavior | **Fixed.** Output/report failures now emit the JSON report and return 3; verified manually. No automated failure-path test yet (Low 2). |

## Verification performed

### Tree, build and tests

- HEAD `968c76c`; source/build commit `5c287b2ba2f5`; build string
  `Vultra 0.1.0 (Release, build 2026-12-09T15:14:18Z 5c287b2ba2f5)`.
- `git diff 5c287b2..HEAD` lists only the three evidence JSON files;
  `git status --porcelain` was clean at review start.
- `cmake --build build`: `ninja: no work to do`.
- `vultra_tests.exe`: **119 test(s), 0 failure(s)**; all eight
  `dxbc_spirv_*` tests pass. CTest: **1/1 test target passed in 0.87 s**,
  so the prior CTest timeout hang has not recurred.

### CLI reruns

Input: `docs/benchmarks/2026-12-08-mrt-synthetic-vs.dxbc`, 736 bytes,
FNV-1a `0xc24cda9fb6e606e2`.

| Case | Exit | Outcome | Result |
|---|---:|---|---|
| No backend installed/configured | 2 | `unsupported-backend` | `no DXBC-to-SPIR-V backend is installed`; input bytes/hash match; `timeout_ms=30000` |
| Mock as `dxbc_compiler.exe`, default args | 0 | `translated` | args `<input> --spv <output>`; 20 bytes, checksum `0x0806a8c99179cfc2` |
| Mock as `vkd3d-compiler.exe`, default args | 0 | `translated` | args `-b spirv -o <output> <input>`; **mock accepts the wrong target** |
| PATH with only `dxbc_compiler.exe` | 0 | `translated` | `backend_path` was the PATH copy; `--spv` shape used |
| `--timeout-ms 100`, mock sleeps 1 s | 3 | `backend-timeout` | ~115 ms duration; error names the 100 ms timeout |
| Mock `short`, `bad-bound`, `bad-schema` | 3 each | `invalid-output` | expected header errors |
| Existing non-PE backend | 3 | `backend-launch-failed` | returned in 16 ms; no hang |
| `--timeout-ms 99` | 2 | — | rejected as invalid |
| `--output` is a directory | 3 | `translated` outcome, output failure | JSON report still written with `output_error`; no `output` field |
| `--json` is a directory | 3 | translation succeeded | stdout report emitted; report file could not be written |
| `--output` and `--json` same path | 0 | `translated` | file was JSON, not SPIR-V (Low 3) |

The refreshed no-backend and garbage reports match the archived evidence fields
apart from timestamps and temp names; the mock-plumbing evidence uses the
correct dxbc default shape.

### Upstream syntax and reproduced defect

- Official vkd3d 2.1/2.2 `programs/vkd3d-compiler/main.c`: target type
  `"spirv-binary"`, exact `strcmp` in `parse_target_type()`. The wrapper's
  `-b spirv` default is rejected by those versions.
- Temporary upstream-faithful stub: default wrapper invocation emitted
  `-b spirv ...` and ended `backend-failed`; the explicit
  `-b spirv-binary` override translated successfully.
- doitsujin/dxbc-spirv README: `dxbc_compiler shader.dxbc --spv shader.spv`;
  the wrapper's default and PATH candidate `dxbc_compiler` match this.

### Temp-file behavior and the `RunProcess` fix

- Six concurrent wrapper processes translated successfully with six distinct
  `run-<id>` directories; no new entries remained in
  `%TEMP%\Vultra\dxbc-spirv` after the current runs.
- Six stale `run-*` directories from earlier development/test iterations were
  present before this review; the current build added none. They are consistent
  with processes killed before destructors ran, not with the current normal
  cleanup path.
- `src/core/platform.cpp:371-377` now resumes a child whenever it was created
  with `CREATE_SUSPENDED`, including after `AssignProcessToJobObject` fails.
  The 100 ms timeout test and CTest pass; I did not force a job-assignment
  failure, so that branch remains code-inspected rather than directly tested.

### Docs and evidence honesty

The no-backend/mock evidence and the docs still state that no backend is
installed, no real-game shader was translated through this interface, the mock
is not translation evidence, semantic validation is header-only, pipeline/cache
integration is absent and vendoring/licensing remains a decision. Those claims
are supported. The exception is the repeated `-b spirv` “upstream” claim, which
is factually wrong for the official vkd3d 2.1/2.2 tools and is the remaining
Medium.

## Decision

**Not clean: one Medium finding remains.** No Critical or High finding was
found. The prior dxbc-default, PATH, temp-directory, timeout, header-validation,
CLI I/O and `RunProcess` resume issues are fixed or explicitly accepted; the
added tests materially improve coverage.

The checked wrapper is acceptable as an **experimental interface** despite the
absence of a real backend, but only after the vkd3d target is corrected from
`spirv` to `spirv-binary` (or the default is explicitly documented as
override-only) and the mock/test/docs are made upstream-faithful. Until then
the shipped default is not a working `vkd3d-compiler` integration. No real-game
DXBC, semantic validation, pipeline/cache integration or general translator
claim should be inferred.
