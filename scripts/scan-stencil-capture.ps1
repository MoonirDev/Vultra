param(
    [Parameter(Mandatory = $true)]
    [string]$CaptureDir,
    [string]$JsonOut = ""
)

$ErrorActionPreference = "Stop"

function Fail([string]$Message, [int]$Code = 2) {
    [Console]::Error.WriteLine($Message)
    exit $Code
}

$manifestPath = Join-Path $CaptureDir "manifest.txt"
$beforePath = Join-Path $CaptureDir "depth_before.bin"
$afterPath = Join-Path $CaptureDir "depth_after.bin"
foreach ($path in @($manifestPath, $beforePath, $afterPath)) {
    if (-not (Test-Path $path)) {
        Fail "missing $path"
    }
}

$manifest = Get-Content $manifestPath -Raw
$tokens = @{}
foreach ($match in [regex]::Matches($manifest, '([A-Za-z0-9_]+)=([^\s]+)')) {
    $tokens[$match.Groups[1].Value] = $match.Groups[2].Value
}

function Get-U32([string]$Key, [uint32]$Default = 0) {
    if (-not $tokens.ContainsKey($Key)) { return $Default }
    $value = 0
    if (-not [uint32]::TryParse($tokens[$Key], [ref]$value)) {
        Fail "invalid $Key in manifest.txt"
    }
    return $value
}

$format = Get-U32 "depth_format"
$width = Get-U32 "depth_width"
$height = Get-U32 "depth_height"
if ($width -eq 0 -or $height -eq 0) {
    Fail "manifest.txt has no depth extent"
}

# D3D11 depth/stencil layouts: D32_FLOAT_S8X24 (8 bytes, stencil +4)
# and D24_UNORM_S8_UINT (4 bytes, stencil +3).
switch ($format) {
    20 { $bytesPerPixel = 8; $stencilOffset = 4 }
    45 { $bytesPerPixel = 4; $stencilOffset = 3 }
    default { Fail "unsupported depth_format=$format (expected 20 or 45)" }
}

$expected = [int64]$width * [int64]$height * $bytesPerPixel
$beforeLength = (Get-Item $beforePath).Length
$afterLength = (Get-Item $afterPath).Length
if ($beforeLength -ne $expected -or $afterLength -ne $expected) {
    Fail ("depth planes have the wrong size: before=$beforeLength after=$afterLength expected=$expected")
}

Add-Type -TypeDefinition @"
using System;
using System.IO;
public static class VultraStencilScan {
    public static long[] Analyze(string beforePath, string afterPath, int bytesPerPixel, int stencilOffset) {
        byte[] b = File.ReadAllBytes(beforePath);
        byte[] a = File.ReadAllBytes(afterPath);
        if (b.Length != a.Length) throw new Exception("depth plane size mismatch");
        long changed = 0;
        int maxDelta = 0;
        long beforeNonzero = 0;
        long afterNonzero = 0;
        long[] histB = new long[256];
        long[] histA = new long[256];
        for (int i = stencilOffset; i < b.Length; i += bytesPerPixel) {
            byte x = b[i];
            byte y = a[i];
            histB[x]++;
            histA[y]++;
            if (x != 0) beforeNonzero++;
            if (y != 0) afterNonzero++;
            if (x != y) {
                changed++;
                int delta = Math.Abs((int)x - (int)y);
                if (delta > maxDelta) maxDelta = delta;
            }
        }
        int distinctB = 0;
        int distinctA = 0;
        for (int i = 0; i < 256; i++) {
            if (histB[i] != 0) distinctB++;
            if (histA[i] != 0) distinctA++;
        }
        return new long[] { changed, maxDelta, beforeNonzero, afterNonzero, distinctB, distinctA };
    }
}
"@ -ErrorAction Stop

$result = [VultraStencilScan]::Analyze($beforePath, $afterPath, $bytesPerPixel, $stencilOffset)
$changed = [int64]$result[0]
$report = [ordered]@{
    tool = "vultra_stencil_capture_scan"
    capture = (Split-Path -Leaf (Resolve-Path $CaptureDir))
    draw_index = Get-U32 "draw_index"
    type = $(if ($tokens.ContainsKey("type")) { $tokens["type"] } else { "" })
    depth_format = $format
    width = $width
    height = $height
    stencil_enabled = (Get-U32 "stencil" -ne 0)
    stencil_read = Get-U32 "stencil_read"
    stencil_write = Get-U32 "stencil_write"
    stencil_ref = Get-U32 "stencil_ref"
    stencil_changed_bytes = $changed
    max_delta = [int32]$result[1]
    before_nonzero = [int64]$result[2]
    after_nonzero = [int64]$result[3]
    distinct_before = [int32]$result[4]
    distinct_after = [int32]$result[5]
    stencil_changed = ($changed -gt 0)
    note = "True when the captured stencil-before and stencil-after planes differ. This is a screening result, not proof of game authorship: mutations also change bytes."
}

$json = $report | ConvertTo-Json -Depth 4
if ($JsonOut -ne "") {
    $json | Set-Content -Path $JsonOut -Encoding UTF8
}
Write-Output $json

if ($changed -gt 0) { exit 0 }
exit 3
