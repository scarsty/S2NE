param(
    [string]$ResourceDirectory = 'D:\project\S2DR-workspace',
    [string]$NeResourceDirectory = (Join-Path $PSScriptRoot '..\..'),
    [string]$OutputDirectory = (Join-Path $PSScriptRoot '..\..\json\dr'),
    [int[]]$Stage = @(1..102)
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path -LiteralPath $ResourceDirectory).Path
$pal = [IO.File]::ReadAllBytes((Join-Path $root 'SUPER2.PAL'))
$bin = [IO.File]::ReadAllBytes((Join-Path $root 'SUPER2.BIN'))
$dat = [IO.File]::ReadAllBytes((Join-Path $root 'SUPER2.DAT'))
$neKinds = [IO.File]::ReadAllBytes((Join-Path $NeResourceDirectory 'KINDSP.BIN'))
$neItems = [IO.File]::ReadAllBytes((Join-Path $NeResourceDirectory 'ITEMSP.BIN'))
$nePalette = [IO.File]::ReadAllBytes((Join-Path $NeResourceDirectory 'SUPERSP.PAL'))
$encoding = [Text.Encoding]::GetEncoding(950, [Text.EncoderFallback]::ExceptionFallback, [Text.DecoderFallback]::ExceptionFallback)
$textIssues = [Collections.Generic.List[object]]::new()
function Extent([byte[]]$Data, [long]$Offset, [long]$Length) {
    if ($Offset -lt 0 -or $Length -lt 0 -or $Offset -gt $Data.Length -or $Length -gt $Data.Length - $Offset) { throw "Invalid DR extent: $Offset/$Length" }
}
function U16([byte[]]$Data, [int]$Offset) { Extent $Data $Offset 2; return [BitConverter]::ToUInt16($Data, $Offset) }
function I16([byte[]]$Data, [int]$Offset) { Extent $Data $Offset 2; return [BitConverter]::ToInt16($Data, $Offset) }
function U32([byte[]]$Data, [int]$Offset) { Extent $Data $Offset 4; return [BitConverter]::ToUInt32($Data, $Offset) }
function Text([byte[]]$Data, [int]$Offset, [int]$Length) {
    Extent $Data $Offset $Length
    $count = 0
    while ($count -lt $Length -and $Data[$Offset + $count] -ne 0) { $count++ }
    try { return $encoding.GetString($Data, $Offset, $count) }
    catch {
        $raw = @([int[]]$Data[$Offset..($Offset + $count - 1)])
        $textIssues.Add([ordered]@{ stage = $script:currentStage; offset = $Offset; bytes = $raw })
        return [ordered]@{ encoding = 'big5'; bytes = $raw }
    }
}
function WriteJson($Value, [string]$Name) {
    $json = ConvertTo-Json -InputObject $Value -Depth 30
    [IO.File]::WriteAllText((Join-Path $OutputDirectory $Name), $json, [Text.UTF8Encoding]::new($false))
}
$celCount = (U16 $pal 768) - 56
$binCount = (U16 $pal 770) - 11
if ($celCount -lt 0 -or $binCount -lt 1) { throw 'Invalid DR PAL counts' }
$entry = 774 + $celCount * 8
$start = (U32 $pal $entry) - 11
$length = (U32 $pal ($entry + 4)) - 11
Extent $bin $start $length
[byte[]]$stages = $bin[$start..($start + $length - 1)]
$classEntry = 774 + ($celCount + $binCount + 3) * 8
$classStart = (U32 $pal $classEntry) - 11
$classLength = (U32 $pal ($classEntry + 4)) - 11
Extent $dat $classStart $classLength
[byte[]]$kinds = $dat[$classStart..($classStart + $classLength - 1)]
$mapEntry = 774 + ($celCount + $binCount + 6) * 8
$mapStart = (U32 $pal $mapEntry) - 14
$mapLength = (U32 $pal ($mapEntry + 4)) - 14
Extent $dat $mapStart $mapLength
[byte[]]$maps = $dat[$mapStart..($mapStart + $mapLength - 1)]
$mapCount = U16 $maps 0
Extent $maps 2 ($mapCount * 8)
$mapRecords = [ordered]@{}
$itemEntry = 774 + ($celCount + $binCount + 2) * 8
$itemStart = (U32 $pal $itemEntry) - 10
$itemLength = (U32 $pal ($itemEntry + 4)) - 10
Extent $dat $itemStart $itemLength
[byte[]]$items = $dat[$itemStart..($itemStart + $itemLength - 1)]
$itemCount = U16 $items 0
$neItemCount = U16 $neItems 0
Extent $items 2 ($itemCount * 31)
$itemRecords = @()
for ($i = 0; $i -lt $itemCount; $i++) {
    $p = 2 + $i * 31
    $normalized = [int[]]::new(38)
    [Array]::Copy($items, $p, $normalized, 0, 22)
    $normalized[24] = $items[$p + 23]
    $normalized[25] = $items[$p + 24]
    $normalized[30] = if ($items[$p + 14] -eq 4 -and $i -notin 0xF6, 0xF7) { 2 } else { 1 }
    $itemRecords += [ordered]@{ id = $neItemCount + $i + 1; source_id = $i + 1; key = "dr:item:$($i + 1)"; source_record = @([int[]]$items[$p..($p + 30)]); ne_record = @($normalized) }
}
$neClassCount = U16 $neKinds 4
$classCount = U16 $kinds 16
$classRecords = U32 $kinds 12
$matchupOffset = U32 $kinds 18
$categoryCount = U16 $kinds 22
if ($categoryCount -eq 0) { throw 'Empty DR class matchup matrix' }
Extent $kinds $matchupOffset ($categoryCount * $categoryCount)
$matchup = [ordered]@{ category_count = $categoryCount; ne_record = @([int[]]$kinds[$matchupOffset..($matchupOffset + $categoryCount * $categoryCount - 1)]) }
$branches = U32 $kinds 0
$actionDirectory = U32 $kinds 24
Extent $kinds $actionDirectory ($classCount * 4)
$actionData = $actionDirectory + $classCount * 4
if ((U16 $kinds 4) -ne $classCount) { throw 'DR class and promotion counts differ' }
Extent $kinds $classRecords ($classCount * 28)
Extent $kinds $branches ($classCount * 8)
$classes = @()
for ($i = 0; $i -lt $classCount; $i++) {
    $p = $classRecords + $i * 28
    $targets = @()
    for ($j = 0; $j -lt 8; $j++) {
        $target = [int]$kinds[$branches + $i * 8 + $j]
        if ($target -eq 0) { break }
        if ($target -gt $classCount) { throw "Invalid DR promotion target: $target" }
        $targets += $neClassCount + $target
    }
    $normalized = [int[]]::new(37)
    [Array]::Copy($kinds, $p, $normalized, 0, 16)
    $normalized[17] = $kinds[$p + 17]
    if ($normalized[17] -lt 1 -or $normalized[17] -gt $categoryCount) { throw "Invalid DR class category: $($i + 1)" }
    $normalized[18] = $kinds[$p + 17]
    [Array]::Copy($kinds, $p + 19, $normalized, 19, 3)
    $normalized[26] = $kinds[$p + 24]
    $normalized[33] = $kinds[$p + 27]
    $classes += [ordered]@{
        id = $neClassCount + $i + 1; source_id = $i + 1; key = "dr:class:$($i + 1)"
        name = (Text $kinds $p 13); portrait_source_id = [int]$kinds[$p + 13]
        experience_threshold = (U16 $kinds ($p + 14)); movement_type = [int]$kinds[$p + 17]
        base_action_points = [int]$kinds[$p + 21]; promotion_targets = $targets
        source_record = @([int[]]$kinds[$p..($p + 27)])
        ne_record = @($normalized)
        action_start = (U16 $kinds ($actionDirectory + $i * 4)); action_count = (U16 $kinds ($actionDirectory + $i * 4 + 2))
    }
}
$actionCount = 0
foreach ($class in $classes) { $actionCount = [Math]::Max($actionCount, $class.action_start + $class.action_count) }
Extent $kinds $actionData ($actionCount * 19)
$actions = @()
for ($i = 0; $i -lt $actionCount; $i++) {
    $p = $actionData + $i * 19
    $normalized = [int[]]::new(23)
    [Array]::Copy($kinds, $p, $normalized, 0, 19)
    $normalized[22] = 1
    $actions += [ordered]@{ source_index = $i; source_record = @([int[]]$kinds[$p..($p + 18)]); ne_record = @($normalized) }
}
$sequenceEntry = 774 + ($celCount + $binCount + 23) * 8
$sequenceStart = (U32 $pal $sequenceEntry) - 31
$sequenceLength = (U32 $pal ($sequenceEntry + 4)) - 31
Extent $dat $sequenceStart $sequenceLength
[byte[]]$sequences = $dat[$sequenceStart..($sequenceStart + $sequenceLength - 1)]
$sequenceCount = U16 $sequences 0
if ($sequenceCount -ne $classCount) { throw 'DR sequence and class counts differ' }
Extent $sequences 2 ($sequenceCount * 208)
$sequenceRecords = @()
for ($i = 0; $i -lt $sequenceCount; $i++) {
    $p = 2 + $sequenceCount * 8 + $i * 200
    $sequenceRecords += [ordered]@{
        id = $neClassCount + $i + 1; source_id = $i + 1
        directory_record = @([int[]]$sequences[(2 + $i * 8)..(9 + $i * 8)])
        ne_record = @([int[]]$sequences[$p..($p + 199)])
    }
}
$terrainTables = @{}
foreach ($datId in @(5, 8)) {
    $directory = 774 + ($celCount + $binCount + $datId - 1) * 8
    $offset = (U32 $pal $directory) - (7 + $datId)
    $size = (U32 $pal ($directory + 4)) - (7 + $datId)
    Extent $dat $offset $size
    $terrainTables[$datId] = [byte[]]$dat[$offset..($offset + $size - 1)]
}
$movement = $terrainTables[5]; $attributes = $terrainTables[8]
$stride = U16 $movement 0
Extent $movement 6 ($stride * $classCount * 3)
Extent $attributes 6 (((U16 $attributes 0) + (U16 $attributes 2) + (U16 $attributes 4)) * 2)
$movementRows = @()
for ($i = 0; $i -lt $classCount; $i++) {
    $p = 6 + $i * $stride * 3
    $movementRows += [ordered]@{ id = $neClassCount + $i + 1; ne_record = @([int[]]$movement[$p..($p + $stride * 3 - 1)]) }
}
$configEntry = 774 + ($celCount + 15) * 8
$configStart = (U32 $pal $configEntry) - 26
$configSize = (U32 $pal ($configEntry + 4)) - 26
Extent $bin $configStart $configSize
[byte[]]$config = $bin[$configStart..($configStart + $configSize - 1)]
$configuration = 2 + (U16 $config 0) * 3
$configuration += 2 + (U16 $config $configuration)
$configuration += 2
Extent $config $configuration 90
$battleConfig = @(); $aiConfig = [int[]]::new(272)
function SignedByte([byte]$Value) { if ($Value -ge 128) { return [int]$Value - 256 }; return [int]$Value }
for ($i = 0; $i -lt 12; $i++) { $battleConfig += SignedByte $config[$configuration + 0x42 + $i] }
for ($i = 0; $i -lt 4; $i++) { $aiConfig[$i] = SignedByte $config[$configuration + $i] }
for ($i = 0x30; $i -lt 90; $i++) { $aiConfig[$i + 0xA6] = SignedByte $config[$configuration + $i] }
$count = U16 $stages 0
Extent $stages 2 ($count * 27)
$stageIds = @($Stage | Select-Object -Unique)
foreach ($id in $stageIds) { if ($id -lt 1 -or $id -gt $count) { throw "Invalid DR stage: $id" } }
$roles = [ordered]@{}
$roleKeys = @{}
$roleNames = @{}
# 身份分配始终扫描全表，不随导出子集或关卡顺序改变。
for ($identityStage = 1; $identityStage -le $count; $identityStage++) {
    $script:currentStage = $identityStage
    $header = 2 + ($identityStage - 1) * 27
    $offset = U32 $stages $header
    $size = U32 $stages ($header + 4)
    Extent $stages $offset $size
    [byte[]]$identityData = $stages[$offset..($offset + $size - 1)]
    $unitsAt = U32 $stages ($header + 23)
    $unitCount = [int]$stages[$header + 8]
    Extent $identityData $unitsAt ($unitCount * 94)
    for ($unit = 0; $unit -lt $unitCount; $unit++) {
        $position = $unitsAt + $unit * 94
        $role = U16 $identityData $position
        $name = Text $identityData ($position + 2) 13
        $signature = ConvertTo-Json -InputObject $name -Compress
        $key = "dr:role:$role"
        if ($role -eq 0 -or $role -ge 200) { $key = "dr:stage:${identityStage}:unit:$unit" }
        elseif ($roleNames.ContainsKey($role) -and $roleNames[$role] -cne $signature) { $key = "dr:stage:${identityStage}:role:$role" }
        else { $roleNames[$role] = $signature }
        $roleKeys["${identityStage}:$unit"] = $key
        if (-not $roles.Contains($key)) { $roles[$key] = [ordered]@{ key = $key; source_id = $role; name = $name } }
    }
}
$runtimeRole = 16384
$neStageDirectory = Join-Path $NeResourceDirectory 'json'
foreach ($file in Get-ChildItem -LiteralPath $neStageDirectory -Filter 'stage-*.json' -File) {
    $existing = Get-Content -LiteralPath $file.FullName -Raw | ConvertFrom-Json
    foreach ($unit in $existing.units) {
        $existingId = $unit.id
        if ($null -eq $existingId) { $existingId = $unit.role_id }
        if ($null -ne $existingId -and $existingId -ge 16384 -and $existingId -le 32767) { throw "NE role occupies DR identity namespace: $($file.Name)/$existingId" }
    }
}
foreach ($key in @($roles.Keys | Sort-Object -CaseSensitive)) {
    if ($runtimeRole -gt 32767) { throw 'DR role identity namespace exhausted' }
    $roles[$key].runtime_id = $runtimeRole++
}
# 预扫描仅用于身份目录，不重复汇报未解码文本。
$textIssues.Clear()
$unmapped = [Collections.Generic.List[object]]::new()
$converted = [Collections.Generic.List[object]]::new()
foreach ($id in $stageIds) {
    $script:currentStage = $id
    $h = 2 + ($id - 1) * 27
    $offset = U32 $stages $h
    $size = U32 $stages ($h + 4)
    Extent $stages $offset $size
    [byte[]]$data = $stages[$offset..($offset + $size - 1)]
    $unitsAt = U32 $stages ($h + 23)
    $unitCount = [int]$stages[$h + 8]
    $mapId = [int]$stages[$h + 9]
    if ($mapId -lt 1 -or $mapId -gt $mapCount) { throw "Invalid DR stage map: $id/$mapId" }
    if (-not $mapRecords.Contains("$mapId")) {
        $mapOffset = U32 $maps (2 + ($mapId - 1) * 8)
        $mapSize = U32 $maps (6 + ($mapId - 1) * 8)
        Extent $maps $mapOffset $mapSize
        if ($mapSize -lt 16) { throw "Truncated DR map: $mapId" }
        $normalized = [Collections.Generic.List[int]]::new()
        $normalized.AddRange([int[]]$maps[$mapOffset..($mapOffset + 15)])
        $normalized.AddRange([int[]]::new(12))
        $normalized.AddRange([int[]]$maps[($mapOffset + 16)..($mapOffset + $mapSize - 1)])
        $mapRecords["$mapId"] = [ordered]@{ source_id = $mapId; source_record = @([int[]]$maps[$mapOffset..($mapOffset + $mapSize - 1)]); ne_record = @($normalized.ToArray()) }
    }
    Extent $data $unitsAt ($unitCount * 94)
    $units = @()
    $stageRoles = @{}
    for ($i = 0; $i -lt $unitCount; $i++) {
        $p = $unitsAt + $i * 94
        $role = U16 $data $p
        $name = Text $data ($p + 2) 13
        $key = $roleKeys["${id}:$i"]
        if ($role -gt 0) {
            if ($stageRoles.ContainsKey($role) -and $stageRoles[$role] -cne $key) { throw "Ambiguous DR role identity within stage: $id/$role" }
            $stageRoles[$role] = $key
        }
        $packed = U16 $data ($p + 16)
        if ($packed -eq 0) { throw "Invalid DR class: $id/$i" }
        $equipment = @(); for ($j = 0; $j -lt 6; $j++) { $equipment += U16 $data ($p + 60 + $j * 2) }
        $inventory = @(); for ($j = 0; $j -lt 4; $j++) { $inventory += U16 $data ($p + 52 + $j * 2) }
        $runtimeEquipment = @(); $runtimeInventory = @()
        foreach ($item in $equipment) {
            if ($item -gt $itemCount) { throw "Invalid DR equipment reference: $id/$i/$item" }
            if ($item -eq 0) { $runtimeEquipment += 0 } else { $runtimeEquipment += $neItemCount + $item }
        }
        foreach ($item in $inventory) {
            if ($item -gt $itemCount) { throw "Invalid DR inventory reference: $id/$i/$item" }
            if ($item -eq 0) { $runtimeInventory += 0 } else { $runtimeInventory += $neItemCount + $item }
        }
        $learned = @(); for ($j = 0; $j -lt 11; $j++) { $learned += U16 $data ($p + 72 + $j * 2) }
        $units += [ordered]@{
            id = $role; source_id = $role; runtime_id = $roles[$key].runtime_id; role_key = $key; name = $name; appearance = $neClassCount + [int][Math]::Floor(($packed - 1) / 10) + 1
            appearance_source_id = [int][Math]::Floor(($packed - 1) / 10) + 1
            level = ($packed - 1) % 10 + 1; x = (I16 $data ($p + 21)); y = (I16 $data ($p + 23))
            direction = $data[$p + 44] -band 3; animation_action = $data[$p + 44] -shr 2
            behavior = [int][sbyte]$data[$p + 43]; first_turn = [int][sbyte]$data[$p + 45]; last_turn = [int][sbyte]$data[$p + 46]
            allegiance_tag = $data[$p + 15] -band 15
            ai_role10 = [int][sbyte]$data[$p + 18]; persistent_role6 = [int][sbyte]$data[$p + 19]; retreat_role14 = [int][sbyte]$data[$p + 20]
            physical_kill_xp = (U16 $data ($p + 50)); learned = $learned
            hp = (I16 $data ($p + 25)); mp = (I16 $data ($p + 27)); st = (I16 $data ($p + 29)); sp = (I16 $data ($p + 31))
            strikeback = (I16 $data ($p + 33)); attack = (I16 $data ($p + 35)); defense = (I16 $data ($p + 37))
            fencing = (I16 $data ($p + 39)); tactics = (I16 $data ($p + 41))
            equipment = $equipment; inventory = $inventory; runtime_equipment = $runtimeEquipment; runtime_inventory = $runtimeInventory
            source_record = @([int[]]$data[$p..($p + 93)])
        }
    }
    $textAt = 14; $texts = @(); $victory = @(); $defeat = @()
    for ($section = 0; $section -lt 4; $section++) {
        if ($section -eq 3) {
            for ($group = 0; $group -lt 2; $group++) {
                $conditions = @()
                for ($condition = 0; $condition -lt (U16 $data (8 + $group * 2)); $condition++) {
                    $conditions += I16 $data $textAt
                    $textAt += 2
                }
                $victory += ,$conditions
            }
        }
        $textLength = U16 $data ($section * 2)
        $texts += Text $data $textAt $textLength
        $textAt += $textLength
    }
    for ($condition = 0; $condition -lt (U16 $data 12); $condition++) {
        $defeat += I16 $data $textAt
        $textAt += 2
    }
    $eventsAt = $unitsAt + $unitCount * 94
    $eventCount = U16 $data $eventsAt
    $eventSize = U16 $data ($eventsAt + 2)
    Extent $data ($eventsAt + 4) $eventSize
    if ($eventSize -lt $eventCount * 18) { throw "Invalid DR event directory: $id" }
    $events = @()
    for ($i = 0; $i -lt $eventCount; $i++) {
        $p = $eventsAt + 4 + $i * 18
        $type = [int]$data[$p]; $args = @()
        for ($j = 0; $j -lt 4; $j++) { $args += I16 $data ($p + 2 + $j * 2) }
        $payload = U32 $data ($p + 10); $payloadLength = U16 $data ($p + 14); $lineCount = U16 $data ($p + 16)
        if ($payload -lt 4 + $eventCount * 18 -or $payload + $payloadLength -gt 4 + $eventSize -or $lineCount * 23 -gt $payloadLength) { throw "Invalid DR dialogue extent: $id/$i" }
        $lines = @()
        for ($j = 0; $j -lt $lineCount; $j++) {
            $q = $eventsAt + $payload + $j * 23
            $textOffset = $lineCount * 23 + (U16 $data ($q + 19)); $textLength = U16 $data ($q + 21)
            if ($textLength -lt 1 -or $textOffset + $textLength -gt $payloadLength) { throw "Invalid DR dialogue text: $id/$i/$j" }
            $speaker = I16 $data $q
            $line = [ordered]@{ speaker = $speaker; music_before = (I16 $data ($q + 2)); music_after = (I16 $data ($q + 4)); name = (Text $data ($q + 6) 13); text = (Text $data ($eventsAt + $payload + $textOffset) $textLength) }
            if ($stageRoles.ContainsKey($speaker)) { $line.speaker_key = $stageRoles[$speaker] }
            elseif ($speaker -gt 0 -and $speaker -lt 200 -and $roles.Contains("dr:role:$speaker")) { $line.speaker_key = "dr:role:$speaker" }
            if ($line.Contains('speaker_key')) { $line.runtime_speaker = $roles[$line.speaker_key].runtime_id }
            $lines += $line
        }
        $event = [ordered]@{ completion_flag = [int]$data[$p + 1]; lines = $lines; source = [ordered]@{ type = $type; operands = $args; index = $i } }
        switch ($type) {
            1 { $event.type = 1; $event.condition = 0; $event.trigger = [ordered]@{ kind = 'turn'; turn = $args[0] } }
            2 {
                if ($args[0] -ge 0 -and $args[0] -le 2) { $event.type = 2; $event.condition = $args[0] }
                else { $unmapped.Add([ordered]@{ stage = $id; event = $i; type = $type; operands = $args }) }
            }
            4 {
                if ($args[0] -eq 2) { $event.type = 3; $event.condition = 2; $event.role_id = $args[1] }
                else { $unmapped.Add([ordered]@{ stage = $id; event = $i; type = $type; operands = $args }) }
            }
            7 { $event.type = 9; $event.condition = 0; $event.branch_flag = $args[0] }
            9 { $event.type = 17; $event.condition = 0; $event.raw_operands = [ordered]@{ offset_5 = $args[1]; offset_7 = $args[2] } }
            18 { $event.type = 7; $event.condition = 0; $event.branch_flag = $args[0]; $event.raw_operands = [ordered]@{ offset_3 = $args[0]; offset_5 = $args[1]; offset_7 = $args[2]; offset_9 = $args[3] } }
            19 {
                if ($args[2] -eq 13) { $event.type = 12; $event.condition = 16; $event.branch_flag = $args[0]; $event.raw_operands = [ordered]@{ offset_3 = $args[0]; offset_5 = $args[1]; offset_7 = $args[3] } }
                elseif ($args[2] -eq 5 -or $args[2] -eq 6) {
                    # sub_304FA选择序列基址8／4；sub_22C34叠加朝向并播放完整序列。
                    $action = 1
                    if ($args[2] -eq 5) { $action = 2 }
                    $event.type = 12; $event.condition = 10; $event.branch_flag = $args[0]
                    $event.raw_operands = [ordered]@{ offset_3 = $args[0]; offset_5 = $args[1]; offset_7 = $action; offset_9 = ($args[3] -band 3) }
                }
                else { $unmapped.Add([ordered]@{ stage = $id; event = $i; type = $type; operands = $args }) }
            }
            20 {
                if ($args[0] -lt 1 -or $args[0] -gt 60 -or $args[1] -lt 1 -or $args[1] -gt $itemCount) { throw "Invalid DR carried-item transfer: $id/$i" }
                $event.type = 18; $event.condition = 0; $event.branch_flag = $args[0]
                $event.raw_operands = [ordered]@{ offset_3 = $args[0]; offset_5 = $neItemCount + $args[1]; offset_7 = $args[2]; offset_9 = $args[3] }
            }
            default { $unmapped.Add([ordered]@{ stage = $id; event = $i; type = $type; operands = $args }) }
        }
        $events += $event
    }
    $mode = [int]$stages[$h + 20]
    $next = [int]$stages[$h + 12]
    $alternate = [int]$stages[$h + 16]
    if ($mode -gt 3 -or $next -gt $count -or $alternate -gt $count) { throw "Invalid DR campaign connection: $id" }
    $initialFlags = @()
    for ($flag = 0; $flag -lt 3; $flag++) {
        if ($stages[$h + 17 + $flag] -ne 0) { $initialFlags += $flag + 1 }
    }
    $convertedStage = [ordered]@{
        id = 400 + $id; source_stage = $id; map_id = [int]$stages[$h + 9]; music = [int]$stages[$h + 10]
        source_header = @([int[]]$stages[$h..($h + 26)])
        source_route = [ordered]@{ next_stage = $next; alternate_stage = $alternate; mode = $mode }
        initial_flags = $initialFlags
        source_victory_conditions = $victory; source_defeat_conditions = $defeat
        name = $texts[0]; briefing = $texts[1]; objectives = [ordered]@{ victory = $texts[2]; defeat = $texts[3] }
        units = $units; events = $events
        role_references = @($stageRoles.Keys | Sort-Object | ForEach-Object {
            [ordered]@{ source_id = [int]$_; role_key = $stageRoles[$_]; runtime_id = $roles[$stageRoles[$_]].runtime_id }
        })
    }
    if ($mode -ne 2) {
        $runtimeNext = 0
        if ($next -ne 0) { $runtimeNext = 400 + $next }
        $convertedStage.route = [ordered]@{ next_stage = $runtimeNext; mode = $mode }
    }
    $converted.Add($convertedStage)
}
New-Item -ItemType Directory -Force -Path $OutputDirectory | Out-Null
$portraitDirectory = 774 + 3 * 8
$portraitStart = (U32 $pal $portraitDirectory) - 59
$portraitLength = (U32 $pal ($portraitDirectory + 4)) - 59
[byte[]]$cel = [IO.File]::ReadAllBytes((Join-Path $root 'SUPER2.CEL'))
Extent $cel $portraitStart $portraitLength
[IO.File]::WriteAllBytes((Join-Path $OutputDirectory 'portraits.bin'), [byte[]]$cel[$portraitStart..($portraitStart + $portraitLength - 1)])
[IO.File]::WriteAllBytes((Join-Path $OutputDirectory 'portraits.pal'), [byte[]]$nePalette[0..767])
foreach ($font in @(@(9, 'dialogue-ascii.bin'), @(10, 'dialogue-index.bin'), @(12, 'dialogue-glyphs.bin'))) {
    $fontId = [int]$font[0]
    $fontDirectory = 774 + ($celCount + $fontId - 1) * 8
    $fontStart = (U32 $pal $fontDirectory) - (10 + $fontId)
    $fontLength = (U32 $pal ($fontDirectory + 4)) - (10 + $fontId)
    Extent $bin $fontStart $fontLength
    [IO.File]::WriteAllBytes((Join-Path $OutputDirectory $font[1]), [byte[]]$bin[$fontStart..($fontStart + $fontLength - 1)])
}
$mapArchive = [Collections.Generic.List[byte]]::new()
$mapPalette = [byte[]]::new([Math]::Max(1384, $nePalette.Length))
[Array]::Copy($nePalette, $mapPalette, $nePalette.Length)
$mapPalette[0] = 0; $mapPalette[1] = 0; $mapPalette[2] = 0
$mapGroups = @(24, 25, 29, 28, 27, 7, 8)
for ($group = 1; $group -le 8; $group++) {
    [byte[]]$bytes = @(0, 0)
    if ($group -le 7) {
        $datId = $mapGroups[$group - 1]
        $directory = 774 + ($celCount + $binCount + $datId - 1) * 8
        $offset = (U32 $pal $directory) - (7 + $datId)
        $size = (U32 $pal ($directory + 4)) - (7 + $datId)
        Extent $dat $offset $size
        $bytes = $dat[$offset..($offset + $size - 1)]
    }
    if ($group -eq 1) {
        $total = $neClassCount + $classCount
        $bytes = [byte[]]::new(2 + $total * 208)
        [Array]::Copy([BitConverter]::GetBytes([uint16]$total), $bytes, 2)
        [Array]::Copy($sequences, 2, $bytes, 2 + $neClassCount * 8, $classCount * 8)
        [Array]::Copy($sequences, 2 + $classCount * 8, $bytes, 2 + $total * 8 + $neClassCount * 200, $classCount * 200)
    }
    if ($group -eq 6) {
        $expanded = [Collections.Generic.List[byte]]::new()
        $expanded.AddRange([byte[]]::new(2 + $mapCount * 8))
        $header = $expanded.ToArray()
        [Array]::Copy([BitConverter]::GetBytes([uint16]$mapCount), 0, $header, 0, 2)
        for ($i = 0; $i -lt $mapCount; $i++) {
            $offset = U32 $maps (2 + $i * 8); $size = U32 $maps (6 + $i * 8)
            Extent $maps $offset $size
            if ($size -lt 16) { throw 'Truncated map resource record' }
            [Array]::Copy([BitConverter]::GetBytes([uint32]$expanded.Count), 0, $header, 2 + $i * 8, 4)
            [Array]::Copy([BitConverter]::GetBytes([uint32]($size + 12)), 0, $header, 6 + $i * 8, 4)
            $expanded.AddRange([byte[]]$maps[$offset..($offset + 15)])
            $expanded.AddRange([byte[]]::new(12))
            $expanded.AddRange([byte[]]$maps[($offset + 16)..($offset + $size - 1)])
        }
        $bytes = $expanded.ToArray()
        [Array]::Copy($header, $bytes, $header.Length)
    }
    [Array]::Copy([BitConverter]::GetBytes([uint32]($mapArchive.Count + 9 + $group)), 0, $mapPalette, 1320 + ($group - 1) * 8, 4)
    [Array]::Copy([BitConverter]::GetBytes([uint32]($bytes.Length + 9 + $group)), 0, $mapPalette, 1324 + ($group - 1) * 8, 4)
    $mapArchive.AddRange($bytes)
}
[IO.File]::WriteAllBytes((Join-Path $OutputDirectory 'map-resources.prg'), $mapArchive.ToArray())
[IO.File]::WriteAllBytes((Join-Path $OutputDirectory 'map-resources.pal'), $mapPalette)
$namesOffset = 6 + $stride * $classCount * 3
Extent $movement $namesOffset ($stride * 11)
[IO.File]::WriteAllBytes((Join-Path $OutputDirectory 'terrain-names.bin'), [byte[]]$movement[$namesOffset..($namesOffset + $stride * 11 - 1)])
foreach ($value in $converted) { WriteJson $value ("stage-{0}.json" -f $value.source_stage) }
WriteJson ([ordered]@{ base_class_count = $neClassCount; matchup = $matchup; records = $classes }) 'classes.json'
WriteJson ([ordered]@{ records = $actions }) 'actions.json'
# DR's last BIN section starts with a four-byte header, unlike NE's nine-byte header.
# SUPER2 sub_4D4FA locates the records; sub_52782 dispatches on the effect at +12h.
$skillIndex = $binCount - 1
$skillEntry = 774 + ($celCount + $skillIndex) * 8
$skillBias = 11 + $skillIndex
$skillStart = (U32 $pal $skillEntry) - $skillBias
$skillLength = (U32 $pal ($skillEntry + 4)) - $skillBias
Extent $bin $skillStart $skillLength
if ($skillLength -lt 4) { throw 'Truncated DR skill header' }
$skillGroupCount = $bin[$skillStart]
$skillCount = $bin[$skillStart + 3]
$skillData = $skillStart + 4 + $skillGroupCount * 2
if (-not $skillGroupCount -or $skillGroupCount -gt 11 -or $skillData - $skillStart + $skillCount * 27 -gt $skillLength) {
    throw 'Invalid DR skill directory extent'
}
$nextSkill = 0
$skillGroups = @(for ($group = 0; $group -lt $skillGroupCount; $group++) {
    $first = $bin[$skillStart + 4 + 2 * $group]
    $count = $bin[$skillStart + 5 + 2 * $group]
    if ($first -ne $nextSkill -or $count -gt 16 -or $first + $count -gt $skillCount) { throw 'Invalid DR skill group' }
    $records = @(for ($bit = 0; $bit -lt $count; $bit++) {
        $pos = $skillData + ($first + $bit) * 27
        if ($bin[$pos] -ne $group + 1 -or $bin[$pos + 1] -ne $bit + 1) { throw 'Inconsistent DR skill identity' }
        [ordered]@{ source_id = $first + $bit + 1; bit = $bit; name = Text $bin ($pos + 2) 10; effect = $bin[$pos + 18]
                    source_record = @([int[]]$bin[$pos..($pos + 26)]) }
    })
    $nextSkill += $count
    [ordered]@{ group = $group; records = $records }
})
if ($nextSkill -ne $skillCount) { throw 'Unassigned DR skill records' }
WriteJson ([ordered]@{ groups = $skillGroups }) 'skills.json'
WriteJson ([ordered]@{ base_class_count = $neClassCount; records = $sequenceRecords }) 'sequences.json'
WriteJson ([ordered]@{ base_item_count = $neItemCount; records = $itemRecords }) 'items.json'
WriteJson ([ordered]@{ records = @($mapRecords.Values) }) 'maps.json'
WriteJson ([ordered]@{ base_class_count = $neClassCount; stride = $stride; ground_columns = (U16 $movement 2); object_columns = (U16 $movement 4); attributes = @([int[]]$attributes); battle_config = $battleConfig; ai_config = @($aiConfig); records = $movementRows }) 'terrain.json'
WriteJson ([ordered]@{
    records = @($unmapped.ToArray() | Group-Object { $_.type } | Sort-Object { [int]$_.Name } | ForEach-Object {
        [ordered]@{ source_type = [int]$_.Name; count = $_.Count; stages = @($_.Group.stage | Sort-Object -Unique) }
    })
}) 'unmapped-summary.json'
WriteJson ([ordered]@{
    route = 4; schema_version = 1; runtime_ready = $false; opening = 'ne'; title = 'ne'; entry_stage = 501
    source_stages = $stageIds; roles = @($roles.Values); unmapped_commands = @($unmapped.ToArray())
    undecodable_text = @($textIssues.ToArray())
    unresolved = @('Runtime role ID consumption and actor-reference remapping; portrait/map namespaces', 'Full event conversion and timing', 'Class/growth runtime import and promotion IDs above 255', 'Town and campaign links', 'Unified runtime loading')
}) 'manifest.json'
Write-Output "DR route=4 stages=$($converted.Count) roles=$($roles.Count) unmapped=$($unmapped.Count) runtime_ready=false"
