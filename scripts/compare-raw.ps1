param(
    [Parameter(Mandatory = $true)][string]$Reference,
    [Parameter(Mandatory = $true)][string]$Candidate
)

$ErrorActionPreference = "Stop"
if (-not (Test-Path $Reference)) { throw "missing reference: $Reference" }
if (-not (Test-Path $Candidate)) { throw "missing candidate: $Candidate" }

$a = [System.IO.File]::ReadAllBytes((Resolve-Path $Reference))
$b = [System.IO.File]::ReadAllBytes((Resolve-Path $Candidate))
if ($a.Length -ne $b.Length) {
    throw "size mismatch: $($a.Length) vs $($b.Length)"
}

$differences = 0
$maxDelta = 0
for ($i = 0; $i -lt $a.Length; ++$i) {
    $delta = [Math]::Abs([int]$a[$i] - [int]$b[$i])
    if ($delta -ne 0) { ++$differences }
    if ($delta -gt $maxDelta) { $maxDelta = $delta }
}

Write-Output "reference_sha256=$((Get-FileHash $Reference -Algorithm SHA256).Hash)"
Write-Output "candidate_sha256=$((Get-FileHash $Candidate -Algorithm SHA256).Hash)"
Write-Output "bytes=$($a.Length)"
Write-Output "byte_differences=$differences"
Write-Output "max_channel_delta=$maxDelta"
if ($differences -eq 0) {
    Write-Output "exact_match=true"
} else {
    Write-Output "exact_match=false"
}
