# End-to-end smoke test for the process-isolated addon host.
#
# The example addon DLL is loaded only by vultra_addon_host.exe. The script
# verifies a granted run, a refusal before LoadLibrary when the permission is
# not granted, a bad-ABI rejection and an entry-point traversal rejection.

param(
    [Parameter(Mandatory = $true)][string]$HostExe,
    [Parameter(Mandatory = $true)][string]$ExampleAddon,
    [Parameter(Mandatory = $true)][string]$BadAbiAddon,
    [Parameter(Mandatory = $true)][string]$ExampleManifest,
    [string]$EvidenceDir = ""
)

$ErrorActionPreference = "Stop"
foreach ($path in @($HostExe, $ExampleAddon, $BadAbiAddon, $ExampleManifest)) {
    if (-not (Test-Path $path)) {
        throw "missing addon host test input: $path"
    }
}

$tempRoot = Join-Path $env:TEMP ("vultra-addon-host-" + [guid]::NewGuid().ToString("N"))
$exampleDir = Join-Path $tempRoot "example"
$badDir = Join-Path $tempRoot "badabi"
$traversalDir = Join-Path $tempRoot "traversal"
New-Item -ItemType Directory -Path $exampleDir, $badDir, $traversalDir | Out-Null

Copy-Item $ExampleManifest (Join-Path $exampleDir "addon.json")
Copy-Item $ExampleAddon (Join-Path $exampleDir (Split-Path $ExampleAddon -Leaf))
Copy-Item $BadAbiAddon (Join-Path $badDir (Split-Path $BadAbiAddon -Leaf))

$badManifest = @{
    schema_version = 1
    sdk_api_version = 1
    id = "com.example.badabi"
    name = "Bad ABI"
    version = "1.0.0"
    kind = "performance-monitor"
    entry_point = (Split-Path $BadAbiAddon -Leaf)
} | ConvertTo-Json
Set-Content -Path (Join-Path $badDir "addon.json") -Value $badManifest -Encoding ASCII

$traversalManifest = Get-Content $ExampleManifest -Raw | ConvertFrom-Json
$traversalManifest.entry_point = "..\outside.dll"
$traversalManifest | ConvertTo-Json -Depth 8 |
    Set-Content -Path (Join-Path $traversalDir "addon.json") -Encoding ASCII

function Invoke-AddonHost {
    param([string[]]$Arguments)
    $quoted = ($Arguments | ForEach-Object { '"' + ($_ -replace '"', '\"') + '"' }) -join ' '
    $startInfo = New-Object System.Diagnostics.ProcessStartInfo
    $startInfo.FileName = $HostExe
    $startInfo.Arguments = $quoted
    $startInfo.UseShellExecute = $false
    $startInfo.RedirectStandardOutput = $true
    $startInfo.RedirectStandardError = $true
    $process = [System.Diagnostics.Process]::Start($startInfo)
    $stdout = $process.StandardOutput.ReadToEnd()
    $stderr = $process.StandardError.ReadToEnd()
    if (-not $process.WaitForExit(15000)) {
        $process.Kill()
        throw "addon host timed out: $($Arguments -join ' ')"
    }
    [pscustomobject]@{
        ExitCode = $process.ExitCode
        Stdout = $stdout
        Stderr = $stderr
        Json = ($stdout | ConvertFrom-Json)
    }
}

function Assert-Equal {
    param([string]$Label, $Actual, $Expected)
    if ($Actual -ne $Expected) {
        throw "$Label expected '$Expected' but was '$Actual'"
    }
    Write-Output "PASS $Label=$Actual"
}

function Assert-True {
    param([string]$Label, $Value)
    if (-not $Value) { throw "$Label was not true" }
    Write-Output "PASS $Label"
}

