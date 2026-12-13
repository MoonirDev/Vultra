param(
    [string]$Config = "Release",
    [string[]]$Targets = @("vultra_d3d9_proxy", "vultra_d3d11_proxy", "vultra_dxgi_proxy", "vultra_d3d9_app")
)

# Builds the 32-bit proxies used with x86 games (Terraria, Portal, Black Mesa).
# The main build stays x64; this only produces the proxy DLLs and the D3D9 app.

$ErrorActionPreference = "Stop"
$repoRoot = Split-Path -Parent $PSScriptRoot
$buildDir = Join-Path $repoRoot "build32"

$cmake = "cmake"
if ($null -eq (Get-Command cmake -ErrorAction SilentlyContinue)) {
    $candidates = @(
        "C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe",
        "C:\Program Files\CMake\bin\cmake.exe"
    )
    $cmake = $candidates | Where-Object { Test-Path $_ } | Select-Object -First 1
    if (-not $cmake) { throw "cmake was not found on PATH" }
}

& $cmake -S $repoRoot -B $buildDir -A Win32 -DCMAKE_BUILD_TYPE=$Config
if ($LASTEXITCODE -ne 0) { throw "32-bit configure failed" }

& $cmake --build $buildDir --config $Config --target @Targets
if ($LASTEXITCODE -ne 0) { throw "32-bit build failed" }

Write-Output "32-bit proxies in $(Join-Path $buildDir ("bin\" + $Config))"
