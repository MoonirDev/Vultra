param(
    [string]$Bench = ".\build\bin\vultra_bench.exe",
    [string]$Tests = ".\build\bin\vultra_tests.exe",
    [string]$Racket = "$env:TEMP\vultra-racket",
    [string]$Chain = "$env:TEMP\vultra-20mtd-2593b",
    [string]$D3d9Draw1 = "$env:TEMP\vultra-d3d9-index-1",
    [string]$D3d9Draw2 = "$env:TEMP\vultra-d3d9-draw2",
    [string]$GlCapture = "$env:TEMP\vultra-gl-x86-4units"
)

# Standard regression set: unit tests, game draw replays, the live frame
# chain, and the D3D9 proxy draws. Exits non-zero when an expected result
# changes, so it can gate future changes.
# Requires the captures above in %TEMP%, VULTRA_DXBC_SPIRV_BACKEND and (for
# the GL item) VULTRA_GLSL_SPIRV_BACKEND.

$ErrorActionPreference = "Stop"
$failures = @()
$known = @()

function Run-Bench {
    param([string[]]$Arguments, [string]$Name)
    $json = Join-Path $env:TEMP ("vultra-regression-" + $Name + ".json")
    if (Test-Path $json) { Remove-Item $json -Force }
    & $Bench @Arguments --json $json 2>&1 | Out-Null
    if (-not (Test-Path $json)) { return $null }
    return Get-Content $json -Raw | ConvertFrom-Json
}

# Unit tests.
$testOutput = & $Tests 2>&1 | Select-Object -Last 1
$testOutput
if ($testOutput -notmatch '(\d+) test\(s\), 0 failure\(s\)') {
    $failures += "unit tests: $testOutput"
}

# Racket draws. draw_1 is a known limitation (missing cube texture).
for ($draw = 0; $draw -le 3; $draw++) {
    $result = Run-Bench -Name "racket-$draw" -Arguments @(
        "--translation-draw-replay", "--draw-capture-dir", (Join-Path $Racket "draw_$draw"),
        "--draw-replay-external-backend", "--draw-replay-shader-dir", (Join-Path $Racket "shaders"),
        "--validation")
    if ($null -eq $result) { $failures += "racket draw_$draw : no report"; continue }
    if ($draw -eq 1) {
        if ($result.pixels_match) { $known += "racket draw_1 now matches - update the expectation" }
        else { $known += "racket draw_1 : known mismatch (missing cube texture)" }
    } elseif (-not $result.pixels_match) {
        $failures += "racket draw_$draw : mismatch"
    }
}

# 20MTD single draw.
$result = Run-Bench -Name "20mtd-2602" -Arguments @(
    "--translation-draw-replay", "--draw-capture-dir", (Join-Path $Chain "draw_2602"),
    "--draw-replay-external-backend", "--draw-replay-shader-dir", (Join-Path $Chain "shaders"),
    "--validation")
if ($null -eq $result -or -not $result.pixels_match) { $failures += "20MTD 2602 : mismatch" }

# Live 10-draw chain.
$result = Run-Bench -Name "chain" -Arguments @(
    "--translation-frame-sequence", "--draw-capture-dir", $Chain,
    "--draw-replay-external-backend", "--draw-replay-shader-dir", (Join-Path $Chain "shaders"),
    "--validation", "--gpus", "0,1,3")
if ($null -eq $result -or $result.outcome -ne "frame-sequence-replayed") {
    $failures += "chain 2593-2602 : not replayed"
}

# OpenGL shim capture: four texture units with NEAREST filtering replay
# exactly.
if (-not (Test-Path $GlCapture)) {
    $failures += "gl shim : capture missing"
} else {
    $result = Run-Bench -Name "gl-shim" -Arguments @(
        "--translation-draw-replay", "--draw-capture-dir", $GlCapture,
        "--draw-replay-external-backend", "--draw-replay-shader-dir", (Join-Path $GlCapture "shaders"),
        "--validation")
    if ($null -eq $result -or -not $result.pixels_match) { $failures += "gl shim : mismatch" }
}

# D3D9 proxy draws (documented 32-pixel tolerance).
foreach ($case in @(@("d3d9-draw1", $D3d9Draw1), @("d3d9-draw2", $D3d9Draw2))) {
    if (-not (Test-Path $case[1])) { $failures += "$($case[0]) : capture missing"; continue }
    $result = Run-Bench -Name $case[0] -Arguments @(
        "--translation-draw-replay", "--draw-capture-dir", $case[1],
        "--draw-replay-external-backend", "--draw-replay-shader-dir", (Join-Path $case[1] "shaders"),
        "--validation", "--draw-replay-edge-tolerance",
        "--draw-replay-interpolation-tolerance")
    if ($null -eq $result -or $result.outcome -ne "game-draw-replayed-tolerated") {
        $failures += "$($case[0]) : not replayed with tolerance"
    }
}

foreach ($line in $known) { Write-Output "known: $line" }
if ($failures.Count -ne 0) {
    foreach ($line in $failures) { Write-Output "FAIL: $line" }
    exit 1
}
Write-Output "regressions: ok"
exit 0
