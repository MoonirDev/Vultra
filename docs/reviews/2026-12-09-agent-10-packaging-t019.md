# Agent 10 independent review - T-019 portable packaging

- Date: 2026-12-09
- Reviewer: Agent 10 (independent security, compatibility and review)
- Reviewed state: HEAD `5ea59a80bc7c67348da8164d898254da76c1dd6b` ("Refresh
  T-019 package evidence"), clean worktree before this review. Packaging
  implementation `ea3d303`, evidence `30eeb66`, README `79b37f8`, evidence
  refresh `5ea59a8`.
- Scope: `CMakeLists.txt` portable install rules; `scripts/package.ps1`;
  `docs/PACKAGING.md`; the packaging sections of `README.md`, `TASKS.md`,
  `BENCHMARKS.md`, `PROJECT_STATE.md` and `CHANGELOG.md`; evidence
  `docs/benchmarks/2026-12-09-t019-package.txt` and
  `...-package-manifest.json`; local ignored artifact
  `artifacts/Vultra-0.1.0-win64.zip`.
- Verdict: **Conditionally acceptable as a portable packaging milestone; not
  clean for unconditional acceptance.** No Critical or High findings. One
  Medium: the archive is not self-contained on a clean Windows installation
  because the launcher, benchmark CLI, DXBC CLI and live helper import the MSVC
  2015-2022 runtime DLLs, which are neither packaged nor listed as a
  prerequisite. The packaging mechanics, install layout, evidence hashes,
  capture exclusion and opt-in proxy stance verify correctly. Fix M1 or
  explicitly document and check the redistributable prerequisite; L1-L6 can
  remain as residuals. The installer residuals (MSI, signing, auto-update,
  uninstaller, runtime version management/rollback) are honestly listed and are
  outside this milestone.

I did not modify implementation, test, build or evidence files. This review adds
only this document and temporary files under `%TEMP%`.

## Scope and claim boundary

T-019 is a portable Windows x64 directory/zip milestone, not an installer. The
package contains eight runtime binaries (`Vultra.exe`, `vultra_bench.exe`,
`vultra_dxbc_spirv.exe`, `vultra_live_render.dll`, three proxy DLLs and the
synthetic `vultra_d3d11_app.exe`), four documents (`README.md`, `LICENSES.md`,
`CHANGELOG.md`, `docs/PACKAGING.md`) and `package-manifest.json`. Unit tests,
mock backends, PDBs, captures and intermediate files are not payload. The three
proxies are developer/opt-in staging DLLs; neither `cmake --install` nor the zip
places them in System32.

The archive is git-ignored, so the committed evidence is the record of the
build; I verified the local artifact named in the task.

## Findings

| ID | Severity | Finding | Recommendation |
|----|----------|---------|----------------|
| M1 | Medium | The package requires the MSVC 2015-2022 x64 runtime but does not ship or document it. `CMakeLists.txt` sets `MSVC_RUNTIME_LIBRARY` to the static CRT only for the three proxies and `vultra_d3d11_app` (`:490-491`, `:508-509`, `:525-526`, `:548-549`). `Vultra`, `vultra_bench`, `vultra_dxbc_spirv` and `vultra_live_render` use the default dynamic CRT (`:576`, `:563`, `:537`, `:474`). `dumpbin /dependents` on the extracted archive reports `MSVCP140.dll`, `VCRUNTIME140.dll` and `VCRUNTIME140_1.dll` for all four. None of those DLLs is in the 13-entry archive, and `docs/PACKAGING.md:44-52` lists only Windows/Vulkan requirements. On a clean Windows 10/11 installation without the VC++ 2015-2022 x64 redistributable, the launcher, benchmark CLI, DXBC CLI and live helper fail to load; the proxies and synthetic app still run. The build machine has Visual Studio installed, so the tested runs pass and do not expose the gap. | Link the four affected targets with the static CRT (`MultiThreaded$<$<CONFIG:Debug>:Debug>`, as the proxies already do), or ship the app-local Microsoft runtime DLLs and document the prerequisite. Add a `dumpbin` dependency check to `package.ps1`, and state the requirement in `docs/PACKAGING.md` and the README package section. If a documented redist prerequisite is accepted instead, add a startup check or a clear "requires VC++ 2015-2022 x64" note so the package is not described as clean-machine portable. |
| L1 | Low | The archive hash is build-specific, not reproducible. The archived evidence itself is internally correct, but rebuilding from HEAD produced 1,845,647 bytes and `5147747C...` versus the archived 1,845,648 bytes and `FA513831...`. The commit differs because HEAD is the evidence-refresh commit; `CHANGELOG.md` changed after the archived build; `built_at_utc` is the staging time and is inside the archive; and the configure-time `VULTRA_BUILD_TIMESTAMP` is compiled into every `vultra_core`-linked binary (`CMakeLists.txt:446`, `:465`). `Compress-Archive` also stores file timestamps. The proxies and synthetic app, which do not link `vultra_core`, were byte-identical across the two builds. `docs/PACKAGING.md:25` correctly says "deterministic-layout", not byte-reproducible, so this is a precision issue in the evidence/status wording rather than a false claim about layout. | State that the archive SHA-256 identifies one staging run and is not reproducible byte-for-byte. If reproducible release artifacts are wanted, use a fixed build timestamp (for example `SOURCE_DATE_EPOCH`), keep the volatile manifest outside the hashed payload or derive it deterministically, and normalize zip timestamps. At minimum, record the embedded build ID in the manifest and stop quoting the old hash as if a rebuild should match it. |
| L2 | Low | The manifest can claim a clean git commit for a dirty tree. `scripts/package.ps1:46` records only `git rev-parse HEAD`; it never checks `git status --porcelain` and does not check the native git exit code. `CMakeLists.txt:433-441` appends `-dirty` to the binary build ID, but the manifest commit field does not carry that marker. A package built from uncommitted source can therefore be labelled with a commit that does not describe its contents. A git failure is not diagnosed explicitly: a missing HEAD can surface as a null-method error at `.Trim()` rather than a clear packaging error. | Fail packaging when the tree is dirty or git is unavailable, or record `dirty: true` plus the full embedded build ID alongside the commit. Check `$LASTEXITCODE` after `git` and fail with a clear message. |
| L3 | Low | The documented file count is ambiguous. The zip has 13 entries: 12 manifest-listed payload files plus `package-manifest.json`. The manifest correctly lists 12 because it cannot hash itself, but `TASKS.md:125`, `PROJECT_STATE.md:80`, `BENCHMARKS.md:2640-2647` and the script output (`files=12`) say "12 files" without naming the manifest as a 13th entry. The evidence text lists the manifest separately, so the omission is visible but easy to misread. | Say "12 payload files plus `package-manifest.json`" (or report 13 archive entries) consistently in the script output, evidence and status tables. |
| L4 | Low | The runtime file list is duplicated between `CMakeLists.txt:611-621` and `scripts/package.ps1:25-44`. Both currently list the same eight binaries and four documents, and the install layout matched the zip in this review, but the lists can drift. `package.ps1` stages `build/bin` directly and never exercises the install rules, so a broken install rule would not fail packaging; a target added to CMake install would silently be absent from the zip until the script is edited too. | Use one source of truth: stage through `cmake --install` and add the manifest/zip, or generate both lists from a shared manifest. Add a parity check between the staged payload and the install tree. |
| L5 | Low | Packaging does not gate on tests. `scripts/package.ps1:11` runs `build.ps1` without `-RunTests`, and the script never invokes CTest. A build whose tests fail can still produce a zip and a manifest. The evidence and this review independently show 126/126 tests and CTest 1/1, but the packaging workflow itself does not enforce that. | Run `ctest` (or expose `-RunTests`) before staging and abort on failure, at least for release packaging and CI. |
| L6 | Low | T-019 status wording is inconsistent. `TASKS.md:125` lists T-019 under `## Completed`, while `docs/PACKAGING.md:49-50` says "T-019 remains partial for an installer." The TASKS entry also has no review link yet. Both statements can be true if the portable-packaging milestone is complete and the installer is a separate deferred scope, but the current wording leaves the completion scope unclear. | Split the record explicitly: portable packaging completed (with this review and L1-L6 residuals) plus an installer backlog item, or move T-019 to a partial/backlog row. Link this review from TASKS after acceptance and update the file-count wording per L3. |

### M1 detail

`dumpbin /dependents` on the extracted archive:

| Binary | CRT imports | Static CRT? |
|--------|-------------|-------------|
| `Vultra.exe` | `MSVCP140.dll`, `VCRUNTIME140.dll`, `VCRUNTIME140_1.dll` | no |
| `vultra_bench.exe` | `MSVCP140.dll`, `VCRUNTIME140.dll`, `VCRUNTIME140_1.dll` | no |
| `vultra_dxbc_spirv.exe` | `MSVCP140.dll`, `VCRUNTIME140.dll`, `VCRUNTIME140_1.dll` | no |
| `vultra_live_render.dll` | `MSVCP140.dll`, `VCRUNTIME140.dll`, `VCRUNTIME140_1.dll` | no |
| `vultra_d3d11_proxy.dll` | `KERNEL32.dll` only | yes |
| `vultra_dxgi_proxy.dll` | `KERNEL32.dll` only | yes |
| `vultra_d3dcompiler_proxy.dll` | `KERNEL32.dll` only | yes |
| `vultra_d3d11_app.exe` | `d3d11.dll`, `dxgi.dll`, `USER32.dll`, `KERNEL32.dll` | yes |

The Universal CRT (`api-ms-win-crt-*`) is a Windows component, but
`MSVCP140`/`VCRUNTIME140`/`VCRUNTIME140_1` are supplied by the Visual C++
Redistributable, not by a default Windows 10/11 installation. The package worked
on the review machine because Visual Studio is installed. This is a portability
and documentation defect, not a security or data-integrity defect, hence Medium.

## Verification

### Tree and tests

- `git rev-parse HEAD` is `5ea59a80bc7c67348da8164d898254da76c1dd6b`; `git status
  --short` was empty before this review.
- `git diff --check` reported no whitespace errors (exit 0).
- `build\bin\vultra_tests.exe` reports **126 test(s), 0 failure(s)**.
- CTest (`ctest --test-dir build --output-on-failure -C Release`) reports
  **1/1 passed** (0.98 s).

### Archived artifact

- `artifacts/Vultra-0.1.0-win64.zip` is 1,845,648 bytes with SHA-256
  `FA5138310712AB09C7C92736DE1DB09157C0EFF12236A500B3ACB58ECE0C5B7D`, exactly
  matching `docs/benchmarks/2026-12-09-t019-package.txt`.
- The zip contains 13 entries. The manifest lists 12 payload files and does not
  list itself; all 12 sizes and SHA-256 values match the extracted files exactly
  (0 mismatches). The archive's other entry is `package-manifest.json`.
- Extracted `vultra_bench.exe --list-gpus` exited 0, enumerated the RTX 5060,
  RTX 3050 and AMD iGPU, and reported build
  `2026-12-09T18:57:43Z 79b37f88199c`, matching the manifest commit prefix.
- The archive contains only the expected 8 binaries, 4 documents and manifest:
  no `vultra_tests.exe`, PDBs, mocks, captures, raw frames or user data. The
  `vultra_d3d11_app.exe` is the documented synthetic capture app, not a unit
  test.

### Install layout

- `cmake --install build --prefix <temp> --config Release` exited 0 and
  installed exactly the same 12-file payload: the 8 runtime binaries,
  `README.md`, `LICENSES.md`, `CHANGELOG.md` and `docs/PACKAGING.md`.
- No tests, mocks, PDBs, captures or intermediate shader files were installed.
  `docs/PACKAGING.md:27-28` ("same runtime layout without the manifest or zip")
  is accurate.

### Packaging script behavior

- A temporary repository with an exact copy of `package.ps1` and a no-op build
  script was used to test the post-build checks. Removing
  `vultra_dxgi_proxy.dll` made the script throw `missing build output` and exit
  1 before creating a zip.
- Adding decoys to `build/bin` (`game-capture.bin`, `session-token.txt`,
  `captures/frame.raw`, `vultra_tests.exe`, `mock_backend.dll`, a PDB) produced
  an archive with only the 13 expected entries; none of the decoys or secrets
  were copied. The manifest listed 12 files and the commit of the temporary
  repository.
- Two consecutive sandbox runs produced the same 13-entry order and root layout:
  `docs\PACKAGING.md`, `CHANGELOG.md`, `LICENSES.md`, `package-manifest.json`,
  `README.md`, then the eight binaries. The staging layout is deterministic;
  file timestamps still make the bytes differ, which is L1.

### Reproduction from HEAD

`powershell -ExecutionPolicy Bypass -File .\scripts\package.ps1 -Configuration
Release -Output %TEMP%\vultra-t019-repro.zip` ran from clean HEAD and produced:

```
version=0.1.0
commit=5ea59a80bc7c67348da8164d898254da76c1dd6b
bytes=1845647
sha256=5147747C67187B02BED5BC91CABC9A40BD28FCD247EAF678B116912349589F29
files=12
```

The rebuilt manifest lists all 12 payload files with 0 internal size/hash
mismatches; extracted `vultra_bench.exe --list-gpus` exited 0 and reported build
`2026-12-09T19:00:24Z 5ea59a80bc7c`, matching the new manifest commit prefix.

The difference from the archived build is expected but confirms L1:

| Item | Archived evidence | Rebuild from HEAD | Cause |
|------|-------------------|-------------------|-------|
| Archive bytes | 1,845,648 | 1,845,647 | changed content/timestamps |
| Archive SHA-256 | `FA513831...` | `5147747C...` | changed content |
| Manifest commit | `79b37f8...` | `5ea59a8...` | HEAD moved to the evidence refresh |
| `built_at_utc` | 18:58:02Z | 19:00:43Z | staging time |
| `CHANGELOG.md` | `2DA0F66E...` | `8FA76D54...` | evidence-refresh commit changed T-019 text |
| Core-linked binaries | archived hashes | new hashes | `VULTRA_BUILD_ID` timestamp in `vultra_core` |
| Proxies + `vultra_d3d11_app.exe` | archived hashes | identical | no `vultra_core`/build-ID link |

### Documentation honesty

- `docs/PACKAGING.md:3-4` states that Vultra ships as a portable directory/zip,
  not an MSI or signed installer.
- `docs/PACKAGING.md:47-50` states that proxies are never installed over
  System32, are staged per run and are developer/opt-in only, and that no code
  signing, MSI, auto-update, uninstaller, runtime version management or rollback
  exists yet (T-019 remains partial for an installer).
- `README.md:333-336`, `BENCHMARKS.md:2645-2650`, `TASKS.md:125` and
  `CHANGELOG.md:277-281` repeat the no-MSI/signing/auto-update/uninstaller
  limitation and the opt-in proxy scope. The only documentation omission found
  is the MSVC runtime prerequisite (M1).

## Accepted residuals

- No MSI, code signing, auto-update, uninstaller, runtime version management or
  rollback; these are listed in `docs/PACKAGING.md` and TASKS.
- Proxies remain developer/opt-in and are never installed over system DLLs.
- The binaries carry no Windows `VERSIONINFO` resource (`FileVersion` and
  `ProductVersion` are empty); the version is visible in the package name, the
  manifest and the runtime build banner. This is consistent with the explicit
  "no runtime version management" limitation but should be revisited when a
  Windows installer is added.
- The archive is deliberately not committed (`.gitignore` ignores
  `artifacts/`); the evidence records its size and hash.
- No clean Windows machine without Visual Studio was available for an end-to-end
  launch test; M1 is established from the PE import table and archive contents.
- L1-L6 are accepted as residuals only after M1 is fixed or explicitly
  documented with a checked prerequisite.

## Decision

**T-019 is not clean enough for unconditional acceptance at HEAD `5ea59a8`
because of M1.** No Critical or High findings. The packaging implementation,
install layout, manifest integrity, allowlist-based capture/secret exclusion,
archive evidence and opt-in proxy handling are correct; the 126/126 tests and
CTest 1/1 pass.

After M1 is fixed (static CRT for the four affected targets, or an app-local
runtime plus a documented and checked prerequisite), T-019 is acceptable as a
portable packaging milestone with the listed installer residuals: no MSI, code
signing, auto-update, uninstaller, runtime version management or rollback. If
the project instead accepts a documented VC++ redistributable prerequisite,
M1 may be closed as a documentation-only residual, but the package must not be
described as clean-machine portable until that prerequisite is stated and
checked. L1-L6 are non-blocking improvements.
