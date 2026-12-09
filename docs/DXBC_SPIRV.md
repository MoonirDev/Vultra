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
  [--output <shader.spv>] [--json <report.json>]
```

Exit codes: `0` translated, `2` unsupported backend or invalid input, `3`
backend/output failure.

## Backend selection

1. `VULTRA_DXBC_SPIRV_BACKEND` names a backend executable. A configured path
   that does not exist fails closed; it is not ignored.
2. Otherwise `vkd3d-compiler.exe` or `dxbc-spirv.exe` is searched on `PATH`.
3. `VULTRA_DXBC_SPIRV_ARGS` optionally overrides the argument list. Supported
   placeholders are `{input}`, `{output}` and `{profile}`.
4. Defaults: `vkd3d-compiler --target spirv [--profile <profile>] input output`;
   `dxbc-spirv input output`.

The backend runs as a separate process with a 30-second timeout. DXBC is
written to a unique temp file, SPIR-V is read back from another, and both are
deleted on every path.

## Tests and evidence

- `dxbc_spirv_accepts_checked_mock_backend` uses the test-only
  `vultra_mock_dxbc_backend.exe` to verify argument expansion, process launch,
  output readback and SPIR-V header validation.
- `dxbc_spirv_rejects_bad_backend_results` covers bad magic/empty output and a
  nonzero backend exit code.
- `dxbc_spirv_reports_missing_backend_for_captured_dxbc` feeds the archived,
  proxy-captured synthetic MRT vertex DXBC (`0xc24cda9fb6e606e2`) and expects
  the honest `unsupported-backend` result.
- `dxbc_spirv_rejects_non_dxbc` rejects a non-DXBC input before launch.
- Evidence: `docs/benchmarks/2026-12-09-dxbc-spirv-*`.

The mock translation is **not** shader-translation evidence. It writes a
20-byte SPIR-V header regardless of input. No real game shader has been
translated through this interface on this machine because no backend is
installed.

## Not implemented

- A bundled/in-process DXBC-to-SPIR-V compiler. Vendoring `vkd3d-shader` or
  `dxbc-spirv` is a licensing/dependency decision.
- Semantic SPIR-V validation beyond the container header (use `spirv-val` or
  the backend's own validation).
- Automatic pipeline creation from the translated module, shader cache,
  interface matching or replay integration.
- Real-game DXBC translation evidence; captured game DXBC remains external and
  was not run through a backend.
