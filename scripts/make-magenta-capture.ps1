param(
    [Parameter(Mandatory = $true)][string]$SourceDir,
    [Parameter(Mandatory = $true)][string]$DestinationDir
)

$ErrorActionPreference = "Stop"

if (-not (Test-Path (Join-Path $SourceDir "texture.bin"))) {
    throw "source capture has no texture.bin: $SourceDir"
}
if (Test-Path $DestinationDir) {
    throw "destination already exists; refusing to overwrite: $DestinationDir"
}

Copy-Item $SourceDir $DestinationDir -Recurse
$texture = Join-Path $DestinationDir "texture.bin"
$bytes = [System.IO.File]::ReadAllBytes($texture)
if ($bytes.Length -eq 0 -or ($bytes.Length % 4) -ne 0) {
    throw "texture.bin is not a non-empty RGBA byte array: $texture"
}

# The live capture uses a 4x4 RGBA8 texture. Preserve its dimensions; replace
# every texel with opaque magenta so the translated shader must change the
# rendered output.
for ($i = 0; $i -lt $bytes.Length; $i += 4) {
    $bytes[$i + 0] = 255
    $bytes[$i + 1] = 0
    $bytes[$i + 2] = 255
    $bytes[$i + 3] = 255
}
[System.IO.File]::WriteAllBytes($texture, $bytes)

$hash = (Get-FileHash $texture -Algorithm SHA256).Hash
Write-Output "magenta-capture=$DestinationDir"
Write-Output "texture-bytes=$($bytes.Length)"
Write-Output "texture-sha256=$hash"
