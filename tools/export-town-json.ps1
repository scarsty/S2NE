param(
    [string]$ResourceDirectory = (Join-Path $PSScriptRoot '..\..'),
    [string]$OutputPath = (Join-Path $PSScriptRoot '..\..\json\towns.json')
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path -LiteralPath $ResourceDirectory).Path
$bin = [IO.File]::ReadAllBytes((Join-Path $root 'SUPERSP.BIN'))
$pal = [IO.File]::ReadAllBytes((Join-Path $root 'SUPERSP.PAL'))
function U16([byte[]]$Data, [int]$Offset) { return [BitConverter]::ToUInt16($Data, $Offset) }
function U32([byte[]]$Data, [int]$Offset) { return [BitConverter]::ToUInt32($Data, $Offset) }
$table = U32 $pal 872
$size = U32 $pal 876
$start = $table - 14
$length = $size - 14
if ($start -lt 0 -or $length -lt 2 -or $start + $length -gt $bin.Length) { throw 'Invalid town BIN4 range' }
$towns = $bin[$start..($start + $length - 1)]
$count = U16 $towns 0
$records = @()
for ($i = 0; $i -lt $count; $i++) {
    $record = 2 + $i * 14
    $name = U32 $towns $record
    if ($name -ge $towns.Length) { throw "Invalid town name pointer: $($i + 1)" }
    $end = $name
    while ($end -lt $towns.Length -and $towns[$end] -ne 0) { $end++ }
    if ($end -ge $towns.Length) { throw "Unterminated town name: $($i + 1)" }
    $offers = @()
    $cursor = $end + 1
    for ($category = 1; $category -le 3; $category++) {
        $items = @()
        $offerCount = $towns[$record + 10 + $category]
        for ($j = 0; $j -lt $offerCount; $j++) { $items += U16 $towns ($cursor + 2 * $j) }
        $offers += ,$items
        $cursor += 2 * $offerCount
    }
    $rumors = @()
    for ($branch = 0; $branch -lt 2; $branch++) {
        $begin = $cursor
        while ($cursor -lt $towns.Length -and $towns[$cursor] -ne 0) { $cursor++ }
        if ($cursor -ge $towns.Length) { throw "Unterminated town rumor: $($i + 1)/$branch" }
        $rumors += [Text.Encoding]::GetEncoding(950).GetString([byte[]]$towns[$begin..($cursor - 1)])
        $cursor++
    }
    $records += [ordered]@{
        id = $i + 1
        name = [Text.Encoding]::GetEncoding(950).GetString([byte[]]$towns[$name..($end - 1)])
        x = (U16 $towns ($record + 6))
        y = (U16 $towns ($record + 8))
        services_allowed = $towns[$record + 10] -eq 1
        offers = [ordered]@{ weapons = $offers[0]; armor = $offers[1]; items = $offers[2] }
        rumors = $rumors
    }
}
$out = [ordered]@{ records = $records }
New-Item -ItemType Directory -Force (Split-Path -Parent $OutputPath) | Out-Null
ConvertTo-Json $out -Depth 12 | Set-Content -LiteralPath $OutputPath -Encoding UTF8
Write-Output "towns=$count file=$OutputPath"
