param(
    [string[]]$GameDirs = @(
        "G:\SteamLibrary\steamapps\common\20MinuteTillDawn",
        "D:\SteamLibrary\steamapps\common\Aperture Desk Job\game\bin\win64"
    ),
    [string]$ProxyBin = "",
    [switch]$SkipTempBgra,
    [switch]$SkipTempFrames,
    [string[]]$ExpectedRawPaths = @()
)

$ErrorActionPreference = "Stop"
$repoRoot = Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($ProxyBin)) {
    $ProxyBin = Join-Path $repoRoot "build\bin"
}

$failures = @()

$proxyHashes = @{}
foreach ($name in @("vultra_d3d11_proxy.dll", "vultra_dxgi_proxy.dll")) {
    $path = Join-Path $ProxyBin $name
    if (-not (Test-Path $path)) {
        $failures += "missing proxy binary: $path"
        continue
    }
    $hash = (Get-FileHash $path -Algorithm SHA256).Hash
    $proxyHashes[$hash] = $name
}

$staged = @()
foreach ($dir in $GameDirs) {
    if (-not (Test-Path $dir)) { continue }
    foreach ($name in @("d3d11.dll", "dxgi.dll", "vultra_live_render.dll")) {
        $path = Join-Path $dir $name
        if (-not (Test-Path $path)) { continue }
        $hash = (Get-FileHash $path -Algorithm SHA256).Hash
        if ($proxyHashes.ContainsKey($hash)) {
            $staged += $path
            continue
        }
        # Catch stale Vultra proxies from an older build. A legitimate game-local
        # D3D DLL is very unlikely to contain the Vultra marker.
        $item = Get-Item $path
        if ($item.Length -lt 16MB) {
            $bytes = [System.IO.File]::ReadAllBytes($path)
            $text = [System.Text.Encoding]::ASCII.GetString($bytes)
            if ($text.Contains("Vultra")) {
                $staged += "$path (Vultra marker, non-current build)"
            }
        }
    }
}
if ($staged.Count -ne 0) {
    $failures += "staged proxy files remain: $($staged -join ', ')"
}

foreach ($rawPath in $ExpectedRawPaths) {
    if (-not [string]::IsNullOrWhiteSpace($rawPath) -and (Test-Path $rawPath)) {
        $failures += "expected raw output was not removed: $rawPath"
    }
}

$processes = @(Get-Process -ErrorAction SilentlyContinue |
    Where-Object { $_.ProcessName -match 'MinutesTillDawn|deskjob|vultra_bench|vultra_tests' })
if ($processes.Count -ne 0) {
    $names = ($processes | ForEach-Object { "$($_.ProcessName)($($_.Id))" }) -join ', '
    $failures += "processes remain: $names"
}

# The MRT probe DXBC is compiled from in-repo HLSL and contains no game data;
# it is the only allowed tracked DXBC.
$allowedDxbc = @(
    'docs/benchmarks/2026-12-08-mrt-synthetic-vs.dxbc',
    'docs/benchmarks/2026-12-08-mrt-synthetic-ps.dxbc',
    'docs/benchmarks/2026-12-08-mrt-synthetic-multi-ps.dxbc'
)
$trackedDxbc = @(git -C $repoRoot ls-files '*.dxbc' | Where-Object {
    $_ -notin $allowedDxbc
})
if ($trackedDxbc.Count -ne 0) {
    $failures += "tracked DXBC files: $($trackedDxbc -join ', ')"
}
$allowedDxbcHashes = @{
    'docs/benchmarks/2026-12-08-mrt-synthetic-vs.dxbc' = 'DCC60D3F5F9E552E691124677E28A3EA87BC3C2FA17ED93C2FD8353AF1550169'
    'docs/benchmarks/2026-12-08-mrt-synthetic-ps.dxbc' = '090AC0AC29532247BE920267A9DDD112B3DADEF0A68E2A412F617B48C728774C'
    'docs/benchmarks/2026-12-08-mrt-synthetic-multi-ps.dxbc' = 'F6CE4D7060FB645CE052D7797F1CCFD82DD3B9CF44EFB2E6E238D9E6FC5CB9F1'
}
foreach ($allowed in $allowedDxbc) {
    $path = Join-Path $repoRoot $allowed
    if (-not (Test-Path $path)) {
        $failures += "missing allowed synthetic DXBC: $allowed"
        continue
    }
    $hash = (Get-FileHash $path -Algorithm SHA256).Hash
    if ($hash -ne $allowedDxbcHashes[$allowed]) {
        $failures += "allowed synthetic DXBC hash changed: $allowed"
    }
}

if (-not $SkipTempBgra) {
    # Exclude the coding environment's own scratchpad; every other BGRA under
    # TEMP is treated as a possible Vultra raw output, regardless of its name.
    $bgra = @(Get-ChildItem $env:TEMP -Filter '*.bgra' -File -Recurse -ErrorAction SilentlyContinue |
        Where-Object { $_.FullName -notmatch '\\claude\\' })
    if ($bgra.Count -ne 0) {
        $failures += "temporary BGRA files remain: $($bgra.FullName -join ', ')"
    }
}

if (-not $SkipTempFrames) {
    # Raw game frames captured for AFR evidence stay external; do not leave
    # them in TEMP after the run.
    $frameDirs = @(Get-ChildItem $env:TEMP -Directory -Filter 'vultra-frames-*' -ErrorAction SilentlyContinue)
    $frames = @($frameDirs | ForEach-Object {
        Get-ChildItem $_.FullName -Filter 'frame_*.bin' -File -ErrorAction SilentlyContinue
    })
    if ($frames.Count -ne 0) {
        $failures += "temporary raw frame captures remain: $($frameDirs.FullName -join ', ')"
    }
}

if ($failures.Count -ne 0) {
    Write-Output "cleanup-check=FAILED"
    foreach ($failure in $failures) { Write-Output "  $failure" }
    exit 1
}

Write-Output "cleanup-check=ok"
Write-Output "  staged-proxies=0"
Write-Output "  game-processes=0"
Write-Output "  tracked-dxbc=0"
if ($SkipTempBgra) {
    Write-Output "  temp-bgra=skipped"
} else {
    Write-Output "  temp-bgra=0"
}
if ($SkipTempFrames) {
    Write-Output "  temp-frames=skipped"
} else {
    Write-Output "  temp-frames=0"
}
exit 0
