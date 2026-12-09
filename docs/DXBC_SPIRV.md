# DXBC-to-SPIR-V backend interface

Status: checked external-backend wrapper implemented and tested. No DXBC
translator is bundled, and no vkd3d-compiler/dxbc-spirv backend is installed on
this machine. Real captured DXBC currently reports `unsupported-backend`; the
mock-backend tests exercise process/argument/output plumbing only.

## Interface

`vultra::translate::TranslateDxbcToSpirv(DxbcSpirvRequest)`:

- accepts a captured DXBC container and an optional profile such as `vs_5_0`;
- returns `translated`, `unsupported-backend`, `invalid-input`,
  `backend-launch-failed`, `backend-timeout`, `backend-failed` or
  `invalid-output`;
- records the backend path/name/arguments, stdout/stderr, duration, input and
  output checksums and sizes;
- returns the SPIR-V bytes only after checking the magic, size alignment,
  nonzero version/bound and zero schema.

The dedicated CLI is:

```powershell
.\build\bin\vultra_dxbc_spirv.exe --input <shader.dxbc> [--profile vs_5_0] `
  [--timeout-ms 30000] [--output <shader.spv>] [--json <report.json>]
```

Exit codes: `0` translated, `2` unsupported backend, invalid input or invalid
usage (including colliding paths), `3` backend/output/report I/O failure.
`--output` and `--json` must be distinct files; the CLI also refuses to
overwrite the `--input` file.

## Backend selection

1. `VULTRA_DXBC_SPIRV_BACKEND` names a backend executable. A configured path
   that does not exist fails closed; it is not ignored.
2. Otherwise `vkd3d-compiler.exe`, `dxbc_compiler.exe` or `dxbc-spirv.exe` is
   searched on `PATH`.
3. `VULTRA_DXBC_SPIRV_ARGS` optionally overrides the argument list. Supported
   placeholders are `{input}`, `{output}` and `{profile}`.
4. Built-in defaults:
   - vkd3d-compiler 2.1/2.2: `-b spirv-binary -o <output> <input>`;
   - doitsujin/dxbc-spirv (`dxbc_compiler`): `<input> --spv <output>`.
   - The built-in defaults let the backend detect the shader profile. Use a
     custom `VULTRA_DXBC_SPIRV_ARGS` containing `{profile}` when a backend
     requires an explicit profile.

The backend runs as a separate process with a 30-second default timeout
(overridable with `--timeout-ms` or `DxbcSpirvRequest::timeout_ms`). Each run
gets a uniquely created temp directory containing the DXBC input and SPIR-V
output; the directory is removed on normal return. Removal errors are ignored.

## Tests and evidence

- `dxbc_spirv_accepts_checked_mock_backend` uses the test-only
  `vultra_mock_dxbc_backend.exe` to verify argument expansion, process launch,
  output readback and SPIR-V header validation.
- `dxbc_spirv_default_backend_arguments` asserts the exact vkd3d
  `-b spirv-binary -o` and dxbc `<input> --spv` shapes, and discovers each of
  `vkd3d-compiler.exe`, `dxbc_compiler.exe` and `dxbc-spirv.exe` from an isolated
  PATH directory.
- `dxbc_spirv_timeout` covers the configurable process timeout.
- `dxbc_spirv_rejects_bad_backend_results` covers bad magic, empty output and a
  nonzero backend exit code.
- `dxbc_spirv_rejects_bad_spirv_headers` covers short output, zero bound and
  nonzero schema.
- `dxbc_spirv_reports_missing_backend_for_captured_dxbc` feeds the archived,
  proxy-captured synthetic MRT vertex DXBC (`0xc24cda9fb6e606e2`) and expects
  the honest `unsupported-backend` result.
- `dxbc_spirv_rejects_non_dxbc` rejects a non-DXBC input before launch.
- `dxbc_spirv_cli_translates_with_mock_backend` exercises the CLI, JSON report
  and output file.
- `dxbc_spirv_cli_rejects_colliding_paths` verifies that equal
  `--output`/`--json` paths and an output equal to the input are rejected with
  exit 2 without overwriting anything.
- `2026-12-09-dxbc-spirv-mock-vkd3d-default.json` captures the corrected
  `-b spirv-binary -o` default using the mock renamed `vkd3d-compiler.exe`;
  this is still process/argument plumbing, not translation.
- Evidence: `docs/benchmarks/2026-12-09-dxbc-spirv-*`.

The mock translation is **not** shader-translation evidence. It writes a
20-byte SPIR-V header regardless of input. No real game shader has been
translated through this interface on this machine because no backend is
installed.

## Not implemented

- A bundled/in-process DXBC-to-SPIR-V compiler. Vendoring `vkd3d-shader` or
  `dxbc-spirv` is a licensing/dependency decision.
- Semantic SPIR-V validation beyond the container header (use `spirv-val` or
  the backend's own validation). The mock's 20-byte header-only output is
  accepted by design.
- A unit test for `backend-launch-failed`; the mapping is code-inspected, but
  an artificial invalid-EXE launch was removed because it hung under CTest.
- Automated CLI tests for output/report write failures; they were verified
  manually (exit 3 with a report) but are not unit-tested.
- Collision detection resolves absolute lexical paths case-insensitively but
  not aliases such as 8.3 short names, symlinks or junctions.
- Automatic pipeline creation from the translated module, shader cache,
  interface matching or replay integration.
- Real-game DXBC translation evidence; captured game DXBC remains external and
  was not run through a backend.
