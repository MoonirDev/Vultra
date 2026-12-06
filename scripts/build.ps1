# Vultra build script (Windows, MSVC, Ninja).
# Usage: powershell -ExecutionPolicy Bypass -File .\scripts\build.ps1 [-Configuration Release] [-Clean] [-RunTests]
param(
    [ValidateSet("Debug", "Release")]
    [string]$Configuration = "Release",
    [switch]$Clean,
    [switch]$RunTests
)

$ErrorActionPreference = "Stop"

$repo = Split-Path -Parent $PSScriptRoot
$buildDir = Join-Path $repo "build"

# Locate Visual Studio.
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) {
    throw "vswhere.exe not found. Visual Studio with the C++ workload is required."
}
$vsInstall = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsInstall) {
    throw "Visual Studio C++ tools not found."
}
$vcvars = Join-Path $vsInstall "VC\Auxiliary\Build\vcvars64.bat"
if (-not (Test-Path $vcvars)) {
    throw "vcvars64.bat not found at $vcvars"
}

# Locate CMake and Ninja: PATH first, then the VS-bundled copies.
$cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source
if (-not $cmake) {
    $candidates = Get-ChildItem (Join-Path $vsInstall "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe") -ErrorAction SilentlyContinue
    if (-not $candidates) {
        throw "CMake not found. Install CMake or the VS CMake component."
    }
    $cmake = $candidates.FullName
}
$ninja = (Get-Command ninja -ErrorAction SilentlyContinue).Source
if (-not $ninja) {
    $ninjaPath = Join-Path $vsInstall "Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"
    if (-not (Test-Path $ninjaPath)) {
        throw "Ninja not found. Install Ninja or the VS CMake component."
    }
    $ninja = $ninjaPath
}

# Vulkan SDK.
if (-not $env:VULKAN_SDK) {
    $sdk = Get-ChildItem "C:\VulkanSDK" -Directory -ErrorAction SilentlyContinue |
        Sort-Object Name -Descending | Select-Object -First 1
    if ($sdk) {
        $env:VULKAN_SDK = $sdk.FullName
    } else {
        throw "Vulkan SDK not found. Install it or set VULKAN_SDK."
    }
}

$env:PATH = "$(Split-Path $ninja);$(Split-Path $cmake);$env:PATH"

if ($Clean -and (Test-Path $buildDir)) {
    Remove-Item -Recurse -Force $buildDir
}

$configure = @(
    "-S", "`"$repo`"",
    "-B", "`"$buildDir`"",
    "-G", "Ninja",
    "-DCMAKE_BUILD_TYPE=$Configuration",
    "-DCMAKE_MAKE_PROGRAM=`"$ninja`""
) -join " "
$build = "cmake --build `"$buildDir`" --config $Configuration"

$cmd = "call `"$vcvars`" >nul 2>&1 && `"$cmake`" $configure && $build"
Write-Host "== Configuring and building Vultra ($Configuration) =="
cmd.exe /c $cmd
if ($LASTEXITCODE -ne 0) {
    throw "Build failed with exit code $LASTEXITCODE"
}

Write-Host ""
Write-Host "Build complete: $(Join-Path $buildDir 'bin')"

if ($RunTests) {
    Write-Host "== Running unit tests =="
    ctest --test-dir $buildDir --output-on-failure -C $Configuration
    if ($LASTEXITCODE -ne 0) {
        throw "Tests failed with exit code $LASTEXITCODE"
    }
}
