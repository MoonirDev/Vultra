# Vultra Portable Packaging

Vultra currently ships as a portable Windows x64 directory/zip, not an MSI or
signed installer. The package is built from `build/bin` after a Release build and
contains the launcher, benchmark CLI, DXBC-to-SPIR-V CLI, live-render helper and
opt-in D3D11/DXGI/D3DCompiler proxy DLLs.

## Build and package

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\package.ps1 `
  -Configuration Release
```

Output: `artifacts\Vultra-<version>-win64.zip` (override with `-Output`).

The script:

1. refuses a dirty working tree unless `-AllowDirty` is passed;
2. runs `scripts/build.ps1 -Configuration Release -RunTests`;
3. reads the version from `CMakeLists.txt`;
4. stages only the runtime binaries plus README, LICENSES, CHANGELOG and this
   packaging document;
5. writes `package-manifest.json` with the git commit, build time, file sizes and
   SHA-256 hashes;
6. creates a deterministic-layout zip and prints its size and SHA-256.

`cmake --install build --prefix <dir> --config Release` provides the same runtime
layout without the manifest or zip.

## Package contents

- `Vultra.exe` - Win32/Direct2D launcher.
- `vultra_bench.exe` - benchmark, probes and replay harnesses.
- `vultra_dxbc_spirv.exe` - checked external DXBC-to-SPIR-V wrapper.
- `vultra_live_render.dll` - opt-in in-process live helper.
- `vultra_d3d11_proxy.dll`, `vultra_dxgi_proxy.dll`,
  `vultra_d3dcompiler_proxy.dll` - opt-in staging proxies.
- `vultra_d3d11_app.exe` - synthetic D3D11 test application.
- README, LICENSES, CHANGELOG, `docs/PACKAGING.md`, and
  `package-manifest.json`.

Tests, mock backends and intermediate files are not packaged.

## Requirements and limitations

- Windows 10/11 x64 and a Vulkan-capable driver for Vulkan benchmarks.
- The package uses the static MSVC runtime; no VC++ 2015-2022 redistributable is
  required.
- The proxies are never installed over System32. They are staged per run under
  unique temporary names and are developer/opt-in only.
- No code signing, MSI, auto-update, uninstaller, runtime version management or
  rollback is implemented yet (T-019 remains partial for an installer).
- The package is built for the current CPU architecture only; it is not a
  universal or single-file build.
- The archive contains no game captures, raw frames or user data.
