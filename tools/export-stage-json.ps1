param(
    [int[]]$Stage = @(140, 1, 2),
    [string]$ResourceDirectory = (Join-Path $PSScriptRoot '..\..'),
    [string]$OutputDirectory = (Join-Path $PSScriptRoot '..\..\json')
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path -LiteralPath $ResourceDirectory).Path
$bin = [IO.File]::ReadAllBytes((Join-Path $root 'SUPERSP.BIN'))
$pal = [IO.File]::ReadAllBytes((Join-Path $root 'SUPERSP.PAL'))
$table = [BitConverter]::ToUInt32($pal, 848) - 11
$encoding = [Text.Encoding]::GetEncoding(950, [Text.EncoderFallback]::ExceptionFallback, [Text.DecoderFallback]::ExceptionFallback)

function U16([byte[]]$Data, [int]$Offset) { return [BitConverter]::ToUInt16($Data, $Offset) }
function I16([byte[]]$Data, [int]$Offset) { return [BitConverter]::ToInt16($Data, $Offset) }
function U32([byte[]]$Data, [int]$Offset) { return [BitConverter]::ToUInt32($Data, $Offset) }
function Text([byte[]]$Data, [int]$Offset, [int]$Length) {
    $bytes = [Collections.Generic.List[byte]]::new()
    for ($i = 0; $i -lt $Length -and $Data[$Offset + $i] -ne 0; $i++) { $bytes.Add($Data[$Offset + $i]) }
    if ($bytes.Count -eq 0) { return '' }
    try { return $encoding.GetString($bytes.ToArray()) } catch { return ('[decode-error:' + (($bytes | ForEach-Object { $_.ToString('X2') }) -join '') + ']') }
}
function Bytes([byte[]]$Data, [int]$Offset, [int]$Length) {
    $result = [Collections.Generic.List[int]]::new()
    for ($i = 0; $i -lt $Length -and $Data[$Offset + $i] -ne 0; $i++) { $result.Add([int]$Data[$Offset + $i]) }
    return $result.ToArray()
}
function Remove-UnchangedMusic($Value) {
    if ($Value -is [Collections.IDictionary]) {
        foreach ($key in @($Value.Keys)) {
            $item = $Value[$key]
            if (($key -eq 'music_before' -or $key -eq 'music_after') -and $item -eq 0) {
                $Value.Remove($key)
                continue
            }
            [void](Remove-UnchangedMusic $item)
        }
        return $Value
    }
    if ($Value -is [Collections.IList]) {
        foreach ($item in $Value) { [void](Remove-UnchangedMusic $item) }
    }
    return $Value
}

