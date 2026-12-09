# End-to-end verification for T-095 deferred-context draw capture.
#
# Stages the opt-in D3D11/DXGI proxies next to a standalone app, records a
# DrawIndexed on a deferred context, executes an unrelated command list first,
# then executes the recording context's command list. The app itself asserts
# that the decoy list does not complete the capture and that only the
# FinishCommandList result does.
#
# The checks below validate the captured constant buffers, the full blend
# state, the before/after render-target bytes, and the final target bytes.

param(
    [string]$EvidenceDir = "",
    [switch]$KeepRaw
)

$ErrorActionPreference = "Stop"
$repoRoot = Split-Path -Parent $PSScriptRoot
$binDir = Join-Path $repoRoot "build\bin"
$app = Join-Path $binDir "vultra_d3d11_app.exe"
$d3d11Proxy = Join-Path $binDir "vultra_d3d11_proxy.dll"
$dxgiProxy = Join-Path $binDir "vultra_dxgi_proxy.dll"
foreach ($path in @($app, $d3d11Proxy, $dxgiProxy)) {
    if (-not (Test-Path $path)) {
        throw "missing build output: $path (run scripts\build.ps1 -Configuration Release first)"
    }
}

$tempRoot = Join-Path $env:TEMP ("vultra-t095-" + [guid]::NewGuid().ToString("N"))
$captureDir = Join-Path $tempRoot "capture"
$outputDir = Join-Path $tempRoot "out"
New-Item -ItemType Directory -Path $captureDir, $outputDir | Out-Null

$savedEnvironment = @{}
$environment = @{
    VULTRA_DRAW_FULL_DIR = $captureDir
    VULTRA_DRAW_FULL_DEFERRED = "1"
    VULTRA_DRAW_CAPTURE = (Join-Path $tempRoot "draw.log")
}
foreach ($key in $environment.Keys) {
    $savedEnvironment[$key] = [Environment]::GetEnvironmentVariable($key, "Process")
    [Environment]::SetEnvironmentVariable($key, $environment[$key], "Process")
}

function Assert-Equal {
    param([string]$Label, $Actual, $Expected)
    if ($Actual -ne $Expected) {
        throw "$Label expected '$Expected' but was '$Actual'"
    }
    Write-Output "PASS $Label=$Actual"
}

function Assert-ManifestValue {
    param([string]$Text, [string]$Name, [string]$Expected)
    $pattern = "(?:^|\s)" + [regex]::Escape($Name) + "=" + [regex]::Escape($Expected) + "(?:\s|$)"
    if (-not [regex]::IsMatch($Text, $pattern)) {
        throw "manifest is missing $Name=$Expected"
    }
    Write-Output "PASS manifest.$Name=$Expected"
}

function Assert-Bytes {
    param([string]$Label, [byte[]]$Actual, [byte[]]$Expected)
    if ($Actual.Length -ne $Expected.Length) {
        throw "$Label expected $($Expected.Length) bytes but was $($Actual.Length)"
    }
    for ($i = 0; $i -lt $Expected.Length; ++$i) {
        if ($Actual[$i] -ne $Expected[$i]) {
            throw "$Label differs at byte $i (actual $($Actual[$i]), expected $($Expected[$i]))"
        }
    }
    Write-Output "PASS $Label"
}

