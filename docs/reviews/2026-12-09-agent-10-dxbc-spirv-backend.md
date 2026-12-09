# Agent 10 review — T-012 checked external DXBC-to-SPIR-V backend

## Scope

Independent review of HEAD `98f2f50` ("Archive checked DXBC backend evidence
(T-012)"), source/build commit `0bcd01c`
(`0bcd01ce46ee95be381d97e15618e28f6f9f87e3`), and the reviewed build:

```
Vultra 0.1.0 (Release, build 2026-12-09T14:22:15Z 0bcd01ce46ee)
```

At review start, the tree was clean. The only difference between `0bcd01c` and
HEAD is the three archived evidence JSON files; no source, test, CMake or
documentation changed after the build. `cmake --build build` reported
`ninja: no work to do`.

Reviewed targets:

- `src/include/vultra/translate/dxbc_spirv.hpp`,
  `src/translate/dxbc_spirv.cpp`: request/result API, backend discovery,
  `VULTRA_DXBC_SPIRV_ARGS`, placeholder expansion, temp files, timeout,
  process/output checks, cleanup and outcome taxonomy.
- `src/apps/dxbc_spirv.cpp`: CLI arguments, JSON report, output writing and
  exit codes.
- `tests/mock_dxbc_backend.cpp`, `tests/vultra_tests.cpp` (the four
  `dxbc_spirv_*` tests and `ScopedEnv`), `tests/CMakeLists.txt`,
  `CMakeLists.txt`.
- `docs/DXBC_SPIRV.md`, TASKS T-012, BENCHMARKS, CHANGELOG, PROJECT_STATE,
  GOAL_STATUS, K-060, DECISIONS ADR-050 and ARCHITECTURE.
- The three `docs/benchmarks/2026-12-09-dxbc-spirv-*` evidence files.

No source code was modified by this review. Test artifacts and fresh reports
were written only under `%TEMP%`; the only repository change is this review
file.

This is a checked external-process wrapper, not a shader translator. No
vkd3d-compiler/dxbc-spirv backend is installed on this machine, and no real-game
DXBC was translated through this interface during the review. Mock translations
are plumbing evidence only.

## Findings by severity

### Critical

None.

### High

None.

### Medium 1 — the built-in backend command lines and `dxbc-spirv` discovery do
not match the upstream tools, and only the test override is exercised

`src/translate/dxbc_spirv.cpp:242-251` builds these defaults:

- `vkd3d-compiler --target spirv [--profile <profile>] {input} {output}`
- `dxbc-spirv {input} {output}` for every other backend name

and `src/translate/dxbc_spirv.cpp:217-220` searches PATH only for
`vkd3d-compiler.exe`, `dxbc-spirv.exe` and the extensionless forms.

Those invocations do not match the advertised upstream tools:

- Upstream `vkd3d-compiler` uses `-b <target-type>` (the SPIR-V binary target
  is `spirv-binary` in upstream sources; confirm the spelling on the installed
  version with `--print-target-types`) and `-o <output>`, followed by the input
  file. Its option table has no `--target` long option, and `--profile` is
  documented for HLSL sources only. The wrapper therefore passes an unrecognized option and a
  positional output file; a real vkd3d-compiler would exit nonzero (or treat
  the output path as the input) instead of producing SPIR-V.
- Upstream doitsujin/dxbc-spirv builds the command-line tool as
  `dxbc_compiler`, not `dxbc-spirv`, with
  `dxbc_compiler shader.dxbc --spv shader.spv`. The wrapper neither searches
  for `dxbc_compiler.exe` nor passes `--spv`; its positional `{input}
  {output}` form is not that tool's syntax.

I confirmed the generated default strings by pointing the wrapper at copies
named `vkd3d-compiler.exe` and `dxbc-spirv.exe`. The reports contained:

```
--target spirv --profile vs_5_0 <temp>.dxbc <temp>.spv
<temp>.dxbc <temp>.spv
```

respectively, and both ended as `backend-failed` because the mock rejects the
argument count. That mock rejection is not a real-backend test; the important
fact is that the wrapper really emits those strings. The only successful mock
argument path is the explicit override
`VULTRA_DXBC_SPIRV_ARGS="valid {input} {output}"`, so the four added tests do
not exercise the built-in defaults at all.

`docs/DXBC_SPIRV.md:38-39` presents those defaults as working, and the header
comment says the backend is a `vkd3d-compiler` or `dxbc-spirv` process. With a
real upstream backend installed, the default path is therefore likely to fail
closed, and the wrapper only works after an explicit argument override. This is
a functional defect in the advertised integration, not merely a documentation
wording issue. It does not corrupt data and it fails closed, so it is Medium
rather than High.

Recommended: use the real syntax (`vkd3d-compiler -b spirv-binary -o {output}
{input}`, and `dxbc_compiler {input} --spv {output}` if that tool is intended),
add `dxbc_compiler.exe` to the search list if appropriate, and add a stub
backend that accepts the real syntax so the defaults are tested. If a different
`dxbc-spirv` CLI with positional arguments is intended, pin its exact name and
syntax in the docs and tests.

### Low 1 — the “checked” output is header-only; a header-only or truncated
SPIR-V module is accepted

`ValidateSpirv` (`src/translate/dxbc_spirv.cpp:129-157`) checks only minimum
length, four-byte alignment, magic, nonzero version/bound and zero schema. It
does not require any instruction stream and does not run `spirv-val`. The mock
"valid" mode writes exactly the 20-byte header
(`tests/mock_dxbc_backend.cpp:32-35`), and
`dxbc_spirv_accepts_checked_mock_backend`
(`tests/vultra_tests.cpp:1542-1564`) asserts that this is a success. I
reproduced a 20-byte `translated` result with the header bytes
`03 02 23 07 00 00 01 00 00 00 00 00 01 00 00 00 00 00 00 00`.

`ReadBinary` (`src/translate/dxbc_spirv.cpp:103-114`) also returns true when a
short read sets `eof`, so a concurrently truncated output file can be
zero-filled to its original `tellg` length and still pass the header check.
The DXBC input check is likewise only the four-byte `DXBC` magic plus an
eight-byte minimum (`IsDxbc`, `:124-127`), not the container size or checksum.

This is consistent with the honest scope note in `docs/DXBC_SPIRV.md:58-68`
(the mock is not translation evidence and semantic validation is not
implemented), so it is not a dishonest claim. It does mean that "no malformed
or partial output is accepted" is true only at the container-header level.
For a stronger check, run `spirv-val` or require more than the five-word header
outside test doubles, and keep the header-only mock explicitly test-only.

### Low 2 — temp-file uniqueness and cleanup are best-effort, not exclusive or
guaranteed

`src/translate/dxbc_spirv.cpp:268-276` derives the temp name from
`steady_clock` plus a per-process atomic sequence. It is unique in practice: I
ran six concurrent wrapper processes against the mock and all six used distinct
names and translated successfully. It has no random component, no exclusive
create, and no `O_EXCL` equivalent, so two processes starting on the same clock
tick could collide; the temp directory is also predictable per user.

`TempPair` (`:173-181`) deletes both files with `std::error_code`, which is
ignored. Normal, garbage, fail, empty and timeout runs left
`%TEMP%\Vultra\dxbc-spirv` empty, including after the 30-second timeout test.
However, a removal failure (for example a backend that still holds a handle)
would leave files behind silently, and the docs statement that both files are
"deleted on every path" (`docs/DXBC_SPIRV.md:41-43`) is stronger than the code
guarantees. Consider a random/exclusive name and reporting or logging cleanup
failures, or soften the docs.

### Low 3 — test coverage gaps and `ScopedEnv` does not restore an originally
unset variable exactly

The four tests cover non-DXBC input, a missing configured backend, one mock
success and garbage/empty/nonzero-exit failures. They do not cover PATH
discovery, the built-in default argument lists, timeout, launch failure,
zero-version/bound, nonzero-schema or non-multiple-of-four output, or the CLI
report and exit codes. I exercised PATH discovery with a quoted PATH entry
containing spaces, launch failure with an existing non-PE file, a 35-second
sleep (timeout result), path quoting with spaces, and the CLI cases manually;
those checks are not automated. The default-command defect above would have
been caught by a stub that checks the real invocation.

`ScopedEnv` (`tests/vultra_tests.cpp:59-69`) restores a previously absent
variable by calling `SetEnv(name, "")`. The wrapper treats an empty
`VULTRA_DXBC_SPIRV_BACKEND` as unset, so the current tests do not
false-positive, but this is not an exact save/restore of the process
environment. A true delete or a sentinel would be cleaner.

### Low 4 — documentation bookkeeping and scope wording

- `DECISIONS.md:370` and `DECISIONS.md:418` both use `ADR-050`: the first is
  the precomputed-AFR decision and the second is this DXBC decision. The DXBC
  entry should have the next free number (ADR-052, given ADR-051 at line 339)
  and should be placed in the intended descending order; references should be
  checked.
- `BENCHMARKS.md:2161-2162` only updates the existing MRT test-count
  parenthetical to 115 tests. There is no T-012 section describing the
  no-backend/mock evidence or explicitly saying that no real backend,
  translation or performance result was measured. TASKS, CHANGELOG and
  `docs/DXBC_SPIRV.md` do link the evidence, so this is a completeness issue,
  not a false claim.
- `docs/GOAL_STATUS.md:18` says “No real-game translation” in the same row
  that records a manual Unity VS/PS translation, then the 20MTD pair, and the
  external wrapper. The intended meaning is “no real-game DXBC translation
  through this interface/general compiler”; say that explicitly to avoid
  reading as a denial of the manual translations.
- The docs otherwise truthfully state that no translator is bundled, no
  backend is installed here, the mock is not shader-translation evidence, and
  semantic validation, pipeline creation, cache/replay integration and
  vendoring/licensing remain open.

### Low 5 — local CLI I/O errors reuse exit code 2 and can suppress the report

`src/apps/dxbc_spirv.cpp:114-131` returns 2 when the requested `--output` file
cannot be written, before the JSON report is serialized or written. The same
code returns 2 for input-read, argument and `--json` write failures. The docs
(`docs/DXBC_SPIRV.md:28-29`) describe 2 only as unsupported backend or invalid
input and 3 as backend/output failure. The evidence commands did not hit these
paths. This is low-impact, but the exit-code description and the
report-before-return behavior should be made consistent, and a CLI test would
help.

## Verification performed

### Source, build and tests

- At review start, `git status --porcelain` was clean; HEAD is `98f2f50`.
  `git diff --stat 0bcd01c..HEAD` lists only the three evidence JSON files.
  `git diff --name-only 0bcd01c..HEAD` confirms no source, test or CMake
  changes after the reviewed build.
- `cmake --build build`: `ninja: no work to do`.
- `vultra_tests.exe`: **115 test(s), 0 failure(s)**. CTest (using the configured
  CTest path, since `ctest` is not on PATH): **1/1 test target passed**.
- The fresh CLI reports and the archived evidence both contain
  `Vultra 0.1.0 (Release, build 2026-12-09T14:22:15Z 0bcd01ce46ee)`, matching
  commit `0bcd01c` and the archived timestamps (`14:22:50Z`/`14:22:51Z`).

### CLI reruns on the captured synthetic DXBC

Input: `docs/benchmarks/2026-12-08-mrt-synthetic-vs.dxbc`, 736 bytes,
FNV-1a hash `0xc24cda9fb6e606e2`.

| Case | Exit | Outcome | Details |
|---|---:|---|---|
| No backend configured, none on PATH | 2 | `unsupported-backend` | `no DXBC-to-SPIR-V backend is installed`; input bytes/hash match |
| Mock `valid`, via explicit override | 0 | `translated` | 20-byte output, checksum `0x0806a8c99179cfc2` |
| Mock `garbage` | 3 | `invalid-output` | error `backend output does not start with the SPIR-V magic` |
| Mock `empty` | 3 | `invalid-output` | error `backend produced no SPIR-V output file` |
| Mock `fail` | 3 | `backend-failed` | error `backend exited with code 7` |
| Non-DXBC input | 2 | `invalid-input` | input read before any backend launch |

The no-backend and mock-garbage reports match the archived evidence fields
(apart from timestamp and temp names). The archived mock output path is a
user-requested file under `%TEMP%`, not a wrapper temp file; the wrapper's
`%TEMP%\Vultra\dxbc-spirv` directory was empty after the reruns.

### Additional boundary checks

- **Timeout:** a PowerShell backend that sleeps 35 seconds produced exit 3,
  outcome `backend-timeout`, `duration_ms = 30011.9`, and no leftover temp
  files. This verifies the 30-second termination path, not just the code.
- **Launch failure:** an existing non-PE text file configured as the backend
  produced exit 3 and `backend-launch-failed`.
- **PATH discovery:** with `VULTRA_DXBC_SPIRV_BACKEND` unset, a mock copied as
  `vkd3d-compiler.exe` into a directory with spaces and placed in a quoted PATH
  entry was found and used successfully. This tests discovery and quote
  stripping, but the mock was still invoked through the argument override.
- **Argument quoting:** a backend path with spaces and input/output paths under
  a temp directory with spaces succeeded; the report recorded quoted separate
  arguments, so paths were not re-split.
- **Concurrent temp names:** six simultaneous wrapper processes all translated
  successfully with six distinct temp identifiers; the temp directory was
  empty afterwards.
- **Default-command reproduction:** the defaults described in Medium 1 were
  observed in the `backend_arguments` field. I compared them with the upstream
  `vkd3d-compiler` option table/manpage (2.1: `-b`, `-o`, no `--target`) and
  the doitsujin/dxbc-spirv README (`dxbc_compiler input --spv output`).

### Docs and claims

The following claims are supported by the code, tests, evidence and fresh
runs: no backend is bundled or installed here; captured synthetic DXBC reports
`unsupported-backend`; mock translation is not shader-translation evidence;
missing configured backends fail closed; empty, header-invalid and nonzero-exit
results are distinct; no real-game DXBC was translated; semantic validation,
pipeline creation, cache/replay integration and vendoring/licensing are not
implemented. The Medium 1 default-command mismatch and the Low 4 bookkeeping
items are the exceptions to an otherwise honest scope description.

## Decision

**Not clean: one Medium finding.** No Critical or High finding was found. The
process, argument quoting, temp-file, timeout, output-readback and outcome
plumbing is implemented carefully and behaves as documented in the fresh
tests. The archived evidence is genuine and reproducible, and it does not
claim a real translation.

The wrapper is acceptable as an **experimental checked interface** only after
either (a) the built-in vkd3d-compiler/dxbc-spirv invocations and discovery
names are corrected and covered by a stub using the real CLI syntax, or (b)
the defaults are explicitly marked untested and the docs require an explicit
`VULTRA_DXBC_SPIRV_ARGS` override. Until then it should not be described as a
working default integration with either named backend. The absence of a real
backend alone would not block experimental acceptance; the default-invocation
mismatch does. Keep the header-only validation, best-effort temp cleanup and
no-real-translation scope visibly documented, and do not promote this to a
general translator, semantic validator, pipeline/cache path or real-game
translation claim.