New-Item -ItemType Directory -Force -Path $OutputDirectory | Out-Null
foreach ($id in $Stage) {
    $header = $table + 2 + ($id - 1) * 30
    $data = $table + (U32 $bin ($header + 0))
    $length = U32 $bin ($header + 4)
    $unitCount = $bin[$header + 8]
    $characters = $data + (U32 $bin ($header + 26))
    $textHeader = $characters + $unitCount * 101
    $textBytes = 0
    foreach ($offset in @(0, 2, 4, 6)) { $textBytes += U16 $bin ($textHeader + $offset) }
    foreach ($offset in @(8, 10, 12)) { $textBytes += 2 * (U16 $bin ($textHeader + $offset)) }
    $events = $textHeader + 14 + $textBytes
    $stageName = Text $bin ($textHeader + 14) (U16 $bin $textHeader)
    $victoryOffset = $textHeader + 14 + (U16 $bin $textHeader) + (U16 $bin ($textHeader + 2))
    $victory = Text $bin $victoryOffset (U16 $bin ($textHeader + 4))
    $defeatOffset = $victoryOffset + (U16 $bin ($textHeader + 4)) + 2 * ((U16 $bin ($textHeader + 8)) + (U16 $bin ($textHeader + 10)))
    $defeat = Text $bin $defeatOffset (U16 $bin ($textHeader + 6))
    $units = @(); $playerParty = @(); $deployment = @()
    for ($i = 0; $i -lt $unitCount; $i++) {
        $p = $characters + $i * 101
        $equipment = @(); for ($j = 0; $j -lt 6; $j++) { $equipment += U16 $bin ($p + 63 + $j * 2) }
        $behavior = [int][sbyte]$bin[$p + 49]
        $unit = [ordered]@{
            id = (U16 $bin $p); appearance = (U16 $bin ($p + 16)); name = (Text $bin ($p + 2) 14)
            x = (I16 $bin ($p + 23)); y = (I16 $bin ($p + 25)); direction = ($bin[$p + 50] -band 3)
            animation_action = ($bin[$p + 50] -shr 2); first_turn = (I16 $bin ($p + 51)); last_turn = (I16 $bin ($p + 52))
            behavior = $behavior; hp = (I16 $bin ($p + 27)); max_hp = (I16 $bin ($p + 29)); equipment = $equipment
        }
        $firstTurn = [int][sbyte]$bin[$p + 51]; $lastTurn = [int][sbyte]$bin[$p + 52]; $fixed = ($bin[$p + 15] -band 0x10) -ne 0
        $arrivesTurn1 = if ($lastTurn -eq 0) { $firstTurn -eq 1 } else { $firstTurn -le 1 -and $lastTurn -ge 1 }
        if (($behavior -eq 0 -or $behavior -eq 6) -and $arrivesTurn1) {
            $deployment += [ordered]@{ x = (I16 $bin ($p + 23)); y = (I16 $bin ($p + 25)); direction = ($bin[$p + 50] -band 3); role_id = (I16 $bin $p); fixed = $fixed }
        }
        if ($behavior -eq 0) { $playerParty += [ordered]@{ slot = $i; role_id = (U16 $bin $p); deployment = [ordered]@{ x = (I16 $bin ($p + 23)); y = (I16 $bin ($p + 25)); direction = ($bin[$p + 50] -band 3) }; mandatory_role = $false; source = 'save.group[0].units' } }
        else { $units += $unit }
    }
    function ReadLines([int]$Record, [int]$EventStart, [int]$Count) {
        $start = $EventStart + (U32 $bin ($Record + 12)); $result = @()
        for ($i = 0; $i -lt $Count; $i++) {
            $p = $start + $i * 23; $length = U16 $bin ($p + 21); $text = $start + $Count * 23 + (U16 $bin ($p + 19))
            $result += [ordered]@{ speaker = (I16 $bin $p); music_before = (I16 $bin ($p + 2)); music_after = (I16 $bin ($p + 4)); name = (Text $bin ($p + 6) 13); text = (Text $bin $text ($length - 1)) }
        }
        return $result
    }
    $eventCount = U16 $bin $events; $eventList = @(); $dialogue = @(); $choices = @()
    for ($i = 0; $i -lt $eventCount; $i++) {
        $record = $events + 4 + $i * 20; $count = U16 $bin ($record + 18)
        $type = $bin[$record]; $condition = I16 $bin ($record + 1); $word3 = I16 $bin ($record + 3)
        $word5 = I16 $bin ($record + 5); $word7 = I16 $bin ($record + 7); $word9 = I16 $bin ($record + 9)
        $event = [ordered]@{ type = $type; completion_flag = $bin[$record + 11] }
        if ($condition -ne 0) { $event.condition = $condition }
        if ($type -eq 1 -and $condition -eq 0) {
            $event.trigger = [ordered]@{ kind = 'turn'; turn = $word3 }
        }
        elseif ($type -eq 5) {
            $event.branch_flag = $word3
            if ($condition -ne 0) { $event.branch_value = $condition }
        }
        elseif ($type -eq 9) {
            $flags = @($word5, $word7, $word9) | Where-Object { $_ -gt 0 }
            if ($condition -eq 1 -or $condition -eq 2) {
                $event.required_flags = @($flags)
            }
            elseif ($condition -eq 3 -or $condition -eq 4) {
                $event.any_flags = @($flags)
            }
            elseif ($condition -eq 6 -and $word5 -ne 0) {
                $event.route_stage = $word5
            }
            elseif ($flags.Count -gt 0) {
                $event.flag_operands = @($flags)
                $event.flag_operands_semantics = 'unconfirmed'
            }
        }
        elseif ($type -eq 3) {
            if ($condition -eq 3) {
                $event.victim_role_id = $word3
                if ($word5 -ne 0) { $event.killer_role_id = $word5 }
            }
            else {
                $event.role_id = $word3
                if ($word5 -ne 0 -or $word7 -ne 0 -or $word9 -ne 0) {
                    $event.raw_operands = [ordered]@{ offset_5 = $word5; offset_7 = $word7; offset_9 = $word9 }
                    $event.raw_operands_semantics = 'unconfirmed'
                }
            }
        }
        else {
            if ($word3 -ne 0 -or $word5 -ne 0 -or $word7 -ne 0 -or $word9 -ne 0) {
                $event.raw_operands = [ordered]@{ offset_3 = $word3; offset_5 = $word5; offset_7 = $word7; offset_9 = $word9 }
                $event.raw_operands_semantics = 'unconfirmed'
            }
        }
        if ($count -gt 0) { $event.lines = @(ReadLines $record $events $count) }
        $eventList += $event
    }
    $route = [ordered]@{ next_stage = $bin[$header + 12]; alternate_stage = $bin[$header + 16]; mode = $bin[$header + 21] }
    if ($bin[$header + 21] -eq 1) { $route.interbattle_town_id = $id }
    $out = [ordered]@{ map_id = $bin[$header + 9]; music = $bin[$header + 10]; route = $route; units = $units; player_party = $playerParty; deployment = $deployment; deployment_rules = [ordered]@{ mandatory_role_ids = @(); source = 'original deployment flow; not inferred from fixed slot flag' }; objects = @(); name = $stageName; briefing = (Text $bin ($textHeader + 14 + (U16 $bin ($textHeader + 2)))); objectives = [ordered]@{ victory = $victory; defeat = $defeat }; events = $eventList }
    $path = Join-Path $OutputDirectory ("stage-{0}.json" -f $id)
    $clean = Remove-UnchangedMusic $out
    ConvertTo-Json -InputObject $clean -Depth 12 | Set-Content -LiteralPath $path -Encoding UTF8
    Write-Output ("stage={0} units={1} events={2} file={3}" -f $id, $unitCount, $eventCount, $path)
}