try {
    Copy-Item $app $tempRoot
    Copy-Item $d3d11Proxy (Join-Path $tempRoot "d3d11.dll")
    Copy-Item $dxgiProxy (Join-Path $tempRoot "dxgi.dll")

    $appArguments = @(
        "--deferred",
        "--deferred-output-dir", $outputDir
    )
    # Keep the short-lived probe window on the secondary display when present.
    try {
        Add-Type -AssemblyName System.Windows.Forms
        $screens = [System.Windows.Forms.Screen]::AllScreens
        if ($screens.Count -gt 1) {
            $bounds = $screens[1].Bounds
            $appArguments += @(
                "--window-x", [string]($bounds.Left + 40),
                "--window-y", [string]($bounds.Top + 40)
            )
        }
    } catch {
        Write-Output "secondary-display-selection=unavailable"
    }

    $stdoutPath = Join-Path $tempRoot "stdout.txt"
    $stderrPath = Join-Path $tempRoot "stderr.txt"
    $process = Start-Process -FilePath (Join-Path $tempRoot "vultra_d3d11_app.exe") `
        -WorkingDirectory $tempRoot -ArgumentList $appArguments `
        -RedirectStandardOutput $stdoutPath -RedirectStandardError $stderrPath `
        -PassThru -Wait
    Assert-Equal "app.exit_code" $process.ExitCode 0

    $probeText = Get-Content (Join-Path $outputDir "deferred_probe.txt") -Raw
    foreach ($key in @("deferred=ok", "decoy_status_absent=1",
                       "capture_status_present=1", "manifest_present=1",
                       "target_written=1", "passed=1")) {
        if ($probeText -notmatch [regex]::Escape($key)) {
            throw "deferred probe report is missing '$key'"
        }
        Write-Output "PASS probe.$key"
    }

    $manifest = Get-Content (Join-Path $captureDir "manifest.txt") -Raw
    Assert-ManifestValue $manifest "type" "DrawIndexed"
    Assert-ManifestValue $manifest "index_count" "3"
    Assert-ManifestValue $manifest "stride" "28"
    Assert-ManifestValue $manifest "vb_bytes" "84"
    Assert-ManifestValue $manifest "ib_bytes" "6"
    Assert-ManifestValue $manifest "blend" "1"
    Assert-ManifestValue $manifest "write_mask" "15"
    Assert-ManifestValue $manifest "src_blend" "14"
    Assert-ManifestValue $manifest "dest_blend" "15"
    Assert-ManifestValue $manifest "blend_op" "1"
    Assert-ManifestValue $manifest "src_blend_alpha" "2"
    Assert-ManifestValue $manifest "dest_blend_alpha" "1"
    Assert-ManifestValue $manifest "blend_op_alpha" "1"
    Assert-ManifestValue $manifest "independent_blend" "0"
    Assert-ManifestValue $manifest "blend1" "1"
    Assert-ManifestValue $manifest "write_mask1" "15"
    Assert-ManifestValue $manifest "sample_mask" "4294967295"
    Assert-ManifestValue $manifest "blend_factor" "0.250,0.500,0.750,1.000"
    Assert-ManifestValue $manifest "depth" "0"
    Assert-ManifestValue $manifest "depth_write" "1"
    Assert-ManifestValue $manifest "depth_func" "2"
    Assert-ManifestValue $manifest "stencil" "0"
    Assert-ManifestValue $manifest "stencil_read" "255"
    Assert-ManifestValue $manifest "stencil_write" "255"
    Assert-ManifestValue $manifest "stencil_ref" "0"
    Assert-ManifestValue $manifest "front_func" "8"
    Assert-ManifestValue $manifest "front_pass" "1"
    Assert-ManifestValue $manifest "front_fail" "1"
    Assert-ManifestValue $manifest "front_zfail" "1"
    Assert-ManifestValue $manifest "back_func" "8"
    Assert-ManifestValue $manifest "fill" "3"
    Assert-ManifestValue $manifest "cull" "1"
    Assert-ManifestValue $manifest "scissor" "0"
    Assert-ManifestValue $manifest "rtv_width" "64"
    Assert-ManifestValue $manifest "rtv_height" "64"
    Assert-ManifestValue $manifest "texture_ok" "1"
    Assert-ManifestValue $manifest "sampler_ok" "1"

    $status = Get-Content (Join-Path $captureDir "deferred_status.txt") -Raw
    foreach ($key in @("finished=1", "executed=1", "blend=1", "src_blend=14",
                       "dest_blend=15", "constant_buffers=2")) {
        if ($status -notmatch [regex]::Escape($key)) {
            throw "deferred_status.txt is missing '$key'"
        }
        Write-Output "PASS status.$key"
    }

    $expectedTint = [byte[]](0x00, 0x00, 0x80, 0x3F,
                             0x00, 0x00, 0x00, 0x00,
                             0x00, 0x00, 0x80, 0x3F,
                             0x00, 0x00, 0x80, 0x3F)
    Assert-Bytes "vs_cb0.bin" `
        ([IO.File]::ReadAllBytes((Join-Path $captureDir "vs_cb0.bin"))) $expectedTint
    Assert-Bytes "ps_cb0.bin" `
        ([IO.File]::ReadAllBytes((Join-Path $captureDir "ps_cb0.bin"))) $expectedTint

    foreach ($file in @("vb.bin", "ib.bin", "texture.bin", "rtv_before.bin",
                        "rtv_after.bin", "constant_buffers.txt")) {
        if (-not (Test-Path (Join-Path $captureDir $file))) {
            throw "capture is missing $file"
        }
        Write-Output "PASS capture.$file"
    }
    Assert-Equal "vb.bin.length" (Get-Item (Join-Path $captureDir "vb.bin")).Length 84
    Assert-Equal "ib.bin.length" (Get-Item (Join-Path $captureDir "ib.bin")).Length 6
    Assert-Equal "rtv_before.bin.length" (Get-Item (Join-Path $captureDir "rtv_before.bin")).Length 16384
    Assert-Equal "rtv_after.bin.length" (Get-Item (Join-Path $captureDir "rtv_after.bin")).Length 16384

    # The triangle covers the centre pixel but not the top-left corner. Blend
    # factor is (0.25, 0.5, 0.75); source is (1, 0, 1) on a black clear.
    $offset = (32 * 64 + 32) * 4
    $before = [IO.File]::ReadAllBytes((Join-Path $captureDir "rtv_before.bin"))
    $after = [IO.File]::ReadAllBytes((Join-Path $captureDir "rtv_after.bin"))
    $target = [IO.File]::ReadAllBytes((Join-Path $outputDir "deferred_target.bin"))
    Assert-Equal "rtv_before.center" "$($before[$offset]),$($before[$offset + 1]),$($before[$offset + 2]),$($before[$offset + 3])" "0,0,0,255"
    Assert-Equal "rtv_after.center" "$($after[$offset]),$($after[$offset + 1]),$($after[$offset + 2]),$($after[$offset + 3])" "64,0,191,255"
    Assert-Equal "target.center" "$($target[$offset]),$($target[$offset + 1]),$($target[$offset + 2]),$($target[$offset + 3])" "64,0,191,255"

    if (-not [string]::IsNullOrWhiteSpace($EvidenceDir)) {
        $evidence = if ([System.IO.Path]::IsPathRooted($EvidenceDir)) {
            $EvidenceDir
        } else {
            Join-Path $repoRoot $EvidenceDir
        }
        if (Test-Path $evidence) { Remove-Item $evidence -Recurse -Force }
        New-Item -ItemType Directory -Path $evidence | Out-Null
        Copy-Item $captureDir (Join-Path $evidence "capture") -Recurse
        Copy-Item $outputDir (Join-Path $evidence "out") -Recurse
        Copy-Item $stdoutPath (Join-Path $evidence "stdout.txt")
        Copy-Item $stderrPath (Join-Path $evidence "stderr.txt")
        Copy-Item (Join-Path $tempRoot "draw.log") (Join-Path $evidence "draw.log")
        $summary = @(
            "result=pass",
            "adapter=$((Get-Content $stdoutPath | Select-String '^adapter=').Line -replace '^adapter=','')",
            "deferred=DrawIndexed",
            "association=decoy-command-list-did-not-complete-capture",
            "blend=src14-dest15-factor-0.250,0.500,0.750,1.000",
            "constant-buffers=vs0,ps0",
            "center-pixel=64,0,191,255"
        )
        Set-Content -Path (Join-Path $evidence "summary.txt") -Value $summary -Encoding ASCII
        Write-Output "evidence=$evidence"
    }

    Write-Output "deferred-capture=pass"
} finally {
    foreach ($key in $savedEnvironment.Keys) {
        [Environment]::SetEnvironmentVariable($key, $savedEnvironment[$key], "Process")
    }
    if (-not $KeepRaw) {
        Remove-Item $tempRoot -Recurse -Force -ErrorAction SilentlyContinue
    } else {
        Write-Output "raw=$tempRoot"
    }
}
