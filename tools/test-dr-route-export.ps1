param(
    [string]$ResourceDirectory = 'D:\project\S2DR-workspace',
    [string]$NeResourceDirectory = (Join-Path $PSScriptRoot '..\..')
)

$ErrorActionPreference = 'Stop'
$output = Join-Path ([IO.Path]::GetTempPath()) ('s2ne-dr-export-' + [guid]::NewGuid().ToString('N'))
$exportArgs = @{ ResourceDirectory = $ResourceDirectory; NeResourceDirectory = $NeResourceDirectory; OutputDirectory = $output }
try {
    & (Join-Path $PSScriptRoot 'export-dr-route.ps1') @exportArgs -Stage @(1, 101, 102)
    $manifest = Get-Content -LiteralPath (Join-Path $output 'manifest.json') -Raw | ConvertFrom-Json
    if ($manifest.route -ne 4 -or $manifest.runtime_ready -ne $false -or $manifest.opening -ne 'ne' -or $manifest.unmapped_commands.Count -ne 5) { throw 'Invalid DR conversion manifest' }
    $summary = Get-Content -LiteralPath (Join-Path $output 'unmapped-summary.json') -Raw | ConvertFrom-Json
    foreach ($group in @($manifest.unmapped_commands | Group-Object type)) {
        $record = @($summary.records | Where-Object { $_.source_type -eq [int]$group.Name })
        if ($record.Count -ne 1 -or $record[0].count -ne $group.Count) { throw 'DR unmapped summary does not match actual command types' }
    }
    if (($summary.records | Measure-Object count -Sum).Sum -ne $manifest.unmapped_commands.Count) { throw 'DR unmapped summary total mismatch' }
    $stage = Get-Content -LiteralPath (Join-Path $output 'stage-1.json') -Raw | ConvertFrom-Json
    $portraits = [IO.File]::ReadAllBytes((Join-Path $output 'portraits.bin'))
    $portraitPalette = [IO.File]::ReadAllBytes((Join-Path $output 'portraits.pal'))
    if ($portraitPalette.Length -ne 768 -or $portraits.Length -lt 2) { throw 'Invalid exported portrait resources' }
    $portraitCount = [BitConverter]::ToUInt16($portraits, 0)
    foreach ($line in @($stage.events | ForEach-Object { $_.lines })) {
        if ($line.speaker -gt 0 -and ($line.speaker - 1) * 2 -ge $portraitCount) { throw 'Dialogue portrait outside exported directory' }
    }
    if ($stage.route.next_stage -ne 478 -or $stage.route.mode -ne 1 -or $stage.source_route.next_stage -ne 78) { throw 'DR first-stage connection was replaced by a sequential guess' }
    $opening = Get-Content -LiteralPath (Join-Path $output 'stage-101.json') -Raw | ConvertFrom-Json
    if ($opening.route.next_stage -ne 502 -or $opening.route.mode -ne 3) { throw 'DR first story connection mismatch' }
    if (($opening.initial_flags -join ',') -ne '1,2') { throw 'DR story initial flags missing' }
    $skills = Get-Content -LiteralPath (Join-Path $output 'skills.json') -Raw | ConvertFrom-Json
    if ($skills.groups.Count -ne 11 -or ($skills.groups | ForEach-Object { $_.records }).Count -ne 105) {
        throw 'DR native spell directory mismatch'
    }
    foreach ($expected in @(
        @{ Group = 1; Slot = 4; Id = 4; Effect = 3 }
        @{ Group = 2; Slot = 8; Id = 17; Effect = 1 }
        @{ Group = 3; Slot = 9; Id = 27; Effect = 1 }
        @{ Group = 4; Slot = 8; Id = 36; Effect = 1 }
    )) {
        $spell = $skills.groups[$expected.Group - 1].records[$expected.Slot - 1]
        if ($spell.source_id -ne $expected.Id -or $spell.bit -ne ($expected.Slot - 1) `
            -or $spell.effect -ne $expected.Effect -or $spell.source_record.Count -ne 27) {
            throw "DR native spell mismatch at group $($expected.Group), slot $($expected.Slot)"
        }
    }
    $classes = Get-Content -LiteralPath (Join-Path $output 'classes.json') -Raw | ConvertFrom-Json
    $maps = Get-Content -LiteralPath (Join-Path $output 'maps.json') -Raw | ConvertFrom-Json
    $terrain = Get-Content -LiteralPath (Join-Path $output 'terrain.json') -Raw | ConvertFrom-Json
    if ($terrain.base_class_count -ne 136 -or $terrain.records.Count -ne 162 -or $terrain.stride -ne 54 -or $terrain.ground_columns -ne 24 -or $terrain.object_columns -ne 30) { throw 'DR terrain movement directory mismatch' }
    foreach ($row in $terrain.records) {
        if ($row.id -lt 137 -or $row.id -gt 298 -or $row.ne_record.Count -ne $terrain.stride * 3) { throw 'DR terrain movement row framing mismatch' }
    }
    $attributeBytes = [byte[]]$terrain.attributes
    $attributeCount = [BitConverter]::ToUInt16($attributeBytes, 0) + [BitConverter]::ToUInt16($attributeBytes, 2) + [BitConverter]::ToUInt16($attributeBytes, 4)
    if ($attributeBytes.Count -lt 6 + $attributeCount * 2) { throw 'DR terrain attribute extent mismatch' }
    if ($terrain.battle_config.Count -ne 12 -or $terrain.ai_config.Count -ne 272) { throw 'DR battle configuration framing mismatch' }
    foreach ($value in @($terrain.battle_config) + @($terrain.ai_config)) {
        if ($value -lt -128 -or $value -gt 127) { throw 'DR signed battle configuration value mismatch' }
    }
    $firstMap = $maps.records | Where-Object { $_.source_id -eq 1 }
    if ($maps.records.Count -ne 3 -or $firstMap.source_record.Count -ne 17542) { throw 'DR map record preservation mismatch' }
    if ($firstMap.ne_record.Count -ne 17554 -or $firstMap.ne_record[28] -ne $firstMap.source_record[16]) { throw 'DR map header normalization mismatch' }
    if ($classes.records.Count -ne 162 -or $classes.base_class_count -ne 136 -or $classes.records[0].id -ne 137 -or $classes.records[161].id -ne 298) { throw 'DR appended class IDs mismatch' }
    if ($classes.matchup.category_count -lt 1 -or $classes.matchup.ne_record.Count -ne $classes.matchup.category_count * $classes.matchup.category_count) { throw 'DR class matchup matrix missing' }
    foreach ($class in $classes.records) {
        if ($class.ne_record.Count -ne 37 -or $class.ne_record[18] -ne $class.source_record[17] -or $class.ne_record[33] -ne $class.source_record[27]) { throw 'DR class normalization mismatch' }
        if ($class.ne_record[17] -lt 1 -or $class.ne_record[17] -gt $classes.matchup.category_count) { throw 'DR class matchup category mismatch' }
        foreach ($target in $class.promotion_targets) {
            if ($target -lt 137 -or $target -gt 298) { throw 'DR promotion target was not remapped' }
        }
    }
    $actions = Get-Content -LiteralPath (Join-Path $output 'actions.json') -Raw | ConvertFrom-Json
    if ($actions.records.Count -eq 0) { throw 'DR actions not exported' }
    foreach ($class in $classes.records) {
        if ($class.action_start + $class.action_count -gt $actions.records.Count) { throw 'DR class action range outside exported records' }
    }
    foreach ($action in $actions.records) {
        if ($action.source_record.Count -ne 19 -or $action.ne_record.Count -ne 23 -or $action.ne_record[22] -ne 1) { throw 'DR action normalization mismatch' }
    }
    $sequences = Get-Content -LiteralPath (Join-Path $output 'sequences.json') -Raw | ConvertFrom-Json
    if ($sequences.base_class_count -ne 136 -or $sequences.records.Count -ne $classes.records.Count) { throw 'DR animation sequence class range mismatch' }
    foreach ($sequence in $sequences.records) {
        if ($sequence.id -ne $classes.base_class_count + $sequence.source_id -or $sequence.directory_record.Count -ne 8 -or $sequence.ne_record.Count -ne 200) { throw 'DR animation sequence layout mismatch' }
    }
    foreach ($number in @(1, 36)) {
        if ($number -eq 1) { $poseStage = $stage }
        else {
            & (Join-Path $PSScriptRoot 'export-dr-route.ps1') @exportArgs -Stage $number
            $poseStage = Get-Content -LiteralPath (Join-Path $output "stage-$number.json") -Raw | ConvertFrom-Json
        }
        foreach ($pose in @($poseStage.events | Where-Object { $_.source.type -eq 19 -and $_.source.operands[2] -in 5,6 })) {
            $actor = @($poseStage.units | Where-Object { $_.id -eq $pose.source.operands[1] })[0]
            $record = @($sequences.records | Where-Object { $_.id -eq $actor.appearance })[0].ne_record
            $expectedAction = 1
            if ($pose.source.operands[2] -eq 5) { $expectedAction = 2 }
            if ($pose.type -ne 12 -or $pose.condition -ne 10 -or $pose.raw_operands.offset_7 -ne $expectedAction -or $pose.raw_operands.offset_9 -ne ($pose.source.operands[3] -band 3)) { throw 'DR animation action/facing conversion mismatch' }
            $cursor = 0
            $index = $pose.raw_operands.offset_7 * 4 + $pose.raw_operands.offset_9
            for ($sequence = 0; $sequence -lt $index; $sequence++) {
                while ($cursor -lt 200 -and $record[$cursor] -ne 0) { $cursor++ }
                $cursor++
            }
            if ($cursor -ge 200 -or $record[$cursor] -eq 0) { throw 'DR mapped animation sequence is missing' }
            while ($cursor -lt 200 -and $record[$cursor] -ne 0) { $cursor++ }
            if ($cursor -ge 200) { throw 'DR mapped animation sequence is unterminated' }
        }
    }
    $items = Get-Content -LiteralPath (Join-Path $output 'items.json') -Raw | ConvertFrom-Json
    if ($items.records.Count -lt 200 -or $items.records[199].source_id -ne 200) { throw 'DR script transfer item missing' }
    foreach ($item in $items.records) {
        if ($item.source_record.Count -ne 31 -or $item.ne_record.Count -ne 38 -or $item.ne_record[24] -ne $item.source_record[23]) { throw 'DR item normalization mismatch' }
        if ($item.id -ne $items.base_item_count + $item.source_id) { throw 'DR item ID collides with NE items' }
        if ($item.source_record[14] -eq 4) {
            $expectedShape = if ($item.source_id -in 247, 248) { 1 } else { 2 }
            if ($item.ne_record[30] -ne $expectedShape) { throw 'DR bow range shape mismatch' }
        }
    }
    foreach ($unit in $stage.units) {
        for ($slot = 0; $slot -lt 6; $slot++) {
            $expected = 0; if ($unit.equipment[$slot] -ne 0) { $expected = $items.base_item_count + $unit.equipment[$slot] }
            if ($unit.runtime_equipment[$slot] -ne $expected) { throw 'DR runtime equipment ID mismatch' }
        }
        for ($slot = 0; $slot -lt 4; $slot++) {
            $expected = 0; if ($unit.inventory[$slot] -ne 0) { $expected = $items.base_item_count + $unit.inventory[$slot] }
            if ($unit.runtime_inventory[$slot] -ne $expected) { throw 'DR runtime inventory ID mismatch' }
        }
    }
    if ($stage.units.Count -ne 38 -or $stage.events.Count -ne 9 -or $stage.units[0].appearance -ne 223 -or $stage.units[0].appearance_source_id -ne 87 -or $stage.units[0].level -ne 3) { throw 'DR first-stage data lost during conversion' }
    if ($stage.source_victory_conditions[0].Count -ne 1 -or $stage.source_victory_conditions[0][0] -ne 31 -or ($stage.source_defeat_conditions -join ',') -ne '1,2,5') { throw 'DR original campaign conditions lost' }
    if ($stage.events[0].type -ne 1 -or $stage.events[0].trigger.turn -ne 1 -or $stage.events[0].lines.Count -ne 3 -or $stage.events[0].lines[0].speaker -ne 59) { throw 'DR turn/dialogue conversion mismatch' }
    $victoryEvent = @($stage.events | Where-Object { $_.source.type -eq 2 })
    $transfer = @($stage.events | Where-Object { $_.source.type -eq 20 })
    if ($transfer.Count -ne 1 -or $transfer[0].type -ne 18 -or $transfer[0].condition -ne 0 -or $transfer[0].branch_flag -ne $transfer[0].source.operands[0] -or $transfer[0].raw_operands.offset_5 -ne $items.base_item_count + $transfer[0].source.operands[1] -or $transfer[0].raw_operands.offset_7 -ne $transfer[0].source.operands[2] -or $transfer[0].raw_operands.offset_9 -ne $transfer[0].source.operands[3]) { throw 'DR carried-item transfer mapping mismatch' }
    if ($victoryEvent.Count -ne 1 -or $victoryEvent[0].type -ne 2 -or $victoryEvent[0].condition -ne $victoryEvent[0].source.operands[0]) { throw 'DR victory dialogue group mismatch' }
    $pose = @($stage.events | Where-Object { $_.source.type -eq 19 -and $_.source.operands[2] -eq 6 })
    if ($pose.Count -ne 1 -or $pose[0].type -ne 12 -or $pose[0].condition -ne 10 -or $pose[0].raw_operands.offset_5 -ne 2 -or $pose[0].raw_operands.offset_7 -ne 1 -or $pose[0].raw_operands.offset_9 -ne ($pose[0].source.operands[3] -band 3) -or $pose[0].branch_flag -ne $pose[0].source.operands[0]) { throw 'DR first-battle single-animation mapping mismatch' }
    $move = $stage.events | Where-Object { $_.source.type -eq 18 } | Select-Object -First 1
    if ($move.type -ne 7 -or $move.raw_operands.offset_5 -ne 1 -or $move.raw_operands.offset_7 -ne 5 -or $move.raw_operands.offset_9 -ne 20) { throw 'DR movement mapping mismatch' }
    $story = Get-Content -LiteralPath (Join-Path $output 'stage-102.json') -Raw | ConvertFrom-Json
    if ($story.route.next_stage -ne 401 -or $story.route.mode -ne 3) { throw 'DR story-to-battle connection mismatch' }
    $turn = $story.events | Where-Object { $_.source.type -eq 19 } | Select-Object -First 1
    if ($turn.type -ne 12 -or $turn.condition -ne 16 -or $turn.raw_operands.offset_7 -ne 1) { throw 'DR facing mapping mismatch' }
    if ($move.branch_flag -ne $move.raw_operands.offset_3 -or $turn.branch_flag -ne $turn.raw_operands.offset_3) { throw 'DR script trigger flag missing' }
    if (@($manifest.roles.key | Select-Object -Unique).Count -ne $manifest.roles.Count) { throw 'DR identity keys collide' }
    if (@($manifest.roles.runtime_id | Select-Object -Unique).Count -ne $manifest.roles.Count) { throw 'DR runtime role IDs collide' }
    foreach ($role in $manifest.roles) {
        if ($role.runtime_id -lt 16384 -or $role.runtime_id -gt 32767) { throw 'DR runtime role ID outside reserved signed-word namespace' }
    }
    foreach ($unit in $stage.units) {
        $identity = @($manifest.roles | Where-Object { $_.key -ceq $unit.role_key })
        if ($identity.Count -ne 1 -or $identity[0].runtime_id -ne $unit.runtime_id -or $unit.source_id -ne $unit.id) { throw 'DR unit identity mapping mismatch' }
        if ($unit.source_id -gt 0) {
            $reference = @($stage.role_references | Where-Object source_id -eq $unit.source_id)
            if ($reference.Count -ne 1 -or $reference[0].runtime_id -ne $unit.runtime_id -or $reference[0].role_key -cne $unit.role_key) { throw 'DR stage actor lookup mismatch' }
        }
    }
    $conflictingRoles = @($manifest.roles | Where-Object source_id -eq 63)
    if ($conflictingRoles.Count -lt 2 -or @($conflictingRoles.runtime_id | Select-Object -Unique).Count -ne $conflictingRoles.Count) { throw 'DR conflicting source identities were merged' }
    foreach ($event in $stage.events) {
        foreach ($line in $event.lines) {
            if ($line.speaker_key) {
                $identity = @($manifest.roles | Where-Object { $_.key -ceq $line.speaker_key })
                if ($identity.Count -ne 1 -or $identity[0].runtime_id -ne $line.runtime_speaker) { throw 'DR dialogue identity mapping mismatch' }
            }
        }
    }
    $first = [IO.File]::ReadAllText((Join-Path $output 'stage-1.json'))
    & (Join-Path $PSScriptRoot 'export-dr-route.ps1') @exportArgs -Stage @(102, 1, 101)
    if ($first -cne [IO.File]::ReadAllText((Join-Path $output 'stage-1.json'))) { throw 'DR identities depend on export stage order' }
    & (Join-Path $PSScriptRoot 'export-dr-route.ps1') @exportArgs -Stage 1
    if ($first -cne [IO.File]::ReadAllText((Join-Path $output 'stage-1.json'))) { throw 'DR identities depend on export subset' }
    & (Join-Path $PSScriptRoot 'export-dr-route.ps1') @exportArgs -Stage @(1, 101, 102)
    if ($first -cne [IO.File]::ReadAllText((Join-Path $output 'stage-1.json'))) { throw 'DR export is not deterministic' }
    & (Join-Path $PSScriptRoot 'export-dr-route.ps1') @exportArgs -Stage 3
    $deathStage = Get-Content -LiteralPath (Join-Path $output 'stage-3.json') -Raw | ConvertFrom-Json
    $death = @($deathStage.events | Where-Object { $_.source.type -eq 4 -and $_.source.operands[0] -eq 2 })
    if ($death.Count -ne 1 -or $death[0].type -ne 3 -or $death[0].condition -ne 2 -or $death[0].role_id -ne 19 -or $death[0].lines.Count -eq 0) { throw 'DR synchronous death dialogue mapping mismatch' }
    & (Join-Path $PSScriptRoot 'export-dr-route.ps1') @exportArgs -Stage 21
    $issues = (Get-Content -LiteralPath (Join-Path $output 'manifest.json') -Raw | ConvertFrom-Json).undecodable_text
    if ($issues.Count -eq 0 -or $issues[0].stage -ne 21 -or $issues[0].bytes[-1] -ne 161) { throw 'DR malformed text was not preserved as explicit bytes' }
    $rejected = $false
    try { & (Join-Path $PSScriptRoot 'export-dr-route.ps1') @exportArgs -Stage 103 } catch { $rejected = $true }
    if (-not $rejected) { throw 'Invalid stage accepted' }
    Write-Output 'PASS DR fourth-route export: roster, dialogue, NE movement/facing, stable identities, explicit gaps, deterministic output and invalid IDs'
} finally {
    foreach ($name in @('manifest.json', 'classes.json', 'actions.json', 'sequences.json', 'items.json', 'skills.json', 'maps.json', 'terrain.json', 'portraits.bin', 'portraits.pal', 'dialogue-ascii.bin', 'dialogue-index.bin', 'dialogue-glyphs.bin', 'map-resources.prg', 'map-resources.pal', 'terrain-names.bin', 'unmapped-summary.json', 'stage-1.json', 'stage-3.json', 'stage-21.json', 'stage-36.json', 'stage-101.json', 'stage-102.json')) {
        $path = Join-Path $output $name
        if (Test-Path -LiteralPath $path) { Remove-Item -LiteralPath $path }
    }
    if (Test-Path -LiteralPath $output) { Remove-Item -LiteralPath $output }
}
