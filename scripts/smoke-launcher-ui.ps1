# Automated T-024 launcher UI smoke test.
#
# Runs the real Vultra window against an isolated VULTRA_DATA_DIR containing two
# known benchmark reports. Vultra's --ui-smoke mode clicks the actual Benchmark
# navigation and report-history hit regions, verifies that selecting the older
# report updates the Last report state, selected row and status bar, writes a
# JSON result and closes the window.

param(
    [string]$Launcher = "",
    [string]$EvidenceDir = "",
    [switch]$KeepRaw
)

$ErrorActionPreference = "Stop"
$repoRoot = Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($Launcher)) {
    $Launcher = Join-Path $repoRoot "build\bin\Vultra.exe"
}
if (-not (Test-Path $Launcher)) {
    throw "missing launcher: $Launcher (run scripts\build.ps1 -Configuration Release first)"
}
if (-not [Environment]::UserInteractive -or $env:SESSIONNAME -eq "Services") {
    Write-Output "ui-smoke=skipped (non-interactive session)"
    exit 0
}

$newestFixture = Join-Path $repoRoot "docs\benchmarks\2026-12-09-t035-4k-three-gpu.json"
$olderFixture = Join-Path $repoRoot "docs\benchmarks\2026-12-09-t027-compute-queue-quick.json"
foreach ($fixture in @($newestFixture, $olderFixture)) {
    if (-not (Test-Path $fixture)) { throw "missing smoke fixture: $fixture" }
}

$tempRoot = Join-Path $env:TEMP ("vultra-ui-smoke-" + [guid]::NewGuid().ToString("N"))
$dataRoot = Join-Path $tempRoot "data"
$benchmarkDir = Join-Path $dataRoot "benchmarks"
$reportPath = Join-Path $tempRoot "ui-smoke.json"
New-Item -ItemType Directory -Path $benchmarkDir | Out-Null

$newestName = "benchmark-20260101-000002.json"
$olderName = "benchmark-20260101-000000.json"
$newestPath = Join-Path $benchmarkDir $newestName
$olderPath = Join-Path $benchmarkDir $olderName
Copy-Item $newestFixture $newestPath
Copy-Item $olderFixture $olderPath
(Get-Item $newestPath).LastWriteTime = Get-Date
(Get-Item $olderPath).LastWriteTime = (Get-Date).AddHours(-1)

$savedDataDir = [Environment]::GetEnvironmentVariable("VULTRA_DATA_DIR", "Process")
[Environment]::SetEnvironmentVariable("VULTRA_DATA_DIR", $dataRoot, "Process")
$process = $null
try {
    $arguments = "--ui-smoke `"$reportPath`" --ui-smoke-select 1"
    $startInfo = New-Object System.Diagnostics.ProcessStartInfo
    $startInfo.FileName = $Launcher
    $startInfo.Arguments = $arguments
    $startInfo.UseShellExecute = $false
    $process = [System.Diagnostics.Process]::Start($startInfo)
    if (-not $process.WaitForExit(30000)) {
        $process.Kill()
        throw "launcher UI smoke test timed out"
    }
    if (-not (Test-Path $reportPath)) {
        throw "launcher did not write the UI smoke report (exit code $($process.ExitCode))"
    }

    $report = Get-Content $reportPath -Raw | ConvertFrom-Json
    if ($process.ExitCode -ne 0) {
        throw "launcher UI smoke test exited with code $($process.ExitCode): $($report.error)"
    }
    if (-not $report.passed) {
        throw "launcher UI smoke verification failed: $($report.error)"
    }
    $checks = [ordered]@{
        passed = $true
        error = ""
        window_created = $true
        window_visible = $true
        status_is_error = $false
        last_report_available = $true
        history_count = 2
        selected_index = 1
        selected_count = 1
        page = "benchmark"
        initial_latest_path = $newestPath
        expected_path = $olderPath
        selected_path = $olderPath
        last_benchmark_path = $olderPath
    }
    foreach ($key in $checks.Keys) {
        $expected = $checks[$key]
        $actual = $report.$key
        if ($key -eq "initial_latest_path" -or $key -eq "expected_path" -or
            $key -eq "selected_path" -or $key -eq "last_benchmark_path") {
            if (-not ([string]$actual).EndsWith([string]$expected)) {
                throw "$key expected to end with '$expected' but was '$actual'"
            }
        } elseif ($actual -ne $expected) {
            throw "$key expected '$expected' but was '$actual'"
        }
        Write-Output "PASS $key=$actual"
    }
    if ([string]::IsNullOrWhiteSpace([string]$report.last_report_timestamp)) {
        throw "Last report timestamp was empty"
    }
    Write-Output "PASS last_report_timestamp=$($report.last_report_timestamp)"
    if (([string]$report.status_message).IndexOf($olderName, [StringComparison]::OrdinalIgnoreCase) -lt 0) {
        throw "status message did not mention ${olderName}: '$($report.status_message)'"
    }
    Write-Output "PASS status_message=$($report.status_message)"
    Write-Output "PASS selected-file=$olderName"

    if (-not [string]::IsNullOrWhiteSpace($EvidenceDir)) {
        $evidence = if ([System.IO.Path]::IsPathRooted($EvidenceDir)) {
            $EvidenceDir
        } else {
            Join-Path $repoRoot $EvidenceDir
        }
        if (Test-Path $evidence) { Remove-Item $evidence -Recurse -Force }
        New-Item -ItemType Directory -Path $evidence | Out-Null
        Copy-Item $reportPath (Join-Path $evidence "ui-smoke.json")
        $summary = @(
            "result=pass",
            "window_created=True",
            "history_count=2",
            "selected_index=$($report.selected_index)",
            "selected=$olderName",
            "initial_latest=$newestName",
            "last_report_timestamp=$($report.last_report_timestamp)",
            "status=$($report.status_message)",
            "evidence=automated Vultra --ui-smoke real-window run"
        )
        Set-Content -Path (Join-Path $evidence "summary.txt") -Value $summary -Encoding ASCII
        Write-Output "evidence=$evidence"
    }
    Write-Output "ui-smoke=pass"
} finally {
    [Environment]::SetEnvironmentVariable("VULTRA_DATA_DIR", $savedDataDir, "Process")
    if (-not $KeepRaw) {
        Remove-Item $tempRoot -Recurse -Force -ErrorAction SilentlyContinue
    } else {
        Write-Output "raw=$tempRoot"
    }
}
