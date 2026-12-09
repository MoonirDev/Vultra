param(
    [string]$Configuration = "Release",
    [string]$Output = "",
    [switch]$AllowDirty
)

$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent $PSScriptRoot
$build = Join-Path $repo "build"
$bin = Join-Path $build "bin"

$dirty = (& git -C $repo status --porcelain)
if ($dirty -and -not $AllowDirty) {
    throw "working tree is dirty; commit the tree or pass -AllowDirty"
}

& (Join-Path $PSScriptRoot "build.ps1") -Configuration $Configuration -RunTests
if (-not (Test-Path $bin)) { throw "build output not found: $bin" }

$cmake = Get-Content (Join-Path $repo "CMakeLists.txt") -Raw
if ($cmake -notmatch "project\(Vultra VERSION ([0-9]+\.[0-9]+\.[0-9]+)") {
    throw "could not read the project version from CMakeLists.txt"
}
$version = $Matches[1]
$name = "Vultra-$version-win64"
$stageRoot = Join-Path $build "package"
$stage = Join-Path $stageRoot $name
if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
New-Item -ItemType Directory -Path $stage -Force | Out-Null

$binaries = @(
    "Vultra.exe",
    "vultra_bench.exe",
    "vultra_dxbc_spirv.exe",
    "vultra_live_render.dll",
    "vultra_d3d11_proxy.dll",
    "vultra_dxgi_proxy.dll",
    "vultra_d3dcompiler_proxy.dll",
    "vultra_d3d11_app.exe"
)
foreach ($item in $binaries) {
    $source = Join-Path $bin $item
    if (-not (Test-Path $source)) { throw "missing build output: $source" }
    Copy-Item $source (Join-Path $stage $item)
}
foreach ($doc in @("README.md", "LICENSES.md", "CHANGELOG.md")) {
    Copy-Item (Join-Path $repo $doc) (Join-Path $stage $doc)
}
New-Item -ItemType Directory -Path (Join-Path $stage "docs") -Force | Out-Null
Copy-Item (Join-Path $repo "docs\PACKAGING.md") (Join-Path $stage "docs\PACKAGING.md")

$commit = (& git -C $repo rev-parse HEAD).Trim()
$files = Get-ChildItem $stage -Recurse -File | ForEach-Object {
    [ordered]@{
        path = $_.FullName.Substring($stage.Length + 1).Replace('\', '/')
        bytes = $_.Length
        sha256 = (Get-FileHash $_.FullName -Algorithm SHA256).Hash
    }
}
$manifest = [ordered]@{
    schema = 1
    product = "Vultra"
    version = $version
    configuration = $Configuration
    commit = $commit
    built_at_utc = (Get-Date).ToUniversalTime().ToString("yyyy-MM-ddTHH:mm:ssZ")
    files = $files
}
$manifestPath = Join-Path $stage "package-manifest.json"
$manifest | ConvertTo-Json -Depth 5 | Set-Content $manifestPath -Encoding UTF8

if ([string]::IsNullOrWhiteSpace($Output)) {
    $Output = Join-Path $repo "artifacts\$name.zip"
}
New-Item -ItemType Directory -Path (Split-Path -Parent $Output) -Force | Out-Null
if (Test-Path $Output) { Remove-Item $Output -Force }
Compress-Archive -Path (Join-Path $stage "*") -DestinationPath $Output -CompressionLevel Optimal

$archive = Get-Item $Output
Write-Output "package=$($archive.FullName)"
Write-Output "version=$version"
Write-Output "commit=$commit"
Write-Output "bytes=$($archive.Length)"
Write-Output "sha256=$((Get-FileHash $archive.FullName -Algorithm SHA256).Hash)"
Write-Output "files=$($files.Count)"
