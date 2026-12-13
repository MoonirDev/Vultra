param(
    [string]$Bench = ".\build\bin\vultra_bench.exe",
    [string]$Tests = ".\build\bin\vultra_tests.exe",
    [string]$Racket = "$env:TEMP\vultra-racket",
    [string]$Chain = "$env:TEMP\vultra-20mtd-2593b",
    [string]$D3d9Draw1 = "$env:TEMP\vultra-d3d9-index-1",
    [string]$D3d9Draw2 = "$env:TEMP\vultra-d3d9-draw2",
    [string]$GlCapture = "$env:TEMP\vultra-gl-x86-4units",
    [string]$GlApp = ".\build\bin\vultra_opengl_app.exe",
    [string]$OpenGlShim = ".\build\bin\vultra_opengl32_proxy.dll",
    [string]$GlCapture86 = "$env:TEMP\vultra-gl-x86-regression",
    [string]$GlApp86 = ".\build32\bin\Release\vultra_opengl_app.exe",
    [string]$OpenGlShim86 = ".\build32\bin\Release\vultra_opengl32_proxy.dll",
    [int]$SecondGpu = 1,
    [string]$SdkChain = ".\build\bin\vultra_sdk_chain.exe"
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

# OpenGL shim capture: regenerate it (shim staged beside the GL app, four
# texture units with NEAREST filtering) and replay it exactly.
if (-not (Test-Path $GlApp) -or -not (Test-Path $OpenGlShim)) {
    $failures += "gl shim : app or shim missing"
} else {
    $glDir = Split-Path -Parent (Resolve-Path $GlApp)
    $stagedShim = Join-Path $glDir "opengl32.dll"
    $stagedReal = Join-Path $glDir "opengl32_real.dll"
    try {
        Copy-Item $OpenGlShim $stagedShim -Force
        Copy-Item (Join-Path $env:WINDIR "system32\opengl32.dll") $stagedReal -Force
        if (Test-Path $GlCapture) { Remove-Item $GlCapture -Recurse -Force }
        $env:VULTRA_GL_CAPTURE_DIR = $GlCapture
        $env:VULTRA_GL_APP_CAPTURE = "0"
        $env:VULTRA_GL_NEAREST = "1"
        & $GlApp 2>&1 | Out-Null
    } finally {
        Remove-Item $stagedShim, $stagedReal -Force -ErrorAction SilentlyContinue
        Remove-Item Env:VULTRA_GL_CAPTURE_DIR, Env:VULTRA_GL_APP_CAPTURE, Env:VULTRA_GL_NEAREST -ErrorAction SilentlyContinue
    }
    if (-not (Test-Path (Join-Path $GlCapture "manifest.txt"))) {
        $failures += "gl shim : capture was not produced"
    } else {
        $result = Run-Bench -Name "gl-shim" -Arguments @(
            "--translation-draw-replay", "--draw-capture-dir", $GlCapture,
            "--draw-replay-external-backend", "--draw-replay-shader-dir", (Join-Path $GlCapture "shaders"),
            "--validation")
        if ($null -eq $result -or -not $result.pixels_match -or
            -not $result.depth_match -or -not $result.stencil_compare_ran -or
            $result.mrt_slot_count -ne 2 -or -not $result.mrt_match0 -or
            -not $result.mrt_match1) {
            $failures += "gl shim : mismatch"
        }
    }
}

# Live chained replay through the in-process renderer: five draws on one GPU
# must validate (draw 2598 is the start of the captured range).
if (Test-Path (Join-Path $Chain "draw_2597")) {
    $result = Run-Bench -Name "live-chain" -Arguments @(
        "--translation-live-shared", "--draw-capture-dir", (Join-Path $Chain "draw_2597"),
        "--draw-replay-external-backend", "--draw-replay-shader-dir", (Join-Path $Chain "shaders"),
        "--translation-live-shared-flag",
        "--live-shared-chain-dir", (Join-Path $Chain "draw_2598"),
        "--live-shared-chain-dir2", (Join-Path $Chain "draw_2599"),
        "--live-shared-chain-dir3", (Join-Path $Chain "draw_2600"),
        "--live-shared-chain-dir4", (Join-Path $Chain "draw_2601"),
        "--live-shared-chain-dir5", (Join-Path $Chain "draw_2602"),
        "--validation", "--gpus", "0")
    if ($null -eq $result -or $result.outcome -ne "validated") {
        $failures += "live chain : not validated"
    }
} else {
    $known += "live chain : draws 2597-2602 not captured - skipped"
}

# Cross-GPU chain: five draws with the cross-device hops included must
# validate on both devices.
if ((Test-Path (Join-Path $Chain "draw_2597")) -and $SecondGpu -ge 0) {
    $result = Run-Bench -Name "cross-chain" -Arguments @(
        "--translation-live-shared", "--draw-capture-dir", (Join-Path $Chain "draw_2597"),
        "--draw-replay-external-backend", "--draw-replay-shader-dir", (Join-Path $Chain "shaders"),
        "--translation-live-shared-flag",
        "--live-shared-chain-dir", (Join-Path $Chain "draw_2598"),
        "--live-shared-chain-dir2", (Join-Path $Chain "draw_2599"),
        "--live-shared-chain-dir3", (Join-Path $Chain "draw_2600"),
        "--live-shared-chain-dir4", (Join-Path $Chain "draw_2601"),
        "--live-shared-chain-dir5", (Join-Path $Chain "draw_2602"),
        "--live-shared-second-gpu", "$SecondGpu",
        "--validation", "--gpus", "0")
    if ($null -eq $result -or $result.outcome -ne "validated" -or
        -not $result.cross_match) {
        $failures += "cross chain : not validated"
    }
} else {
    $known += "cross chain : draws not captured or second GPU disabled - skipped"
}

# SDK chain example: five draws with the cross-GPU hops through the C ABI.
if ((Test-Path $SdkChain) -and (Test-Path (Join-Path $Chain "draw_2598"))) {
    & $SdkChain (Join-Path $Chain "draw_2598") (Join-Path $Chain "draw_2599") `
        (Join-Path $Chain "shaders") 0 1 (Join-Path $Chain "draw_2600") `
        (Join-Path $Chain "draw_2601") (Join-Path $Chain "draw_2602") 2>&1 | Out-Null
    if ($LASTEXITCODE -ne 0) { $failures += "sdk chain : not validated" }
} else {
    $known += "sdk chain : example or captures not available - skipped"
}

# 32-bit GL shim capture: the same shim built for x86, exact replay expected.
if (-not (Test-Path $GlApp86) -or -not (Test-Path $OpenGlShim86)) {
    $known += "gl shim x86 : 32-bit build not available - skipped"
} else {
    $glDir86 = Split-Path -Parent (Resolve-Path $GlApp86)
    $stagedShim86 = Join-Path $glDir86 "opengl32.dll"
    $stagedReal86 = Join-Path $glDir86 "opengl32_real.dll"
    try {
        Copy-Item $OpenGlShim86 $stagedShim86 -Force
        Copy-Item (Join-Path $env:WINDIR "SysWOW64\opengl32.dll") $stagedReal86 -Force
        if (Test-Path $GlCapture86) { Remove-Item $GlCapture86 -Recurse -Force }
        $env:VULTRA_GL_CAPTURE_DIR = $GlCapture86
        $env:VULTRA_GL_APP_CAPTURE = "0"
        $env:VULTRA_GL_NEAREST = "1"
        & $GlApp86 2>&1 | Out-Null
    } finally {
        Remove-Item $stagedShim86, $stagedReal86 -Force -ErrorAction SilentlyContinue
        Remove-Item Env:VULTRA_GL_CAPTURE_DIR, Env:VULTRA_GL_APP_CAPTURE, Env:VULTRA_GL_NEAREST -ErrorAction SilentlyContinue
    }
    if (-not (Test-Path (Join-Path $GlCapture86 "manifest.txt"))) {
        $failures += "gl shim x86 : capture was not produced"
    } else {
        $result = Run-Bench -Name "gl-shim-x86" -Arguments @(
            "--translation-draw-replay", "--draw-capture-dir", $GlCapture86,
            "--draw-replay-external-backend", "--draw-replay-shader-dir", (Join-Path $GlCapture86 "shaders"),
            "--validation")
        if ($null -eq $result -or -not $result.pixels_match -or
            -not $result.depth_match -or -not $result.stencil_compare_ran -or
            $result.mrt_slot_count -ne 2 -or -not $result.mrt_match0 -or
            -not $result.mrt_match1) {
            $failures += "gl shim x86 : mismatch"
        }
    }
}

# sRGB target with FRAMEBUFFER_SRGB enabled (rtv_format 29) must replay exactly.
$GlCaptureSrgb = "$env:TEMP\vultra-gl-regression-srgb"
if (Test-Path $GlApp) {
    $glDir3 = Split-Path -Parent (Resolve-Path $GlApp)
    $stagedShim3 = Join-Path $glDir3 "opengl32.dll"
    $stagedReal3 = Join-Path $glDir3 "opengl32_real.dll"
    try {
        Copy-Item $OpenGlShim $stagedShim3 -Force
        Copy-Item (Join-Path $env:WINDIR "system32\opengl32.dll") $stagedReal3 -Force
        if (Test-Path $GlCaptureSrgb) { Remove-Item $GlCaptureSrgb -Recurse -Force }
        $env:VULTRA_GL_CAPTURE_DIR = $GlCaptureSrgb
        $env:VULTRA_GL_APP_CAPTURE = "0"
        $env:VULTRA_GL_NEAREST = "1"
        $env:VULTRA_GL_SRGB = "1"
        $env:VULTRA_GL_FRAMEBUFFER_SRGB = "1"
        & $GlApp 2>&1 | Out-Null
    } finally {
        Remove-Item $stagedShim3, $stagedReal3 -Force -ErrorAction SilentlyContinue
        Remove-Item Env:VULTRA_GL_CAPTURE_DIR, Env:VULTRA_GL_APP_CAPTURE,
            Env:VULTRA_GL_NEAREST, Env:VULTRA_GL_SRGB,
            Env:VULTRA_GL_FRAMEBUFFER_SRGB -ErrorAction SilentlyContinue
    }
    if (-not (Test-Path (Join-Path $GlCaptureSrgb "manifest.txt"))) {
        $failures += "gl srgb : capture was not produced"
    } else {
        $result = Run-Bench -Name "gl-srgb" -Arguments @(
            "--translation-draw-replay", "--draw-capture-dir", $GlCaptureSrgb,
            "--draw-replay-external-backend", "--draw-replay-shader-dir", (Join-Path $GlCaptureSrgb "shaders"),
            "--validation")
        if ($null -eq $result -or -not $result.pixels_match -or
            -not $result.depth_match -or $result.mrt_slot_count -ne 2 -or
            -not $result.mrt_match1) {
            $failures += "gl srgb : mismatch"
        }
    }
}

# The GL app's second draw (base-vertex path) is a known colour mismatch:
# track it without failing, and warn when it changes.
$GlCaptureSecond = "$env:TEMP\vultra-gl-regression-second"
if (Test-Path $GlApp) {
    $glDir2 = Split-Path -Parent (Resolve-Path $GlApp)
    $stagedShim2 = Join-Path $glDir2 "opengl32.dll"
    $stagedReal2 = Join-Path $glDir2 "opengl32_real.dll"
    try {
        Copy-Item $OpenGlShim $stagedShim2 -Force
        Copy-Item (Join-Path $env:WINDIR "system32\opengl32.dll") $stagedReal2 -Force
        if (Test-Path $GlCaptureSecond) { Remove-Item $GlCaptureSecond -Recurse -Force }
        $env:VULTRA_GL_CAPTURE_DIR = $GlCaptureSecond
        $env:VULTRA_GL_APP_CAPTURE = "0"
        $env:VULTRA_GL_NEAREST = "1"
        $env:VULTRA_GL_CAPTURE_INDEX = "2"
        & $GlApp 2>&1 | Out-Null
    } finally {
        Remove-Item $stagedShim2, $stagedReal2 -Force -ErrorAction SilentlyContinue
        Remove-Item Env:VULTRA_GL_CAPTURE_DIR, Env:VULTRA_GL_APP_CAPTURE,
            Env:VULTRA_GL_NEAREST, Env:VULTRA_GL_CAPTURE_INDEX -ErrorAction SilentlyContinue
    }
    if (-not (Test-Path (Join-Path $GlCaptureSecond "manifest.txt"))) {
        $failures += "gl second draw : capture was not produced"
    } else {
        $result = Run-Bench -Name "gl-second" -Arguments @(
            "--translation-draw-replay", "--draw-capture-dir", $GlCaptureSecond,
            "--draw-replay-external-backend", "--draw-replay-shader-dir", (Join-Path $GlCaptureSecond "shaders"),
            "--validation")
        if ($null -eq $result) {
            $failures += "gl second draw : no report"
        } elseif ($result.pixels_match) {
            $known += "gl second draw now matches - update the expectation"
        } else {
            $known += "gl second draw : known colour mismatch"
        }
    }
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
