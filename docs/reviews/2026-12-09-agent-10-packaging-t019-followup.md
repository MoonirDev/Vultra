# Agent 10 follow-up review - T-019 portable packaging (static runtime)

- Date: 2026-12-09
- Reviewer: Agent 10 (independent security, compatibility and review)
- Reviewed state: HEAD `83d13c5a2bff7f02f57aa5ca4972d9d9a9573195` ("Refresh
  T-019 evidence for static runtime"), clean worktree before this review.
  Fix `bfa2ad7` ("Static-link packaged binaries"), prior review `c772b17`,
  original T-019 evidence `5ea59a8`.
- Scope: the prior Medium M1 (MSVC runtime dependency), `CMakeLists.txt` static
  runtime setting, all eight packaged binaries, the new archive and manifest at
  `docs/benchmarks/2026-12-09-t019-package.*`, `docs/PACKAGING.md`, the T-019
  entries in `TASKS.md`, `BENCHMARKS.md`, `PROJECT_STATE.md`, `CHANGELOG.md`,
  `KNOWN_ISSUES.md` and `DECISIONS.md`, and the carried-forward Low findings from
  `docs/reviews/2026-12-09-agent-10-packaging-t019.md`.
- Verdict: **M1 is closed. No Critical, High or Medium findings.** The archive
  and manifest verify, every packaged target is static-CRT and free of
  MSVCP/VCRUNTIME imports, the install layout matches the package payload, and
  126/126 tests plus CTest 1/1 pass. Two new Low documentation-drift findings
  and the carried-forward Lows remain non-blocking. **T-019 is accepted as the
  portable packaging milestone with the listed installer residuals**, provided
  the documentation drift is cleaned up in a follow-up.

I did not modify implementation, test, build or evidence files. This review adds
only this document and temporary files under `%TEMP%`.

## Findings

| ID | Severity | Finding | Recommendation |
|----|----------|---------|----------------|
| N1 | Low | The archive's own `CHANGELOG.md` states the wrong package size. The extracted archive is 2,402,272 bytes and contains a 66,458-byte `CHANGELOG.md` (SHA-256 `94B3AF30...`) whose T-019 entry says "zip is 1,845,648 bytes with 12 files". The current HEAD `CHANGELOG.md` (66,480 bytes, `E1B4E5D0...`) says 2,402,272 bytes, but a fresh reproduction from HEAD is 2,402,288 bytes, so even that exact number is stale by 16 bytes. Embedding a final archive size in a file that is inside the archive cannot remain correct across rebuilds. | Remove the exact archive byte count from the packaged CHANGELOG text and point to the evidence file or the manifest instead, or generate the size only in external evidence after the archive is final. Do not require byte-identical rebuilds to make documentation true. |
| N2 | Low | The static-runtime migration left stale dynamic-CRT statements in current-state docs. `KNOWN_ISSUES.md:475` correctly says the helper and proxy both use the static CRT, but `:484` still says a machine without the VC++ runtime falls back to the real draw. `DECISIONS.md:611-612` still says "the proxy is static CRT, the helper dynamic CRT". `PROJECT_STATE.md:326` still says the helper "uses the dynamic VC runtime (the proxy itself remains static CRT)". These contradict the new package and the verified imports. Historical review documents may keep their original wording, but current-state docs should not. | Update the three current-state statements to say the helper, proxies, launcher, benchmark and DXBC wrapper all use the static MSVC runtime and no VC++ redistributable is required. Remove the "machine without the VC++ runtime" fallback sentence or replace it with a still-valid load-failure reason. |
| P1 | Low | Carried from prior L1: the archive hash is still build-specific. HEAD reproduction produced 2,402,288 bytes and SHA-256 `279D933F...` versus the archived 2,402,272 bytes and `79ED7042...`. Causes are the evidence-refresh commit changing packaged docs, the configure-time `VULTRA_BUILD_ID` in `vultra_core`-linked binaries, `built_at_utc` inside the manifest and zip timestamps. `docs/PACKAGING.md:25` still says only "deterministic-layout", which is accurate but does not tell readers the hash is not reproducible. This review accepts it as a Low residual for a portable zip. | Mark the evidence hash as build-specific, or add a fixed timestamp/reproducible-build mode if stable release hashes are wanted. Keep the distinction between deterministic layout and byte-identical archive. |
| P2 | Low | Carried from prior L2: `scripts/package.ps1:46` records `git rev-parse HEAD` without checking `git status --porcelain`; a dirty-tree package can still be attributed to a clean commit. The manifest does not record `-dirty`, although the binary build ID does. The script is unchanged from the previous review. This review accepts it as a Low provenance residual for local packaging. | Fail packaging on a dirty tree or record `dirty: true` and the embedded build ID. Check the native git exit code and produce a clear error on a missing HEAD. |
| P3 | Low | Carried from prior L3, partially fixed: the evidence, TASKS, BENCHMARKS and current CHANGELOG now say "12 payload files plus manifest", but `PROJECT_STATE.md:80` still says "12 files" and the archived CHANGELOG still uses the old wording. The archive has 13 entries; the manifest correctly lists 12 payload files and does not self-list. | Change `PROJECT_STATE.md:80` to "12 payload files plus `package-manifest.json`" (or "13 archive entries"). This is covered by N1 for the packaged CHANGELOG. |
| P4 | Low | Carried from prior L4: the runtime target list is duplicated between `CMakeLists.txt:617-625` and `scripts/package.ps1:25-34`. They currently match exactly (the same eight targets) and the installed hashes match the package payload, but a future edit to one list can silently drift from the other because packaging stages `build/bin` directly and does not exercise `cmake --install`. This review accepts it as a Low maintainability residual; the current lists are consistent. | Stage through `cmake --install` or keep one shared list, and add a parity check. |
| P5 | Low | Carried from prior L5: `scripts/package.ps1:11` still runs `build.ps1` without `-RunTests` and never invokes CTest, so a package can be produced from a build whose tests fail. This review independently ran 126/126 tests and CTest 1/1, so the current artifact is test-clean; the workflow gap remains. | Add a `ctest` gate (or `-RunTests`) before staging for release packages. |
| P6 | Low | Carried from prior L6: TASKS still lists T-019 under `## Completed` while `docs/PACKAGING.md:49-50` says "T-019 remains partial for an installer", and the T-019 entry still does not link the committed prior review (`c772b17`). The scope can be read as portable packaging completed plus installer deferred, but the wording is ambiguous. This review accepts it as a Low status/documentation residual. | Split the record into "portable packaging completed (with review)" and an installer backlog item, or move T-019 to a partial row; link both reviews from TASKS. |

### M1 closure

M1 from the prior review is fully fixed:

- `CMakeLists.txt:6-9` sets `CMAKE_MSVC_RUNTIME_LIBRARY` to
  `MultiThreaded$<$<CONFIG:Debug>:Debug>` globally, before any target is
  created. The existing per-target static settings on the proxies and
  `vultra_d3d11_app` remain consistent.
- `build/build.ninja` shows `-MT` on all 62 compile rules; no `-MD` rule was
  present.
- `dumpbin /dependents` on all eight files in the extracted archive, and again
  on the reproduced archive, shows no `MSVCP140.dll`, `VCRUNTIME140.dll`,
  `VCRUNTIME140_1.dll` or `api-ms-win-crt-*` imports. The only imports are
  Windows/OS DLLs (`KERNEL32`, `USER32`, `GDI32`, `ADVAPI32`, `SHELL32`,
  `ole32`, `VERSION`, `d2d1`, `DWrite`, `dwmapi`, `d3d11`, `d3d12`, `dxgi`).
- The helper/proxy ABI is still a caller-owned byte buffer and/or shared NT
  handle (`src/translate/live_render.cpp`), so the static-static CRT change does
  not introduce a cross-CRT allocation/free boundary. The proxy keeps the helper
  loaded until process exit as before.

## Verification

### Tree and tests

- HEAD is `83d13c5a2bff7f02f57aa5ca4972d9d9a9573195`; `git status --short` was
  empty before this review.
- `git diff --check` reported no whitespace errors (exit 0).
- `build\bin\vultra_tests.exe` reports **126 test(s), 0 failure(s)**.
- CTest (`ctest --test-dir build --output-on-failure -C Release`) reports
  **1/1 passed** (1.16 s).
- `scripts/package.ps1` is unchanged since the previous review
  (`git diff --name-only 5ea59a8..HEAD -- scripts/package.ps1` is empty), so the
  prior missing-output and capture/secret allowlist tests still apply.

### Archived artifact and manifest

- `artifacts/Vultra-0.1.0-win64.zip` is 2,402,272 bytes with SHA-256
  `79ED7042144CD2C8C4BBE0C86C773BC301E36E44D966705D8E0D5ECC2783BF01`, exactly
  matching `docs/benchmarks/2026-12-09-t019-package.txt`.
- The zip contains 13 entries: 12 payload files plus `package-manifest.json`.
  The manifest lists 12 payload files, does not self-list, and all 12 sizes and
  SHA-256 values match the extracted files exactly (0 mismatches).
- Extracted `vultra_bench.exe --list-gpus` exited 0 and reported build
  `2026-12-09T19:06:50Z bfa2ad732ced`, matching the manifest commit
  `bfa2ad732cedf3c2f6f9cd0cb38f1182387c64d4`.
- Extracted `vultra_dxbc_spirv.exe` printed its usage and returned the expected
  argument error; the dumpbin audit, not this run, is what proves the absence of
  a VC++ runtime dependency.
- The archive contains only the expected eight binaries, four documents and
  manifest; no unit tests, mocks, PDBs, captures, raw frames or user data.
- Current `README.md`, `LICENSES.md` and `docs/PACKAGING.md` match the archive
  manifest hashes. Current `CHANGELOG.md` differs from the archived copy because
  `83d13c5` rewrote the T-019 size/count text after the archive was built; this
  is N1, not a manifest mismatch.

### Reproduction from HEAD

`scripts/package.ps1 -Configuration Release -Output %TEMP%\...` ran from clean
HEAD and produced:

```
version=0.1.0
commit=83d13c5a2bff7f02f57aa5ca4972d9d9a9573195
bytes=2402288
sha256=279D933F6A4E52150374CCA52A0B225CD4AAB8D959501D9FD4496FB510DA30E3
files=12
```

The reproduced manifest lists all 12 payload files with 0 internal size/hash
mismatches; extracted `vultra_bench.exe --list-gpus` exited 0 and reported build
`2026-12-09T19:09:20Z 83d13c5a2bff`, matching the new manifest commit. The
reproduced archive's `CHANGELOG.md` says 2,402,272 bytes while the reproduced
archive is 2,402,288 bytes, confirming N1.

### Static-runtime audit

`dumpbin /dependents` on the extracted archive and the reproduced archive:

| Binary | MSVCP/VCRUNTIME/UCRT imports | Remaining imports |
|--------|-------------------------------|-------------------|
| `Vultra.exe` | none | `d2d1`, `DWrite`, `dwmapi`, `SHELL32`, `ole32`, `USER32`, `GDI32`, `ADVAPI32`, `VERSION`, `KERNEL32` |
| `vultra_bench.exe` | none | `d3d11`, `d3d12`, `dxgi`, `VERSION`, `USER32`, `KERNEL32`, `GDI32`, `SHELL32`, `ole32`, `ADVAPI32` |
| `vultra_dxbc_spirv.exe` | none | `KERNEL32` |
| `vultra_live_render.dll` | none | `KERNEL32`, `ADVAPI32` |
| `vultra_d3d11_proxy.dll` | none | `KERNEL32` |
| `vultra_dxgi_proxy.dll` | none | `KERNEL32` |
| `vultra_d3dcompiler_proxy.dll` | none | `KERNEL32` |
| `vultra_d3d11_app.exe` | none | `d3d11`, `dxgi`, `USER32`, `KERNEL32` |

All eight packaged targets, including the three proxies and the synthetic app,
are covered. No `-MD` compile rule remains in `build.ninja`.

### Install layout and target parity

- `cmake --install build --prefix <temp> --config Release` exited 0 and
  installed exactly 12 files: the same eight runtime binaries, `README.md`,
  `LICENSES.md`, `CHANGELOG.md` and `docs/PACKAGING.md`.
- The installed file names match the package payload exactly. All 12 installed
  file hashes match the corresponding reproduced package files (0 diffs).
- No tests, mocks, PDBs, captures or intermediate files were installed.
- The source-level target lists match: CMake install lists
  `Vultra`, `vultra_bench`, `vultra_dxbc_spirv`, `vultra_live_render`,
  `vultra_d3d11_proxy`, `vultra_dxgi_proxy`, `vultra_d3dcompiler_proxy`,
  `vultra_d3d11_app`; `package.ps1` lists the same eight. P4 remains a
  maintainability risk, not a current mismatch.

### Documentation and residuals

- `docs/PACKAGING.md:3-4` still states the portable zip is not an MSI or signed
  installer; `:47-48` keeps the proxies opt-in and never installed over
  System32; `:49-50` lists no code signing, MSI, auto-update, uninstaller,
  runtime version management or rollback.
- `docs/PACKAGING.md:46-48` now states the static MSVC runtime and no VC++
  2015-2022 redistributable requirement; the import audit confirms that for all
  packaged binaries.
- `BENCHMARKS.md:2634-2651`, `TASKS.md:125`, `CHANGELOG.md:277-281` and the
  evidence file now report 2,402,272 bytes, 12 payload files plus manifest, and
  the static runtime. `PROJECT_STATE.md:80` still has the old "12 files"
  wording (P3).
- The carried-forward Lows are documented in the committed prior review
  `docs/reviews/2026-12-09-agent-10-packaging-t019.md`; this review accepts P1,
  P2, P4, P5 and P6 as non-blocking residuals and records P3 as partially fixed.
  N1 and N2 are new documentation-only findings.

## Accepted residuals

- No MSI, code signing, auto-update, uninstaller, runtime version management or
  rollback; these installer residuals remain documented and outside this
  milestone.
- Proxies remain developer/opt-in and are never installed over system DLLs.
- The package is Windows x64 and Vulkan-driver dependent; it is not a universal
  or single-file build.
- The archive is git-ignored; the committed evidence records its size and hash.
- Archive bytes are not reproducible; only the staging layout is deterministic.
- A dirty tree can still be packaged with a clean-commit manifest.
- Packaging still lacks an automated CTest gate.
- The CMake install target list and `package.ps1` binary list are manually
  duplicated.
- T-019 status wording and the review link are not yet updated in TASKS.
- No clean Windows machine without Visual Studio was available; the static-CRT
  claim is established from the full dumpbin import audit, the `-MT` build flags
  and successful runs of `vultra_bench.exe` and `vultra_dxbc_spirv.exe` from the
  extracted archive.

## Decision

**M1 is fixed and T-019 is accepted as the portable packaging milestone.** There
are no Critical, High or Medium findings. The archived artifact and manifest are
internally consistent, all eight packaged binaries are static-CRT and free of
MSVCP/VCRUNTIME imports, the install layout matches the package payload, and
126/126 tests plus CTest 1/1 pass.

The new Lows N1 (packaged CHANGELOG size) and N2 (stale dynamic-CRT statements),
plus the carried-forward Lows P1-P6, are documentation/process residuals. They do
not block the portable packaging milestone, but N1 and N2 should be fixed in a
small follow-up so the package's own docs do not contradict the verified
artifact. The installer residuals listed in `docs/PACKAGING.md` (MSI, signing,
auto-update, uninstaller, runtime version management/rollback) remain open and
are explicitly accepted as out of scope for T-019's portable milestone.
