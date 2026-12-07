# Agent 10 review — D3D11 shader extraction / SPIR-V prototype (T-075)

Date: 2026-12-07
Reviewer: Agent 10 (independent)
Scope: `6d3810f` shader extraction/probe and `1010205` archived evidence.
Verdict: **accepted (experimental)** — initially conditional with two Medium
reporting/validation defects, one scope claim and one capture-hardening issue;
all were fixed and re-verified, with no Critical/High defects.

## What was verified

- The staged `d3dcompiler_47.dll` proxy captures the app's HLSL source and DXBC
  and forwards `D3DCompile` to System32.
- The app capture collects two shaders; the probe compiles the captured HLSL
  with dxc, validates SPIR-V, creates a Vulkan pipeline and renders a matching
  constant-color frame.
- Two runs produced identical VS/PS DXBC (512/660 bytes), SPIR-V (448/540
  bytes), hashes and checksum `0x0cdfd7858b7a2325`; no temp dirs remained.
- 59/59 tests, CTest 1/1, `/W4 /WX`; other translation probes and the quick
  validation benchmark pass.
- Docs generally scope this as a one-VS/PS prototype, not game translation.

## Findings and fixes

### M1 — `spirv-val` was optional but reported as passed
Fixed: `spirv-val` is now required; the probe records `spirv_val_found` and
`spirv_val_path`, fails setup when absent, validates with
`--target-env vulkan1.0`, and only then sets `spirv_val_ok`.

### M2 — `--validation` was ignored
Fixed: the Vulkan instance is created with validation/debug options when
requested; the report records `validation_requested`, `validation_enabled` and
the note. `--translation-shader --validation` now reports
`validation_enabled=true` and is validation-clean.

### M3 — App was described as proxy-agnostic
Fixed: the app comment and docs now say it loads `d3dcompiler_47.dll` by name
for capture; capture does not cover absolute System32 loads or
`D3DCompileFromFile`. The app still contains no Vultra code.

### M4 — Capture filenames/manifest were not hardened
Fixed: entry/target names are sanitized, the capture directory creation is
checked, manifest appends are serialized by a mutex and shared, and the
manifest parser rejects path-like filenames.

### Low findings

- **L1** VS/PS now use their own captured source files.
- **L2** Pipeline entry names come from the captured shaders.
- **L3** Partial command-buffer/fence allocation is cleaned up.
- **L4** `spirv-val` target environment is pinned to Vulkan 1.0.
- **L5** JSON tests cover `spirv_val_found/path` and validation fields.
- **L6** Review record added; PROJECT_STATE/HANDOFF/TASKS updated; app-capture
  note mentions shader capture.
- **L7** An explicit color-attachment→transfer memory barrier precedes the
  image copy; the validation run is clean.
- **L8** Tool lookup prefers VULKAN_SDK and entry names are quoted.
- **L9** K-043 documents that DXBC is recorded but not validated/translated and
  macros/includes are not captured.

## Assessment

After the fixes, the prototype honestly demonstrates shader capture and
HLSL→SPIR-V compilation for one VS/PS pair with Vulkan validation. It is not
game shader extraction, DXBC translation, semantic equivalence, VGIR or a
translated render path.

Follow-up verification confirmed M1-M4 and the Low fixes, including a
dxc-only SDK failing setup for missing `spirv-val`, validation-enabled runs,
sanitized filenames, per-stage sources/entries and clean layers. Remaining
nits were fixed: `validation_requested` is set at probe start, manifest append
failures write a diagnostic, manifest names reject `:`, and the test asserts
the validation note. Accepted as experimental.
