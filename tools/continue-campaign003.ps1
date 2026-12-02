param(
    [Parameter(Mandatory=$true)][string]$Save,
    [int]$MaxStages = 112
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..\..").Path
$document = Join-Path $root 'S2NE\CAMPAIGN_RUN_003.md'
$controller = Join-Path $PSScriptRoot 'check-semantic-campaign.ps1'
$executable = Join-Path $root 'S2NE.exe'
[Text.Encoding]::RegisterProvider([Text.CodePagesEncodingProvider]::Instance)
$classEncoding = [Text.Encoding]::GetEncoding(950)
function Get-ClassLabel($unit) {
    if (!$unit.class_name_bytes) { throw "Missing class name for unit $($unit.name), class $($unit.class_id)" }
    $name = $classEncoding.GetString([byte[]]$unit.class_name_bytes).Trim([char]0).Trim()
    if (!$name) { throw "Empty class name for unit $($unit.name), class $($unit.class_id)" }
    return "$name ($($unit.class_id))"
}
for ($i = 0; $i -lt $MaxStages; $i++) {
    $log = Join-Path $root ('S2NE\out\campaign003-' + [Guid]::NewGuid().ToString('N') + '.log')
    & $controller -Save $Save -Executable $executable -BuiltInAutoBattle -ContinueStage -MaxStages 1 -MaxSteps 15000 -CheckpointEachTurn -ResponseCheckSeconds 60 *> $log
    $evidence = @(Select-String -LiteralPath $log -Pattern '^Evidence: (.+)$')
    if (!$evidence.Count) { throw "Missing controller evidence; see $log" }
    $run = $evidence[-1].Matches[0].Groups[1].Value.Trim()
    $result = Get-Content -LiteralPath (Join-Path $run 'result.json') -Raw | ConvertFrom-Json
    $lines = [Collections.Generic.List[string]]::new()
    foreach ($stage in $result.completed_stages) {
        $s = Get-Content -LiteralPath (Join-Path $run "stage-$stage-victory.json") -Raw | ConvertFrom-Json
        $lines.Add("`n## $stage / $($s.stage_name)`n")
        $lines.Add("原内置自动战斗，第$($s.turn)回合胜利。证据：``$run``。`n")
        $lines.Add('|人物|职业（ID）|等级/经验|HP/上限|MP|ST|状态|')
        $lines.Add('|---|---:|---:|---:|---:|---:|---:|')
        foreach ($u in @($s.units | Where-Object { $_.controllable })) {
            $lines.Add("|$($u.name)|$(Get-ClassLabel $u)|$($u.level)/$($u.xp)|$($u.hp)/$($u.max_hp)|$($u.mp)|$($u.st)|$($u.status_flags)|")
        }
        $lines.Add("`n实际出场的非玩家控制友方（不表示剧情身份友好；职业及ID、等级/经验、HP/上限、MP/ST、状态）：")
        foreach ($u in @($s.units | Where-Object { !$_.controllable -and !$_.hostile -and $_.present -and $_.hp -gt 0 -and ($_.status_flags -band 0xA0) -eq 0x80 })) {
            $lines.Add("- $($u.name)：$(Get-ClassLabel $u)，$($u.level)/$($u.xp)，$($u.hp)/$($u.max_hp)，$($u.mp)/$($u.st)，$($u.status_flags)。")
        }
        $lines.Add("`n未有效出场的非玩家控制友方记录（不计参战）：")
        foreach ($u in @($s.units | Where-Object { !$_.controllable -and !$_.hostile -and !($_.present -and $_.hp -gt 0 -and ($_.status_flags -band 0xA0) -eq 0x80) })) {
            $lines.Add("- $($u.name)：$(Get-ClassLabel $u)，$($u.level)/$($u.xp)，$($u.hp)/$($u.max_hp)，$($u.mp)/$($u.st)，$($u.status_flags)。")
        }
    }
    $lines.Add("`n执行结果：$($result.status)，$($result.reason)。实际后继：$($result.next_stage)。")
    $lines.Add('胜利槽4及每回合槽50在证据目录中；奖励金额、宝箱、新学和费用未独立核对，不记为已验证。后继槽50将由下一轮正常读取，失败不伪造续点。')
    Add-Content -LiteralPath $document -Value ($lines -join "`r`n") -Encoding utf8
    Write-Output "BRIEF completed=$($result.completed_stages -join ',') next=$($result.next_stage) status=$($result.status) evidence=$run"
    if ($result.status -ne 'passed' -or !$result.next_stage) { throw "Campaign stopped for review: $($result.reason); $run" }
    $Save = Join-Path $run 'session\SAVE\UJ50.SAV'
    if (!(Test-Path -LiteralPath $Save)) { throw "Missing confirmed continuation checkpoint: $Save" }
    if ($result.next_stage -eq 261) {
        Write-Output "SPECIAL STRATEGY REQUIRED stage=261 save=$Save; automatic continuation stopped before first attempt"
        break
    }
}
