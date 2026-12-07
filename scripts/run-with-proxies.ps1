param(
    [Parameter(Mandatory = $true)][string]$GameDir,
    [Parameter(Mandatory = $true)][string]$Exe,
    [string]$GameArgs = "",
    [int]$Seconds = 12,
    [hashtable]$Environment = @{},
    [string]$ProxyBin = "",
    [switch]$KeepRawCapture
)

$ErrorActionPreference = "Stop"
$repoRoot = Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($ProxyBin)) {
    $ProxyBin = Join-Path $repoRoot "build\bin"
}

$proxyNames = @("vultra_d3d11_proxy.dll", "vultra_dxgi_proxy.dll")
$stagedNames = @("d3d11.dll", "dxgi.dll")
$savedEnvironment = @{}

foreach ($key in $Environment.Keys) {
    $savedEnvironment[$key] = [Environment]::GetEnvironmentVariable($key, "Process")
    [Environment]::SetEnvironmentVariable($key, [string]$Environment[$key], "Process")
}

try {
    foreach ($name in $stagedNames) {
        $target = Join-Path $GameDir $name
        if (Test-Path $target) {
            throw "refusing to overwrite existing $target"
        }
    }
    Copy-Item (Join-Path $ProxyBin $proxyNames[0]) (Join-Path $GameDir "d3d11.dll") -Force
    Copy-Item (Join-Path $ProxyBin $proxyNames[1]) (Join-Path $GameDir "dxgi.dll") -Force

    $startParameters = @{
        FilePath = (Join-Path $GameDir $Exe)
        WorkingDirectory = $GameDir
        PassThru = $true
    }
    if (-not [string]::IsNullOrWhiteSpace($GameArgs)) {
        $startParameters.ArgumentList = $GameArgs
    }
    $process = Start-Process @startParameters
    Start-Sleep -Seconds $Seconds
    if (-not $process.HasExited) {
        & taskkill.exe /PID $process.Id /T /F 2>&1 | Out-Null
    }
    Wait-Process -Id $process.Id -Timeout 15 -ErrorAction SilentlyContinue
} finally {
    for ($attempt = 0; $attempt -lt 20; ++$attempt) {
        $remaining = $false
        foreach ($name in $stagedNames) {
            $target = Join-Path $GameDir $name
            if (Test-Path $target) {
                try {
                    Remove-Item $target -Force -ErrorAction Stop
                } catch {
                    $remaining = $true
                }
            }
        }
        if (-not $remaining) { break }
        Start-Sleep -Milliseconds 500
    }
    foreach ($key in $savedEnvironment.Keys) {
        [Environment]::SetEnvironmentVariable($key, $savedEnvironment[$key], "Process")
    }
}

$verifyScript = Join-Path $PSScriptRoot "verify-cleanup.ps1"
$verifyArguments = @(
    "-ExecutionPolicy", "Bypass", "-File", $verifyScript,
    "-GameDirs", $GameDir, "-ProxyBin", $ProxyBin
)
if ($KeepRawCapture) {
    $verifyArguments += "-SkipTempBgra"
} elseif (-not [string]::IsNullOrWhiteSpace($env:VULTRA_PROXY_CAPTURE_RAW)) {
    $verifyArguments += @("-ExpectedRawPaths", $env:VULTRA_PROXY_CAPTURE_RAW)
}
$check = & powershell @verifyArguments
$check | Write-Output
if ($LASTEXITCODE -ne 0) { exit 1 }
exit 0