$evidence = @{}
try {
    $exampleManifestPath = Join-Path $exampleDir "addon.json"
    $granted = Invoke-AddonHost @(
        "--manifest", $exampleManifestPath,
        "--grant", "telemetry.read",
        "--request", "{}"
    )
    Assert-Equal "granted.exit" $granted.ExitCode 0
    Assert-True "granted.passed" $granted.Json.passed
    Assert-True "granted.process_isolation" $granted.Json.process_isolation
    Assert-Equal "granted.abi_version" $granted.Json.abi_version 1
    Assert-Equal "granted.addon_id" $granted.Json.addon_id "com.example.telemetry"
    Assert-True "granted.addon_loaded" $granted.Json.addon_loaded
    Assert-True "granted.initialized" $granted.Json.initialized
    Assert-True "granted.loaded" $granted.Json.loaded
    Assert-True "granted.telemetry_granted" $granted.Json.response.telemetry_granted
    Assert-True "granted.process_not_granted" (-not $granted.Json.response.process_granted)
    Assert-Equal "granted.telemetry_source" $granted.Json.response.telemetry.source "vultra_addon_host"
    if ([int]$granted.Json.host_pid -eq $PID) {
        throw "addon host did not run in a separate process"
    }
    Write-Output "PASS granted.separate_process=$($granted.Json.host_pid)"
    $evidence["host-telemetry.json"] = $granted.Stdout

    $denied = Invoke-AddonHost @(
        "--manifest", $exampleManifestPath,
        "--request", "{}"
    )
    Assert-Equal "denied.exit" $denied.ExitCode 0
    Assert-True "denied.not_passed" (-not $denied.Json.passed)
    Assert-True "denied.not_loaded" (-not $denied.Json.loaded)
    Assert-True "denied.not_addon_loaded" (-not $denied.Json.addon_loaded)
    if (([string]$denied.Json.error).IndexOf("permission not granted: telemetry.read") -lt 0) {
        throw "denied run did not report the missing permission: $($denied.Json.error)"
    }
    Write-Output "PASS denied.error=$($denied.Json.error)"
    $evidence["host-denied.json"] = $denied.Stdout

    $bad = Invoke-AddonHost @(
        "--manifest", (Join-Path $badDir "addon.json"),
        "--request", "{}"
    )
    Assert-Equal "badabi.exit" $bad.ExitCode 0
    Assert-True "badabi.not_passed" (-not $bad.Json.passed)
    Assert-True "badabi.addon_loaded" $bad.Json.addon_loaded
    Assert-True "badabi.not_loaded" (-not $bad.Json.loaded)
    if (([string]$bad.Json.error).IndexOf("abi-version-mismatch") -lt 0) {
        throw "bad ABI was not rejected: $($bad.Json.error)"
    }
    Write-Output "PASS badabi.error=$($bad.Json.error)"
    $evidence["host-bad-abi.json"] = $bad.Stdout

    $traversal = Invoke-AddonHost @(
        "--manifest", (Join-Path $traversalDir "addon.json"),
        "--request", "{}"
    )
    Assert-Equal "traversal.exit" $traversal.ExitCode 0
    Assert-True "traversal.not_loaded" (-not $traversal.Json.loaded)
    Assert-True "traversal.not_addon_loaded" (-not $traversal.Json.addon_loaded)
    if (([string]$traversal.Json.error).IndexOf("entry_point") -lt 0) {
        throw "traversal entry point was not rejected: $($traversal.Json.error)"
    }
    Write-Output "PASS traversal.error=$($traversal.Json.error)"
    $evidence["host-traversal.json"] = $traversal.Stdout

    if (-not [string]::IsNullOrWhiteSpace($EvidenceDir)) {
        $target = if ([System.IO.Path]::IsPathRooted($EvidenceDir)) {
            $EvidenceDir
        } else {
            Join-Path (Split-Path -Parent $PSScriptRoot) $EvidenceDir
        }
        if (Test-Path $target) { Remove-Item $target -Recurse -Force }
        New-Item -ItemType Directory -Path $target | Out-Null
        foreach ($name in $evidence.Keys) {
            Set-Content -Path (Join-Path $target $name) -Value $evidence[$name] -Encoding ASCII
        }
        Set-Content -Path (Join-Path $target "summary.txt") -Value @(
            "result=pass",
            "granted=permission granted, isolated host loaded/runs example DLL",
            "denied=refused before LoadLibrary",
            "badabi=loaded then ABI 2 rejected",
            "traversal=rejected before LoadLibrary"
        ) -Encoding ASCII
        Write-Output "evidence=$target"
    }
    Write-Output "addon-host=pass"
} finally {
    Remove-Item $tempRoot -Recurse -Force -ErrorAction SilentlyContinue
}
