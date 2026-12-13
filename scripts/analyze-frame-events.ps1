param(
    [Parameter(Mandatory = $true)][string]$Capture,
    [Parameter(Mandatory = $true)][string]$Draw,
    [int]$Window = 2
)

$ErrorActionPreference = "Stop"
$drawDir = Join-Path $Capture $Draw
if (-not (Test-Path $drawDir)) { throw "draw directory not found: $drawDir" }
$events = Join-Path $Capture "frame_events.txt"
if (-not (Test-Path $events)) { throw "frame_events.txt not found in $Capture" }

$manifest = Get-Content (Join-Path $drawDir "manifest.txt") -Raw
$ordinal = 0
if ($manifest -match 'draw_index=(\d+)') { $ordinal = [int]$matches[1] }
$ids = @()
if ($manifest -match 'rtv_resource_id=(\d+)') { $ids += [int]$matches[1] }
$slots = Join-Path $drawDir "texture_slots.txt"
if (Test-Path $slots) {
    foreach ($line in Get-Content $slots) {
        if ($line -match 'res=(\d+)') { $ids += [int]$matches[1] }
    }
}
$ids = $ids | Sort-Object -Unique
"draw=$Draw ordinal=$ordinal resources=$($ids -join ',')"

$low = [Math]::Max(0, $ordinal - $Window)
$high = $ordinal + $Window
$touched = @()
foreach ($line in Get-Content $events) {
    if ($line -notmatch 'at_draw=(\d+)') { continue }
    $at = [int]$matches[1]
    if ($at -lt $low -or $at -gt $high) { continue }
    $hit = $false
    foreach ($id in $ids) {
        if ($line -match "(dst_id|src_id)=$id\b" -and $line -match '(dst_id|src_id)') {
            # only count the id when it is a dst or src, not a subresource
            if ($line -match "(^| )(dst_id|src_id)=$id\b") { $hit = $true }
        }
    }
    if ($hit) { $touched += $line }
}
"events touching these resources in draws $low-$high : $($touched.Count)"
$touched | Select-Object -First 20
