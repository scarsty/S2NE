param(
    [Parameter(Mandatory=$true)][string]$Save,
    [string]$Executable = "$PSScriptRoot\..\out\x64\Release\S2NE.exe",
    [string]$ResourceDirectory = "$PSScriptRoot\..\..",
    [int]$MaxSteps = 200,
    [switch]$VerifyExperienceAssistance,
    [switch]$ContinueStage,
    [int]$ResponseCheckSeconds = 15,
    [int]$NoProgressSeconds = 60,
    [int]$ReviewTurn = 50,
    [int]$MaxStages = 1,
    [int]$CheckpointSlot = 50,
    [switch]$CheckpointEachTurn,
    [switch]$Visible,
    [switch]$BuiltInAutoBattle,
    [switch]$DeclineStage80Box,
    [switch]$Campaign002,
    [switch]$ReleaseStage75Threat,
    [switch]$StopAfterPromotion,
    [switch]$ReleaseStage77Evacuation,
    [switch]$EmergencyStage78Escape,
    [switch]$CoordinatedStage78,
    [switch]$GlobalRouteStage78,
    [switch]$SuspendTreasure,
    [switch]$Stage89Preparation,
    [int]$PauseAtTurn=0,
    [switch]$Stage93CooperativePreparation,
    [switch]$Stage96GuardCircle,
    [switch]$Stage97Rescue,
    [switch]$Stage98Preparation,
    [switch]$Stage101Protection,
    [switch]$DynamicWeakProtection,
    [switch]$AdvanceFrontline
)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\campaign002-branch.ps1"
if ($Campaign002 -and ($VerifyExperienceAssistance -or $BuiltInAutoBattle)) { throw 'Campaign002 forbids unapproved experience assistance and built-in automatic battle' }
if ($ResponseCheckSeconds -lt 1 -or $ResponseCheckSeconds -gt 180) { throw 'ResponseCheckSeconds must be between 1 and 180' }
if ($NoProgressSeconds -lt 1) { throw 'NoProgressSeconds must be positive' }
if ($MaxStages -lt 1) { throw 'MaxStages must be positive' }
if ($CheckpointEachTurn -and ($CheckpointSlot -lt 5 -or $CheckpointSlot -gt 50 -or $CheckpointSlot -in @(2, 3, 4))) { throw 'CheckpointSlot must be a dedicated ordinary slot in range 5..50; slots 2, 3, and 4 are reserved' }
$root = (Resolve-Path "$PSScriptRoot\..\..").Path
$run = Join-Path $root ('S2NE\out\semantic-campaign-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $run | Out-Null
$info = [Diagnostics.ProcessStartInfo]::new()
$info.FileName = (Resolve-Path $Executable).Path
$resources = (Resolve-Path -LiteralPath $ResourceDirectory).Path
$info.Arguments = "--stdio `"$resources`" --save-root `"$run\session`" --load `"$((Resolve-Path $Save).Path)`""
if (!$Visible) { $info.Arguments += ' --headless-speed' }
$info.UseShellExecute = $false
$info.RedirectStandardInput = $true
$info.RedirectStandardOutput = $true
$info.RedirectStandardError = $true
if (!$Visible) {
    $info.Environment['SDL_VIDEODRIVER'] = 'dummy'
    $info.Environment['SDL_AUDIODRIVER'] = 'dummy'
}
$game = [Diagnostics.Process]::Start($info)
$errors = $game.StandardError.ReadToEndAsync()
$sequence = 0
$clock = [Diagnostics.Stopwatch]::StartNew()
$log = [IO.StreamWriter]::new((Join-Path $run 'interaction.jsonl'), $false, [Text.UTF8Encoding]::new($false))
$result = [ordered]@{status='blocked'; source=(Resolve-Path $Save).Path; source_sha256=(Get-FileHash $Save).Hash; executable_sha256=(Get-FileHash $info.FileName).Hash; requests=0; elapsed_ms=0; reason='step budget exhausted'}
$movedTurns = @{}
$assistedCharacters = @{}
$visitedCells = @{}
$deploymentChecked = $false
$pendingSkillEvidence = $null
$paidSkills = @{}
$innChecked = $false
$progressClock = [Diagnostics.Stopwatch]::StartNew()
$lastProgress = ''
$checkpointTurn = $null
$checkpointStage = $null
$checkpointHashes = @()
$checkpointDirectory = $null
[Text.Encoding]::RegisterProvider([Text.CodePagesEncodingProvider]::Instance)
$textEncoding = [Text.Encoding]::GetEncoding(950)
$objectiveReported = $null
$completedStages = @()
$pendingAttack = $null
$ineffectiveAttacks = @{}
$unpaidSkills = @{}
$objectiveHistory = @{}
$promotionHistory = @{}
$movementHistory = @{}
$exitRouteHistory = $null
$automaticPromotionChecks = @{}
$script:requestPending = $false
$script:awaitClock = [Diagnostics.Stopwatch]::new()
$script:lastNarrative = ''
$churchChecked = $false
$automaticFingerprint = ''
$automaticUnchanged = 0
$protectionBuffs = @{}
function IsOriginalFailureTarget($state, $index) {
    $unit=$state.units[$index]
    if(!$unit.name_bytes-or!$state.objectives.defeat_bytes){return $false}
    $name=$textEncoding.GetString([byte[]]$unit.name_bytes)
    $failure=$textEncoding.GetString([byte[]]$state.objectives.defeat_bytes)
    return $name.Length-gt0-and$failure.Contains($name)
}
function NeedsWeakProtection($state, $index) {
    $unit=$state.units[$index]
    return $index-in@(5,6,7,8)-or($index-ne0-and((IsOriginalFailureTarget $state $index)-or$unit.hp-lt$unit.max_hp*0.4))-or($state.stage-eq109-and$index-eq12)
}
function IsObjectiveTarget($unit) {
    $name = $textEncoding.GetString([byte[]]$unit.name_bytes)
    # Original objective text uses 宮廷, while the unit resource uses 宮庭.
    return $name.Length -gt 0 -and $victoryText.Replace('宮廷','宮庭').Contains($name)
}
function HasHealingSkill($unit) {
    return @($unit.known_skills | Where-Object { $_.id -eq 1 }).Count -gt 0
}
function IsExternalHealer($unit, $objective) {
    return $unit.hostile -and $unit.present -and $unit.hp -gt 0 -and !$objective -and (HasHealingSkill $unit)
}
function IsProtectedNatalia($unit) {
    if ($Campaign002) { return $false }
    $name = $textEncoding.GetString([byte[]]$unit.name_bytes)
    return !$unit.hostile -and $unit.id -eq 1 -and $name -eq '娜塔莉雅'
}
function CombatFingerprint($state) {
    return (@($state.units | Select-Object index,hp,mp,st,ap,x,y,present,action_state) | ConvertTo-Json -Depth 5 -Compress)
}
function Test-AssistanceBoundary($state, [switch]$AllowGrowth) {
    if ($state.scene -ne 'battle' -or $state.computer_actions -or $state.movement_active -or $state.combat_feedback_active -or $state.campaign_rewards -or $state.reward_report -or $state.campaign_defeated -or $state.dialogue -or $state.choosing) { return $false }
    if ($AllowGrowth -and $state.modal -in @('growth','learning','experience')) { return $true }
    return $state.modal -eq 'none' -and $state.battle_state -eq 0
}
function HexDistance($from, $to) {
    return [math]::Max([math]::Abs(2*($from.x-$to.x)+($from.y-band 1)-($to.y-band 1)), [math]::Abs($from.y-$to.y))
}
function OriginalRouteDistances($edges, $goals) {
    $reverse=@{}
    foreach($edge in $edges){
        $to="$($edge[2]),$($edge[3])"
        if(!$reverse.ContainsKey($to)){$reverse[$to]=[Collections.Generic.List[object]]::new()}
        $reverse[$to].Add($edge)
    }
    function script:HealerExposure($point, $fields) {
        $count = 0
        foreach ($field in $fields) {
            foreach ($cell in $field.cells) {
                if ((HexDistance $point $cell) -le $field.range) { $count++; break }
            }
        }
        return $count
    }
    $dist=@{};$queue=[Collections.Generic.PriorityQueue[string,int]]::new()
    foreach($goal in $goals){$key="$($goal.x),$($goal.y)";$dist[$key]=0;$queue.Enqueue($key,0)}
    while($queue.Count){
        $key=$queue.Dequeue()
        foreach($edge in $reverse[$key]){
            if(!$edge){continue}
            $from="$($edge[0]),$($edge[1])";$cost=$dist[$key]+$edge[4]
            if(!$dist.ContainsKey($from)-or$cost-lt$dist[$from]){$dist[$from]=$cost;$queue.Enqueue($from,$cost)}
        }
    }
    return ,$dist
}
function Stage17Objective($state) {
    return @($state.units | Where-Object { $_.hostile -and $_.present -and $_.hp -gt 0 -and (IsObjectiveTarget $_) }) | Select-Object -First 1
}
function SafeHealerPosition($state, $actor) {
    $unit=$state.units[$actor]
    $legal=@($state.reachable_cells)+@([pscustomobject]@{x=$unit.x;y=$unit.y})
    $fields=@()
    foreach($foe in @($state.units|Where-Object{$_.hostile-and$_.present-and$_.hp-gt0})){
        $g=Send @{cmd='observe_movement_graph';index=$foe.index;occupied=$true}
        $edges=@($g.movement_graph|ForEach-Object{,@($_[2],$_[3],$_[0],$_[1],$_[4])})
        $dist=OriginalRouteDistances $edges @($foe)
        $cells=@($dist.Keys|Where-Object{$dist[$_]-le$g.movement_budget}|ForEach-Object{$xy=$_-split',';[pscustomobject]@{x=[int]$xy[0];y=[int]$xy[1]}})
        $fields += [pscustomobject]@{cells=$cells;range=$g.maximum_action_range}
    }
    $guards=@($state.units|Where-Object{$_.controllable-and$_.hp-gt0-and($_.status_flags-band0xA0)-eq0x80-and$_.index-ne$actor-and$_.index-in@(0,2,4)})
    if($DynamicWeakProtection){
        $near=@($legal|Where-Object{$p=$_;@($guards|Where-Object{(HexDistance $p $_)-le8}).Count-gt0})
        if($near.Count){$legal=$near}
    }
    $cell=$legal|Sort-Object {HealerExposure $_ $fields},{ $p=$_;($guards|ForEach-Object{HexDistance $p $_}|Measure-Object -Minimum).Minimum}|Select-Object -First 1
    @{stage=$state.stage;turn=$state.turn;actor=$actor;from=@{x=$unit.x;y=$unit.y};destination=$cell;exposure=(HealerExposure $cell $fields);guards=$guards}|ConvertTo-Json -Depth 6 -Compress|Add-Content "$run\healer-preaction-safety.jsonl"
    return $cell
}
function Stage17StrikeTeam($state) {
    return @($state.units | Where-Object { $_.controllable -and $_.present -and $_.hp -gt 0 -and (($_.status_flags -band 0x80) -ne 0) -and (($_.status_flags -band 0x20) -eq 0) } | Sort-Object -Descending attack)
}
function HeightDelta($actor, $target) {
    return [math]::Abs([int]$actor.height - [int]$target.height)
}
function CombatTargetScore($actor, $target, $objective) {
    $heightDelta = HeightDelta $actor $target
    $score = 1000 - (100 * $heightDelta) - (10 * (HexDistance $actor $target))
    if ($target.height -le $actor.height) { $score += 250 }
    if ($target.height -lt $actor.height) { $score += 150 }
    if ($target.height -gt $actor.height) { $score -= 250 }
    if (IsExternalHealer $target $false) { $score += 2000 }
    if (IsProtectedNatalia $target) { $score -= 5000 }
    $score += [math]::Max(0, 1000 - [int]$target.hp)
    if ($Campaign002 -and $script:s.stage -eq 89 -and !($script:s.units[0].abilities-band0x40000)) {
        $ward=$script:s.units[6]
        $score += 20000 - 500 * (HexDistance $target $ward)
    }
    if ($objective) { $score += 10000 }
    if ($Campaign002 -and $script:s.stage -eq 77) {
        $civilians = @($script:s.units | Where-Object { !$_.hostile -and !$_.controllable -and $_.present -and $_.hp -gt 0 })
        if (@($civilians | Where-Object { (HexDistance $_ $target) -le 8 }).Count) { $score += 5000 }
    }
    return $score
}
function ChooseCombatTarget($state, $actorIndex, $candidates, $allowObjective) {
    $actor = $state.units[$actorIndex]
    $objective = $null
    if ($allowObjective) { $objective = Stage17Objective $state }
    return @($candidates | Where-Object { $_ -ne $actorIndex } | ForEach-Object {
        $candidate = $state.units[$_]
        [pscustomobject]@{ index=$_; score=(CombatTargetScore $actor $candidate ($objective -and $_ -eq $objective.index)) }
    } | Sort-Object -Property score -Descending | Select-Object -First 1).index
}
function ChooseItemCollector($state) {
    if ($CoordinatedStage78 -and $state.stage -eq 78) { return $null }
    if ($Campaign002) { return @($state.units | Where-Object { $_.id -eq 2 -and $_.controllable -and $_.hp -gt 0 -and ($_.status_flags -band 0xA0) -eq 0x80 } | Select-Object -First 1).index }
    if ($state.item_cells -and @($state.item_cells).Count -gt 0) {
        return @($state.units | Where-Object { $_.controllable -and $_.present -and $_.hp -gt 0 -and ($_.status_flags -band 0xA0) -eq 0x80 -and !(IsProtectedNatalia $_) } | Sort-Object { $u=$_; ($state.item_cells | ForEach-Object { HexDistance $u $_ } | Measure-Object -Minimum).Minimum } | Select-Object -First 1).index
    }
    return $null
}
function Send($request) {
    if ($Campaign002 -and !$SuspendTreasure -and $script:s.stage -eq 89 -and $script:s.item_cells.Count -gt 0 -and $request.cmd -in @('target_select','skill_area_select') -and @($script:s.units|Where-Object{$_.hostile-and$_.present-and$_.hp-gt0}).Count -eq 1) {
        throw 'Stage89 final enemy held before attack: evaluate Baoer and party threat before collecting remaining treasures'
    }
    if ($Campaign002 -and !$CoordinatedStage78 -and !$EmergencyStage78Escape -and $script:s.stage -eq 78 -and $script:s.item_cells.Count -gt 0) {
        if ($request.cmd -eq 'move_select' -and $script:s.selected -eq 0 -and @($script:s.exit_cells | Where-Object { $_.x -eq $request.x -and $_.y -eq $request.y }).Count) { throw 'Stage78 escape deferred: review remaining treasure route and actual safety budget' }
        if ($request.cmd -in @('target_select','skill_area_select') -and @($script:s.units | Where-Object { $_.hostile -and $_.present -and $_.hp -gt 0 }).Count -eq 1) { throw 'Stage78 last enemy boundary: review safe treasure collection before final attack' }
    }
    if ($Campaign002 -and !$ReleaseStage77Evacuation -and $script:s.stage -eq 77 -and $request.cmd -eq 'move_select' -and $script:s.selected -eq 0 -and $script:s.item_cells.Count -gt 0) {
        if (@($script:s.exit_cells | Where-Object { $_.x -eq $request.x -and $_.y -eq $request.y }).Count) { throw 'Stage77 evacuation boundary: review civilian survival, reinforcement budget and outstanding treasures before completing escape' }
    }
    if ($Campaign002 -and !$ReleaseStage75Threat -and $script:s.stage -eq 75 -and $script:s.item_cells.Count -gt 0) {
        $targets = @()
        if ($request.cmd -eq 'target_select') { $targets = @($request.index) }
        if ($request.cmd -eq 'skill_area_select') { $targets = @($script:s.skill_cells | Where-Object { $_.x -eq $request.x -and $_.y -eq $request.y } | ForEach-Object { $_.targets }) }
        if (@($targets | Where-Object { (IsObjectiveTarget $script:s.units[$_]) -and $script:s.units[$_].hp -lt 150 }).Count) { throw 'Stage75 wounded objective strike deferred for treasure/safety review; legal turn checkpoint retained; do not blindly leave threatening guard alive' }
    }
    if ($Campaign002 -and $request.cmd -eq 'move_select' -and $script:s.selected -ge 0) {
        $key = "$($script:s.stage):$($script:s.selected)"
        $destination = "$($request.x),$($request.y)"
        $history = @($movementHistory[$key])
        $resources = (@($script:s.units | Select-Object index,hp,mp,st,present) | ConvertTo-Json -Compress)
        if ($history.Count -ge 2 -and $history[-2].destination -eq $destination) {
            $reason = 'resource or survival changes permit threat-driven repositioning'
            if ($history[-2].resources -eq $resources) { $reason = 'no HP/MP/ST/survival change; pause for alternate route or target diagnosis' }
            @{stage=$script:s.stage;turn=$script:s.turn;actor=$key;destination=$destination;reason=$reason} | ConvertTo-Json -Compress | Add-Content (Join-Path $run 'path-diagnostics.jsonl') -Encoding utf8
            if ($history[-2].resources -eq $resources) { throw "Campaign002 path reversal without combat progress: actor=$key destination=$destination; checkpoint retained; route diagnosis required" }
        }
        $movementHistory[$key] = @($history | Select-Object -Last 2) + @{destination=$destination;resources=$resources}
    }
    if ($Campaign002 -and $request.cmd -eq 'assist_experience') { throw 'Campaign002 has no assistance authorization' }
    if ($request.cmd -in @('key','mouse') -and !($BuiltInAutoBattle -and $request.cmd -eq 'key' -and $request.key -eq 'Return')) { throw 'Semantic acceptance forbids key/mouse' }
    $script:sequence++
    $request.id = $script:sequence
    $game.StandardInput.WriteLine(($request | ConvertTo-Json -Depth 20 -Compress))
    $game.StandardInput.Flush()
    $script:requestPending = $true
    $read = $game.StandardOutput.ReadLineAsync()
    $responseClock = [Diagnostics.Stopwatch]::StartNew()
    while ($true) {
        if ($responseClock.Elapsed.TotalSeconds -ge $ResponseCheckSeconds) { throw "Response timeout after $ResponseCheckSeconds seconds; request not retried" }
        $wait_ms = [math]::Max(1, $ResponseCheckSeconds*1000-$responseClock.ElapsedMilliseconds)
        if (!$read.Wait($wait_ms)) {
            $game.Refresh()
            Write-Host "Response check: id=$script:sequence cmd=$($request.cmd) elapsed_ms=$($responseClock.ElapsedMilliseconds) exited=$($game.HasExited); no input retried"
            if ($game.HasExited) { throw 'Game exited while awaiting response' }
            [IO.File]::WriteAllText((Join-Path $run "timeout-request-$script:sequence.json"), ($request | ConvertTo-Json -Depth 20), [Text.UTF8Encoding]::new($false))
            throw "Response timeout after $ResponseCheckSeconds seconds; request not retried"
        }
        if ([string]::IsNullOrWhiteSpace($read.Result)) { throw 'Game exited before response' }
        $responseText = $read.Result
        if (!$responseText.TrimStart().StartsWith('{')) {
            $jsonStart = $responseText.IndexOf('{"')
            if ($jsonStart -gt 0) {
                Add-Content (Join-Path $run 'stdout-non-json.log') $responseText.Substring(0, $jsonStart) -Encoding utf8
                $responseText = $responseText.Substring($jsonStart)
            }
        }
        try { $response = ConvertFrom-Json $responseText -ErrorAction Stop }
        catch {
            Add-Content (Join-Path $run 'stdout-non-json.log') $read.Result -Encoding utf8
            $read = $game.StandardOutput.ReadLineAsync()
            continue
        }
        if ($response.id -ne $script:sequence) {
            Add-Content (Join-Path $run 'stdout-unmatched-json.log') $read.Result -Encoding utf8
            $read = $game.StandardOutput.ReadLineAsync()
            continue
        }
        break
    }
    $script:requestPending = $false
    $log.WriteLine((@{request=$request;response=$response} | ConvertTo-Json -Depth 100 -Compress))
    $log.Flush()
    if ($response.id -ne $script:sequence) { throw 'Response sequence mismatch' }
    if (!$response.ok) {
        if ($request.cmd -eq 'promotion_open' -and $response.error -eq 'original promotion conditions not met' -and $response.state.modal -in @('experience','growth','learning')) {
            Write-Host "Promotion interrupted by original reward boundary: modal=$($response.state.modal); observing without replay"
        } elseif ($request.cmd -in @('battle_confirm','battle_cancel') -and $response.error -eq 'battle confirmation unavailable in current state' -and $response.state.modal -in @('experience','growth','learning')) {
            Write-Host "Battle input interrupted by original reward boundary: modal=$($response.state.modal); observing without replay"
        } elseif ($request.cmd -eq 'end_turn' -and $response.error -eq 'end turn requires idle player battle' -and $response.state.computer_actions) {
            Write-Host 'Player boundary advanced to computer actions before end_turn; observing returned state without replay'
        } elseif ($request.cmd -eq 'rewards_confirm' -and $response.error -eq 'reward report unavailable' -and !$response.state.reward_report -and !$response.state.blocker) {
            Write-Host 'Reward media completed before confirmation; observing returned state without replay'
        } elseif ($request.cmd -eq 'await_state' -and $response.postcondition_met -eq $false -and $response.error -like 'state mismatch:*') {
            if ($response.state.response_required -and ($response.state.dialogue -or $response.state.choosing -or $response.state.modal -in @('experience','growth','learning'))) {
                Write-Host "Await interrupted by original response boundary: modal=$($response.state.modal) choice=$($response.state.choosing)"
                $script:awaitClock.Reset()
            } else {
                Write-Host "Bounded await exhausted: $($response.error); observing partial state, no action replayed"
                if (!$script:awaitClock.IsRunning) { $script:awaitClock.Restart() }
                if ($script:awaitClock.Elapsed.TotalSeconds -ge $NoProgressSeconds) { throw "Repeated bounded awaits exceeded $NoProgressSeconds seconds without reaching a response boundary; suspected stall, stopped with partial state" }
            }
        } else { throw "Rejected request: $($response.error)" }
    } else { $script:awaitClock.Reset() }
    $state = $response.state
    if ($response.PSObject.Properties.Name -contains 'saved_slot') { $state | Add-Member -NotePropertyName saved_slot -NotePropertyValue $response.saved_slot -Force }
    if ($state.dialogue) {
        $identity = "$($state.stage):$($state.story_event):$($state.story_line):$($state.dialogue.page):$($state.choosing)"
        if ($identity -ne $script:lastNarrative) {
            $script:lastNarrative = $identity
            $name = $textEncoding.GetString([byte[]]$state.dialogue.name_bytes)
            $text = $textEncoding.GetString([byte[]]$state.dialogue.text_bytes)
            Write-Host "STORY stage=$($state.stage) event=$($state.story_event) speaker=$name text=$text"
            foreach ($choice in $state.choices) { Write-Host "CHOICE index=$($choice.index) text=$($textEncoding.GetString([byte[]]$choice.text_bytes))" }
        }
    }
    if ($state.modal -eq 'experience') { Write-Host "EXPERIENCE award=$($state.experience_award)" }
    return $state
}
try {
    $s = Send @{cmd='observe'}
    $s = Send @{cmd='await_state'; expect_after=@{computer_actions=$false; battle_intro=$false; dialogue_scrolling=$false}; max_frames=2000}
    $initialStage = $s.stage
    if ($GlobalRouteStage78 -and (!$CoordinatedStage78 -or $s.stage-ne78)) { throw 'GlobalRouteStage78 requires coordinated stage78 source' }
    $combatStage = $null
    :campaignLoop for ($step=0; $step -lt $MaxSteps -or ($ContinueStage -and $s.turn -le $ReviewTurn); $step++) {
        if ($Campaign002 -and $result.victory_stage -and $s.stage -ne $result.victory_stage) {
            $s | ConvertTo-Json -Depth 100 | Set-Content (Join-Path $run 'automatic-story-transition.json') -Encoding utf8
            $result.status = 'passed'
            $result.reason = 'Original reward advanced automatically to a story stage; stopped before responding to next stage'
            break
        }
        if ($s.modal -eq 'spirit_sight') { $s = Send @{cmd='spirit_sight_confirm'}; continue }
        if ($s.modal -in @('growth','learning','experience')) { $s = Send @{cmd='growth_confirm'}; continue }
        if ($s.choosing) {
            if($Campaign002-and$s.stage-eq89-and$s.story_event-eq7){$s=Send @{cmd='story_choose';index=0};continue}
            if ($Campaign002 -and $s.stage -eq 78 -and $s.story_event -eq 3) {
                $s = Send @{cmd='story_choose';index=1}
                continue
            }
            if ($Campaign002 -and $s.stage -eq 74 -and $s.story_event -eq 2) {
                $s = Send @{cmd='story_choose';index=0}
                continue
            }
            if ($Campaign002 -and $s.stage -eq 165 -and $s.story_event -eq 1) {
                $routeChoice=@($s.choices|Where-Object{$textEncoding.GetString([byte[]]$_.text_bytes)-match'軍港'})
                if($routeChoice.Count-ne1){throw 'Reviewed original military-port choice not unique'}
                $s=Send @{cmd='story_choose';index=$routeChoice[0].index};continue
            }
            if($Campaign002-and$s.stage-eq106-and$s.story_event-eq5){
                $weaponChoice=@($s.choices|Where-Object{$textEncoding.GetString([byte[]]$_.text_bytes)-match'取用.*銷毀'})
                if($weaponChoice.Count-ne1){throw 'Reviewed port weapon choice not unique'}
                $s=Send @{cmd='story_choose';index=$weaponChoice[0].index};continue
            }
            if ($Campaign002) { throw 'Campaign002 requires original guide and text review before each unmapped story choice' }
            if ($s.stage -eq 17 -and $s.story_event -eq 5) {
                Write-Host 'STORY CHOICE stage17 event5: cooperate with the Xi people (original option 2)'
                $s = Send @{cmd='story_choose'; index=1}
                continue
            }
            if ($DeclineStage80Box -and $s.stage -eq 80 -and $s.story_event -eq 1) {
                $s = Send @{cmd='story_choose'; index=1}
                continue
            }
            if (@($s.choices).Count -eq 0) { throw 'Original story choice has no observable options' }
            Write-Host 'STORY CHOICE unmapped route: selecting original option 1 as the explicit campaign default'
            $s = Send @{cmd='story_choose'; index=0}
            continue
        }
        if ($s.modal -eq 'temporary_text') {
            $s = Send @{cmd='wait'; ms=1000}
            continue
        }
        if ($s.response_required -and $s.dialogue -and !$s.choosing -and !$s.dialogue_scrolling) {
            $command = 'dialogue_advance'
            if ($s.text_revealing) { $command = 'dialogue_reveal' }
            $s = Send @{cmd=$command; expect_before=@{scene=$s.scene; prologue_phase=$s.prologue_phase}}
            continue
        }
        $result.stage = $s.stage
        $result.modal = $s.modal
        $result.phase = $s.prologue_phase
        if ($CheckpointEachTurn -and $s.scene -eq 'battle' -and $s.modal -eq 'none' -and !$s.computer_actions -and !$s.movement_active -and !$s.combat_feedback_active -and (!$checkpointTurn -or $checkpointTurn -ne $s.turn -or $checkpointStage -ne $s.stage)) {
            if ($null -eq $checkpointDirectory) { $checkpointDirectory = Join-Path $run 'checkpoints'; New-Item -ItemType Directory -Force -Path $checkpointDirectory | Out-Null }
            $checkpointResponse = Send @{cmd='save_checkpoint'; slot=$CheckpointSlot}
            if (!$checkpointResponse.saved_slot -or [int]$checkpointResponse.saved_slot -ne $CheckpointSlot) { throw "Checkpoint response did not confirm dedicated slot $CheckpointSlot" }
            $sourceCheckpointPath = Join-Path $run "session\SAVE\UJ$('{0:D2}' -f $CheckpointSlot).SAV"
            if ([int]$s.campaign -eq 4) { $sourceCheckpointPath = Join-Path $run "session\content\SAVE\UJ$('{0:D2}' -f $CheckpointSlot).SAV" }
            if (!(Test-Path -LiteralPath $sourceCheckpointPath)) { throw "Per-turn checkpoint missing: $sourceCheckpointPath" }
            $checkpointPath = Join-Path $checkpointDirectory "stage$([int]$s.stage)-turn$([int]$s.turn).SAV"
            if (Test-Path -LiteralPath $checkpointPath) { throw "Checkpoint path already exists: $checkpointPath" }
            Copy-Item -LiteralPath $sourceCheckpointPath -Destination $checkpointPath -Force:$false
            $checkpointHash = (Get-FileHash -LiteralPath $checkpointPath -Algorithm SHA256).Hash
            $checkpointHashes += [pscustomobject]@{stage=[int]$s.stage; turn=[int]$s.turn; slot=$CheckpointSlot; path=$checkpointPath; sha256=$checkpointHash}
            $checkpointHashes | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $run 'turn-checkpoints.json') -Encoding utf8
            $savedBytes = [IO.File]::ReadAllBytes($checkpointPath)
            if ((Get-FileHash -LiteralPath $checkpointPath -Algorithm SHA256).Hash -ne $checkpointHash) { throw "Checkpoint hash changed after copy: $checkpointPath" }
            $checkpointTurn = $s.turn
            $checkpointStage = $s.stage
            $s = $checkpointResponse
            if($PauseAtTurn-gt0-and$s.turn-ge$PauseAtTurn){$result.reason='Planned tactical review at original saved boundary';break campaignLoop}
        }
        $progress = @{
            stage=$s.stage
            story_event=$s.story_event
            story_line=$s.story_line
            phase=$s.prologue_phase
            units=@($s.units | Select-Object index,hp,mp,st,ap,x,y,present,action_state)
        } | ConvertTo-Json -Depth 10 -Compress
        if ($progress -ne $lastProgress) {
            $lastProgress = $progress
            $progressClock.Restart()
        } elseif ($s.response_required -and $progressClock.Elapsed.TotalSeconds -ge $NoProgressSeconds) {
            $result.reason = "No substantive progress for $NoProgressSeconds seconds; stopped for objective/controller review, not declared a game deadlock"
            $result.diagnostic = @{turn=$s.turn; selected=$s.selected; battle_state=$s.battle_state; interaction=$s.interaction; objectives=$s.objectives; exit_cells=$s.exit_cells; living_enemies=@($s.units | Where-Object { $_.hostile -and $_.present -and $_.hp -gt 0 } | Select-Object index,hp,x,y)}
            Write-Host $result.reason
            break
        }
        if ($step % 25 -eq 0) { Write-Host "step=$step stage=$($s.stage) turn=$($s.turn) modal=$($s.modal) requests=$script:sequence" }
        if ($s.objectives -and $objectiveReported -ne $s.stage) {
            $s | ConvertTo-Json -Depth 100 | Set-Content -LiteralPath (Join-Path $run "stage-$($s.stage)-entry.json") -Encoding utf8
            $victoryText = $textEncoding.GetString([byte[]]$s.objectives.victory_bytes)
            $defeatText = $textEncoding.GetString([byte[]]$s.objectives.defeat_bytes)
            Write-Host "Stage $($s.stage) victory: $victoryText defeat: $defeatText"
            Write-Host "ENTRY BRIEF stage=$($s.stage) turn=$($s.turn) built_in_auto=$BuiltInAutoBattle source=$Save"
            $result.objectives = @{victory=$victoryText; defeat=$defeatText}
            $objectiveReported = $s.stage
        }
        if ($s.scene -eq 'battle' -and $s.response_required -and $s.objectives) {
            $targets = @($s.units | Where-Object { $_.hostile -and $_.present -and $_.hp -gt 0 -and (IsObjectiveTarget $_) })
            foreach ($target in $targets) {
                $key = "$($s.stage):$($target.index)"
                $previous = $objectiveHistory[$key]
                if (!$previous -or $previous.turn -ne $s.turn) {
                    $flat = 0
                    $enemyCount = @($s.units | Where-Object { $_.hostile -and $_.present -and $_.hp -gt 0 }).Count
                    $distance = ($s.units | Where-Object { $_.controllable -and $_.present -and $_.hp -gt 0 } | ForEach-Object { [math]::Max([math]::Abs(2*($_.x-$target.x)+($_.y-band 1)-($target.y-band 1)),[math]::Abs($_.y-$target.y)) } | Measure-Object -Minimum).Minimum
                    if ($previous -and $target.hp -eq $previous.hp -and $enemyCount -ge $previous.enemies -and $distance -ge $previous.distance -and (CombatFingerprint $s) -eq $previous.fingerprint) { $flat = $previous.flat + 1 }
                    $sample = @{stage=$s.stage; turn=$s.turn; target=$target.index; hp=$target.hp; max_hp=$target.max_hp; x=$target.x; y=$target.y; flat=$flat; enemies=$enemyCount; distance=$distance}
                    $objectiveHistory[$key] = $sample
                    $sample.fingerprint = CombatFingerprint $s
                    $sample.self_healing = HasHealingSkill $target
                    $sample.external_healers = @($s.units | Where-Object { $_.hostile -and $_.present -and $_.hp -gt 0 -and $_.index -ne $target.index -and (HasHealingSkill $_) } | Select-Object index,hp,mp)
                    $sample | ConvertTo-Json -Compress | Add-Content -LiteralPath (Join-Path $run 'objective-hp.jsonl') -Encoding utf8
                    Write-Host "Objective HP: stage=$($s.stage) turn=$($s.turn) target=$($target.index) hp=$($target.hp)/$($target.max_hp) unchanged_turns=$flat"
                    $externalHealer = @($sample.external_healers).Count -gt 0
                    $selfHealing = HasHealingSkill $target
                    $previousHp = if ($previous) { $previous.hp } else { $target.hp }
                    if ($target.hp -gt $previousHp -and ($externalHealer -or $selfHealing)) {
                        $result.objective_recoveries = @($result.objective_recoveries | Where-Object { $null -ne $_ }) + $sample
                        Write-Host "Objective recovery classified: self=$selfHealing external=$externalHealer"
                    }
                    if ($s.turn -ge 50 -and $previous -and !$selfHealing -and $target.hp -gt $previous.hp) {
                        $result.objective_diagnostic = @{previous=$previous; current=$sample; state=$s}
                        $s | ConvertTo-Json -Depth 100 | Set-Content -LiteralPath (Join-Path $run 'objective-diagnostic.json') -Encoding utf8
                        Write-Warning 'Objective HP increased without an identified self-healing skill at turn 50 or later; diagnostic recorded, continuing campaign'
                    }
                }
            }
        }
        if ($null -eq $combatStage -and $s.scene -eq 'battle') { $combatStage = $s.stage }
        if ($null -ne $combatStage -and $s.stage -ne $combatStage -and $s.scene -eq 'battle') {
            $result.reason = 'Reached following stage; full required interaction coverage still needs separate verification'
            $result.next_stage = $s.stage
            if ($ContinueStage -and $result.victory_stage -eq $combatStage) {
                $result.status = 'passed'
                $result.reason = 'Original stage victory and following stage reached; not full interaction coverage'
                if ($completedStages.Count -lt $MaxStages) {
                    $combatStage = $null
                    $objectiveReported = $null
                    $victoryText = ''
                    $result.status = 'blocked'
                    $result.reason = 'Following stage in progress'
                    $movedTurns = @{}
                    $visitedCells = @{}
                    $ineffectiveAttacks = @{}
                    $pendingAttack = $null
                    continue
                }
            }
            if ($result.victory_stage -eq $combatStage -and $result.deployment_cancel_retry -and $result.shop_purchase_verified -and $result.inn_return_verified -and $result.area_selection -and $paidSkills.ContainsKey([int]$result.area_selection.skill)) {
                $result.status = 'passed'
                $result.reason = 'Continuous assisted stage acceptance passed; not a claim of complete game equivalence'
            }
            break
        }
        if ($s.campaign_defeated) {
            $result.reason = 'Original campaign defeat reached'
            for ($i=0; $i -lt 10 -and $s.campaign_defeated; $i++) { $s = Send @{cmd='await_state'; expect_after=@{campaign_defeated=$false}; max_frames=120} }
            $result.defeat_return_scene = $s.scene
            break
        }
        if ($s.stage -eq 17 -and !$result.stage17_entry_checked -and $s.scene -eq 'battle' -and $s.turn -eq 1 -and $s.modal -eq 'none') {
            $deployed = @($s.units | Where-Object { $_.controllable -and $_.present -and (($_.status_flags -band 0x80) -ne 0) })
            $notDeployed = @($s.units | Where-Object { $_.controllable -and $_.present -and (($_.status_flags -band 0x80) -eq 0) })
            $result.stage17_entry_checked = $true
            $result.stage17_deployed = @($deployed | Select-Object index,id,x,y,status_flags)
            $result.stage17_not_deployed = @($notDeployed | Select-Object index,id,status_flags)
            $s | ConvertTo-Json -Depth 100 | Set-Content -LiteralPath (Join-Path $run 'stage-17-entry.json') -Encoding utf8
            Write-Host "Stage 17 entry roster: deployed=$($deployed.Count) not_deployed=$($notDeployed.Count)"
            if ($deployed.Count -lt 3) {
                $result.reason = 'Stage 17 entry deployment verification failed; rolled back before combat actions'
                break
            }
        }
        if ($s.reward_report) {
            $result.victory_stage = $s.stage
            if ($s.stage -notin $completedStages) {
                $completedStages += $s.stage
                $result.completed_stages = $completedStages
                $s | ConvertTo-Json -Depth 100 | Set-Content -LiteralPath (Join-Path $run "stage-$($s.stage)-victory.json") -Encoding utf8
                Write-Host "VICTORY stage=$($s.stage) turn=$($s.turn); roster saved before reward confirmation"
                $s.units | Where-Object { $_.controllable -or (!$_.hostile -and $_.present) } | ForEach-Object {
                    $name = $textEncoding.GetString([byte[]]$_.name_bytes)
                    Write-Host "ROSTER $name class=$($_.class_id) level=$($_.level) xp=$($_.xp) HP=$($_.hp) MP=$($_.mp) ST=$($_.st) flags=$($_.status_flags)"
                }
                $s = Send @{cmd='save_checkpoint'; slot=4}
                $result.interstage_checkpoint = 4
            }
            if (!$s.reward_report) { continue }
            $s = Send @{cmd='rewards_confirm'}
            continue
        }
        if ($s.blocker -or $s.interaction.mode -eq 'blocked') { $result.reason = "Game blocker: $($s.blocker)"; break }
        if (($s.computer_actions -or $s.movement_active -or $s.combat_feedback_active) -and !($s.modal -eq 'campaign' -and $s.response_required)) {
            $s = Send @{cmd='await_state'; expect_after=@{computer_actions=$false; movement_active=$false; combat_feedback_active=$false}; max_frames=120}
            continue
        }
        if ($s.interaction.mode -eq 'advancing' -and $s.modal -ne 'deployment') {
            $frames = 120
            $s = Send @{cmd='await_state'; expect_after=@{response_required=$true}; max_frames=$frames}
            continue
        }
        if ($s.showing_objectives) {
            if (!$s.objectives) { throw 'Missing player-visible objectives' }
            $s = Send @{cmd='objectives_confirm'; expect_before=@{showing_objectives=$true}; expect_after=@{showing_objectives=$false}}
            continue
        }
        if ($s.interbattle -and $s.modal -eq 'campaign') {
            if ($Campaign002 -and $result.victory_stage) {
                $s = Send @{cmd='save_checkpoint'; slot=5}
                $s | ConvertTo-Json -Depth 100 | Set-Content (Join-Path $run 'post-reward.json') -Encoding utf8
                $result.status = 'passed'
                $result.reason = 'Campaign002 single stage completed; rewards confirmed and original interbattle checkpoint saved; supervisor review before departure'
                break
            }
            $dead = @($s.units | Where-Object { $_.controllable -and ($_.status_flags -band 0x20) -and !($_.status_flags -band 0x10) })
            if (!$churchChecked) {
                $s = Send @{cmd='interbattle_select'; index=2; expect_after=@{modal='church'}}
                $s = Send @{cmd='church_revival'}
                Write-Host "CHURCH CHECK dead=$($dead.Count) eligible=$(@($s.revival_recipients).Count)"
                foreach ($unit in $dead) {
                    if ($unit.index -notin $s.revival_recipients) { throw "Dead role $($unit.id) absent from original church recipients" }
                    $s = Send @{cmd='church_recipient'; index=$unit.index}
                    $money = $s.money
                    $fee = $s.revival_cost
                    $s = Send @{cmd='church_confirm'}
                    $revived = $s.units | Where-Object id -eq $unit.id | Select-Object -First 1
                    if (($revived.status_flags -band 0x20) -or $s.money -ne $money-$fee) { throw 'Original revival death flag/payment verification failed' }
                    Write-Host "REVIVED id=$($unit.id) fee=$fee money=$($s.money)"
                }
                $s = Send @{cmd='church_leave'; expect_after=@{modal='campaign'}}
                $promotionAudit = [Collections.Generic.List[object]]::new()
                $s = Invoke-CampaignRosterAudit $s $promotionHistory { param($request) Send $request } $promotionAudit
                $promotionAudit | ConvertTo-Json -Depth 30 | Set-Content -LiteralPath (Join-Path $run "church-promotion-stage$($s.stage)-turn$($s.turn).json") -Encoding utf8
                foreach ($entry in $promotionAudit) {
                    Write-Host "CHURCH PROMOTION name=$($entry.name) status=$($entry.status) from=$($entry.source) to=$($entry.chosen)"
                }
                $s = Send @{cmd='save_checkpoint'; slot=4}
                $churchChecked = $true
            }
            if ($ContinueStage -or $BuiltInAutoBattle) {
                $s = Send @{cmd='interbattle_select'; index=0; expect_after=@{modal='inn'}}
                $s = Send @{cmd='inn_auto_equipment'}
                $s = Send @{cmd='inn_auto_confirm'}
                $s = Send @{cmd='inn_leave'; expect_after=@{modal='campaign'}}
                $s = Send @{cmd='interbattle_select'; index=3}
                $churchChecked = $false
                continue
            }
            if (!$innChecked) {
                $s = Send @{cmd='interbattle_select'; index=0; expect_after=@{modal='inn'}}
                $s = Send @{cmd='inn_leave'; expect_after=@{modal='campaign'}}
                $innChecked = $true
                $result.inn_return_verified = $true
                $s = Send @{cmd='interbattle_select'; index=1; expect_after=@{modal='shop'}}
                $s = Send @{cmd='await_state'; expect_after=@{shop_transitioning=$false}; max_frames=100}
                $s = Send @{cmd='shop_category'; index=2}
                $s = Send @{cmd='await_state'; expect_after=@{shop_transitioning=$false}; max_frames=100}
                $item = $s.shop_items | Where-Object { $_.price -le $s.money -and $_.owned -lt 99 } | Select-Object -First 1
                if (!$item) { throw 'No lawful affordable consumable for transaction coverage' }
                $money = $s.money
                $s = Send @{cmd='shop_item'; index=$item.id}
                $s = Send @{cmd='shop_commit'}
                $owned = ($s.shop_items | Where-Object id -eq $item.id).owned
                if ($s.money -ne $money-$item.price -or $owned -ne $item.owned+1) { throw 'Original shop payment/inventory mismatch' }
                $s = Send @{cmd='shop_back'}
                $s = Send @{cmd='shop_back'; expect_after=@{modal='campaign'}}
                $result.shop_purchase_verified = $item.id
            }
            $s = Send @{cmd='interbattle_select'; index=3}
            continue
        }
        if ($s.briefing -and $s.modal -ne 'deployment') {
            $s = Send @{cmd='briefing_advance'; expect_before=@{prologue_phase=4}}
            continue
        }
        if ($s.modal -eq 'deployment') {
            if ($s.stage -eq 60) {
                $excluded = @($s.units | Where-Object { $_.id -eq 1 } | ForEach-Object { [int]$_.index })
                if ($excluded.Count -ne 1 -or $excluded[0] -notin $s.deployment_roles) { throw 'Stage60 Natalia deployment candidate not uniquely available' }
                if ($excluded[0] -in $s.deployment_assignments) { throw 'Stage60 Natalia already assigned; mandatory/default assignment requires review' }
                $result.deployment_excluded_role = 1
                foreach ($role in @($s.deployment_roles)) {
                    if ($role -in $excluded -or $role -in $s.deployment_assignments) { continue }
                    $empty = -1
                    for ($slot=0; $slot -lt $s.deployment_assignments.Count; $slot++) { if ($s.deployment_assignments[$slot] -lt 0) { $empty=$slot; break } }
                    if ($empty -lt 0) { break }
                    $cell = $s.deployment_slots[$empty]
                    $before = $s.deployment_assignments | ConvertTo-Json -Compress
                    $s = Send @{cmd='deployment_role'; index=[int]$role; expect_after=@{deployment_position=$true}}
                    $s = Send @{cmd='deployment_cell'; x=[int]$cell.x; y=[int]$cell.y; expect_after=@{deployment_confirmation=$true}}
                    if (!$result.deployment_cancel_retry) {
                        $s = Send @{cmd='deployment_confirm'; yes=$false; expect_after=@{deployment_position=$false; deployment_confirmation=$false}}
                        if (($s.deployment_assignments | ConvertTo-Json -Compress) -ne $before) { throw 'Cancelled deployment changed assignments' }
                        $s = Send @{cmd='deployment_role'; index=[int]$role}
                        $s = Send @{cmd='deployment_cell'; x=[int]$cell.x; y=[int]$cell.y}
                        $result.deployment_cancel_retry = $true
                    }
                    $s = Send @{cmd='deployment_confirm'; yes=$true; expect_after=@{deployment_position=$false}}
                    if ($s.deployment_assignments[$empty] -ne $role) { throw 'Manual deployment assignment mismatch' }
                }
                if ($excluded[0] -in $s.deployment_assignments) { throw 'Excluded Natalia assigned before deployment commit' }
                $s = Send @{cmd='deployment_option'; index=2}
                if ($s.deployment_confirmation) { $s = Send @{cmd='deployment_confirm'; yes=$true} }
                $result.deployment_manual = $true
                continue
            }
            $s = Send @{cmd='deployment_auto'; expect_after=@{modal='none'}}
            $result.deployment_auto = $true
            continue
        }
        if ($s.modal -eq 'deployment_legacy') {
            if (!$s.deployment_position -and !$s.deployment_confirmation) {
                $assignments = @($s.deployment_assignments)
                $role = $s.deployment_roles | Where-Object { $_ -notin $assignments } | Select-Object -First 1
                $empty = -1
                for ($slot=0; $slot -lt $assignments.Count; $slot++) { if ($assignments[$slot] -lt 0) { $empty=$slot; break } }
                if ($null -ne $role -and $empty -ge 0) {
                    $cell = $s.deployment_slots[$empty]
                    $s = Send @{cmd='deployment_role'; index=$role; expect_after=@{deployment_position=$true}}
                    $s = Send @{cmd='deployment_cell'; x=$cell.x; y=$cell.y; expect_after=@{deployment_confirmation=$true}}
                    $s = Send @{cmd='deployment_confirm'; yes=$false; expect_after=@{deployment_position=$false; deployment_confirmation=$false}}
                    if (($s.deployment_assignments | ConvertTo-Json -Compress) -ne ($assignments | ConvertTo-Json -Compress)) { throw 'Cancelled deployment changed assignments' }
                    $s = Send @{cmd='deployment_role'; index=$role}
                    $s = Send @{cmd='deployment_cell'; x=$cell.x; y=$cell.y}
                    $s = Send @{cmd='deployment_confirm'; yes=$true; expect_after=@{deployment_position=$false}}
                    if ($s.deployment_assignments[$empty] -ne $role) { throw 'Confirmed deployment did not assign requested role' }
                    $result.deployment_cancel_retry = $true
                    continue
                }
                $deploymentChecked = $true
            }
            if ($s.deployment_confirmation) { $s = Send @{cmd='deployment_confirm'; yes=$true} }
            else { $s = Send @{cmd='deployment_option'; index=0} }
            $result.deployment_exercised = $true
            continue
        }
        if ($s.modal -in @('growth','learning')) { $s = Send @{cmd='growth_confirm'}; continue }
        if ($pendingSkillEvidence -and $s.modal -eq 'none' -and $s.scene -eq 'battle' -and $s.response_required) {
            $after = $s.units[$pendingSkillEvidence.actor]
            if ($after.ap -ge $pendingSkillEvidence.ap -and $after.mp -ge $pendingSkillEvidence.mp -and $after.st -ge $pendingSkillEvidence.st) {
                $key="$($s.stage):$($pendingSkillEvidence.actor):$($pendingSkillEvidence.skill)"
                $unpaidSkills[$key] = $true
                $result.unverified_skill_attempts = @($result.unverified_skill_attempts | Where-Object { $null -ne $_ }) + @{stage=$s.stage; turn=$s.turn; actor=$pendingSkillEvidence.actor; skill=$pendingSkillEvidence.skill; reason='No observed payment; excluded from further retries, not counted as successful cast'}
                Write-Host "Unverified skill excluded: $key; continuing with other original legal actions"
            } else {
                $result.skill_payment_verified = $pendingSkillEvidence.skill
                $paidSkills[[int]$pendingSkillEvidence.skill] = $true
            }
            $result.paid_skills = @($paidSkills.Keys)
            $pendingSkillEvidence = $null
        }
        if ($BuiltInAutoBattle -and $s.scene -eq 'battle' -and $s.response_required) {
            if ($s.modal -eq 'none') {
                $fingerprint = "$($s.stage):" + (@($s.units | Select-Object id,hp,mp,st,ap,x,y,status_flags,action_state,xp,level,class_id) | ConvertTo-Json -Depth 5 -Compress)
                if ($fingerprint -eq $automaticFingerprint) { $automaticUnchanged++ } else { $automaticUnchanged = 0; $automaticFingerprint = $fingerprint }
                if ($automaticUnchanged -ge 3) { throw 'Built-in auto battle returned three times without any unit HP/MP/ST/AP/position/status change; stopped instead of restarting the same action' }
            }
            if ($s.modal -eq 'none' -and $s.battle_state -eq 0) {
                $eligible = @($s.units | Where-Object { $_.selectable -and $_.controllable -and $_.present -and $_.hp -gt 0 -and ($_.status_flags -band 0x80) -ne 0 -and ($_.status_flags -band 0x20) -eq 0 -and $_.action_state -eq 0 -and $_.promotion_eligible -and !$automaticPromotionChecks.ContainsKey("$($s.stage):$($s.turn):$($_.index)") } | Select-Object -First 1)
                if ($eligible.Count) {
                    $automaticPromotionChecks["$($s.stage):$($s.turn):$($eligible[0].index)"] = $true
                    $s = Send @{cmd='select_unit'; index=$eligible[0].index}
                    continue
                }
            }
            if ($s.modal -eq 'none' -and $s.battle_state -eq 1 -and $s.units[$s.selected].promotion_eligible) {
                # Fall through to the shared original promotion transaction below.
            } else {
            if ($s.modal -eq 'battle_menu') {
                if ($s.battle_menu_page -eq 0) { $s = Send @{cmd='menu_select'; index=3} }
                else { $s = Send @{cmd='key'; key='Return'} }
            } elseif ($s.modal -eq 'none') {
                if ($s.battle_state -ne 0) { $s = Send @{cmd='battle_cancel'} }
                else { $s = Send @{cmd='open_system_menu'} }
            } else { throw "Built-in automatic battle encountered unsupported modal: $($s.modal)" }
            continue
            }
        }
        if ($s.scene -eq 'battle' -and $s.modal -eq 'none' -and $s.battle_state -eq 5) { $s = Send @{cmd='battle_confirm'}; continue }
        if ($s.scene -eq 'battle' -and $s.modal -eq 'none' -and $s.battle_state -eq 1) {
            $actor = $s.selected
            if($AdvanceFrontline-and$actor-in@(0,2,4)-and!$movedTurns.ContainsKey("$($s.stage):$($s.turn):$actor")-and@($s.commands|Where-Object{$_.id-eq1-and$_.enabled}).Count){
                $foe=$s.units|Where-Object{$_.hostile-and$_.present-and$_.hp-gt0}|Sort-Object{HexDistance $_ $s.units[$actor]}|Select-Object -First 1
                if($foe-and(HexDistance $s.units[$actor] $foe)-gt1){
                    $s=Send @{cmd='command_select';index=1}
                    $cell=$s.reachable_cells|Sort-Object{HexDistance $_ $foe}|Select-Object -First 1
                    $movedTurns["$($s.stage):$($s.turn):$actor"]=$true
                    if($cell){$s=Send @{cmd='move_select';x=$cell.x;y=$cell.y};continue}
                    $s=Send @{cmd='battle_cancel'}
                }
            }
            if ($s.units[$actor].promotion_eligible -and !($CoordinatedStage78 -and $s.stage -eq 78 -and $s.units[$actor].id -ne 1) -and !$movedTurns.ContainsKey("$($s.stage):$($s.turn):$actor")) {
                $beforePromotion = $s.units[$actor]
                $roleKey = [string]$beforePromotion.id
                if (!$promotionHistory.ContainsKey($roleKey)) { $promotionHistory[$roleKey] = @($beforePromotion.class_id) }
                $s = Send @{cmd='promotion_open'}
                if ($s.modal -in @('experience','growth','learning')) { continue }
                $choices = @($s.promotion_candidates)
                $preferred = @($choices | Where-Object { ($_.granted_ability -band 0x40000) -ne 0 -and ($beforePromotion.abilities -band 0x40000) -eq 0 })
                if ($Campaign002) {
                    $wanted = @()
                    if ($beforePromotion.id -eq 1 -and ($beforePromotion.abilities -band 0x40000) -eq 0) {
                        if ($beforePromotion.class_id -eq 87) { $wanted = @(88,89) }
                        elseif ($beforePromotion.class_id -in @(88,89)) { $wanted = @(91) }
                    }
                    if ($beforePromotion.id -eq 2 -and ($beforePromotion.abilities -band 0x200000) -eq 0) { $wanted = @(5) }
                    $preferred = @($choices | Where-Object { $_.kind -in $wanted } | Sort-Object { [array]::IndexOf($wanted, [int]$_.kind) } | Select-Object -First 1)
                    if ($wanted.Count -and !$preferred.Count) { throw 'Campaign002 researched promotion path not offered by original menu' }
                }
                if (!$preferred.Count) { $preferred = @($choices | Where-Object { $_.kind -notin $promotionHistory[$roleKey] }) }
                if ($s.stage -eq 26 -and $beforePromotion.id -eq 32) {
                    $armored = @($choices | Where-Object { $_.kind -eq 24 })
                    if ($armored.Count) { $preferred = $armored }
                }
                if (!$preferred.Count) { $preferred = $choices }
                $choice = $preferred | Get-Random
                $choiceIndex = [array]::IndexOf($choices, $choice)
                $s = Send @{cmd='promotion_choose'; index=$choiceIndex}
                $trainingGroups = @(0..10 | Where-Object { ($choice.training_mask -band (1 -shl $_)) -ne 0 })
                $trainingGroup = -1
                if ($trainingGroups.Count) {
                    $trainingGroup = $trainingGroups | Get-Random
                    $s = Send @{cmd='promotion_train'; group=$trainingGroup}
                }
                $s = Send @{cmd='promotion_confirm'}
                $afterPromotion = $s.units[$actor]
                if ($afterPromotion.class_id -ne $choice.kind -or (($beforePromotion.abilities -band 0x40000) -ne 0 -and ($afterPromotion.abilities -band 0x40000) -eq 0)) { throw 'Promotion class or retained leadership verification failed' }
                $promotionHistory[$roleKey] += $choice.kind
                @{stage=$s.stage; turn=$s.turn; candidates=$choices; chosen=$choice; training_group=$trainingGroup; before=$beforePromotion; after=$afterPromotion} | ConvertTo-Json -Depth 30 -Compress | Add-Content -LiteralPath (Join-Path $run 'promotions.jsonl') -Encoding utf8
                if ($s.modal -in @('experience','growth','learning')) { continue }
                $s = Send @{cmd='battle_cancel'}
                $s = Send @{cmd='save_checkpoint'; slot=3}
                if ($StopAfterPromotion) {
                    $s | ConvertTo-Json -Depth 100 | Set-Content (Join-Path $run 'promotion-checkpoint.json') -Encoding utf8
                    $result.status='passed';$result.reason='Original promotion committed and saved; equipment review before combat';break campaignLoop
                }
                $s = Send @{cmd='select_unit'; index=$actor}
                continue
            }
            if ($pendingAttack) {
                if ((CombatFingerprint $s) -eq $pendingAttack.before) {
                    $ineffectiveAttacks[$pendingAttack.key]++
                    Write-Host "Ineffective settled attack: $($pendingAttack.key) count=$($ineffectiveAttacks[$pendingAttack.key])"
                } else { $ineffectiveAttacks[$pendingAttack.key] = 0 }
                $pendingAttack = $null
            }
            if ($VerifyExperienceAssistance -and !$assistedCharacters.ContainsKey($actor)) {
                $s = Send @{cmd='battle_cancel'; expect_after=@{battle_state=0}}
                if (!(Test-AssistanceBoundary $s)) { continue campaignLoop }
                for ($boost=0; $boost -lt 12 -and $s.units[$actor].level -lt 50; $boost++) {
                    $s = Send @{cmd='assist_experience'; index=$actor; amount=999}
                    if (!(Test-AssistanceBoundary $s -AllowGrowth)) { continue campaignLoop }
                    for ($growth=0; $growth -lt 200 -and $s.modal -in @('growth','learning','experience'); $growth++) {
                        $s = Send @{cmd='growth_confirm'}
                        if (!(Test-AssistanceBoundary $s -AllowGrowth)) { continue campaignLoop }
                    }
                    if ($s.modal -in @('growth','learning','experience')) { throw 'Assisted growth confirmation budget exhausted' }
                    if (!(Test-AssistanceBoundary $s)) { continue campaignLoop }
                }
                if ($s.units[$actor].level -lt 50) { throw 'Experience assistance budget exhausted before target level' }
                $assistedCharacters[$actor] = $s.units[$actor].level
                $result.assisted_levels = @($assistedCharacters.GetEnumerator() | ForEach-Object { @{index=$_.Key; level=$_.Value} })
                $s = Send @{cmd='save_checkpoint'; slot=2}
                if (!(Test-AssistanceBoundary $s)) { continue campaignLoop }
                $s = Send @{cmd='select_unit'; index=$actor; expect_after=@{battle_state=1}}
                continue campaignLoop
            }
            $turnKey = "$($s.stage):$($s.turn):$actor"
            $unit = $s.units[$actor]
            $enemies = @($s.units | Where-Object { $_.hostile -and $_.present -and $_.hp -gt 0 })
            if($DynamicWeakProtection-and$s.stage-eq106-and$actor-eq1-and$s.turn-ge15-and!$movedTurns.ContainsKey($turnKey)){
                $g=Send @{cmd='observe_movement_graph';index=$actor;occupied=$true}
                $route=OriginalRouteDistances $g.movement_graph $s.capture_cells
                $s=Send @{cmd='command_select';index=1}
                $cell=$s.reachable_cells|Where-Object{$route.ContainsKey("$($_.x),$($_.y)")}|Sort-Object{$route["$($_.x),$($_.y)"]}|Select-Object -First 1
                $movedTurns[$turnKey]=$true
                if($cell){$s=Send @{cmd='move_select';x=$cell.x;y=$cell.y};continue}
                $s=Send @{cmd='battle_cancel'}
            }
            if($DynamicWeakProtection-and(NeedsWeakProtection $s $actor)){
                if(!$movedTurns.ContainsKey($turnKey)-and($s.commands|Where-Object{$_.id-eq1-and$_.enabled})){
                    $s=Send @{cmd='command_select';index=1}
                    $safe=SafeHealerPosition $s $actor
                    $movedTurns[$turnKey]=$true
                    if($safe-and($safe.x-ne$unit.x-or$safe.y-ne$unit.y)){$s=Send @{cmd='move_select';x=$safe.x;y=$safe.y};continue}
                    $s=Send @{cmd='battle_cancel'}
                }
                if($unit.hp-lt$unit.max_hp*0.8-and$unit.ap-ge45-and$unit.mp-ge8-and1-in$unit.known_skills.id){
                    $s=Send @{cmd='command_select';index=0};$s=Send @{cmd='attack_select';index=2};$s=Send @{cmd='skill_select';skill_id=1}
                    if($actor-notin$s.skill_targets){throw 'Dynamic protection original healing target unavailable'}
                    $pendingSkillEvidence=@{actor=$actor;skill=1;ap=$unit.ap;mp=$unit.mp;st=$unit.st};$s=Send @{cmd='target_select';index=$actor};continue
                }
                $s=Send @{cmd='command_select';index=5};continue
            }
            if($Stage101Protection-and$s.stage-eq101-and$actor-in@(6,7)){
                if($unit.hp-lt$unit.max_hp*0.8-and$unit.ap-ge45-and$unit.mp-ge32){
                    $s=Send @{cmd='command_select';index=0};$s=Send @{cmd='attack_select';index=2};$s=Send @{cmd='skill_select';skill_id=6}
                    if($actor-notin$s.skill_targets){throw 'Original protected healer self-target unavailable'}
                    $pendingSkillEvidence=@{actor=$actor;skill=6;ap=$unit.ap;mp=$unit.mp;st=$unit.st};$s=Send @{cmd='target_select';index=$actor};continue
                }
                $s=Send @{cmd='command_select';index=5};continue
            }
            if($Stage101Protection-and$s.stage-eq101-and$actor-eq8){
                if(!$movedTurns.ContainsKey($turnKey)){
                    $s=Send @{cmd='command_select';index=1}
                    $cell=$s.reachable_cells|Sort-Object {HexDistance $_ $s.units[3]}|Select-Object -First 1
                    $movedTurns[$turnKey]=$true
                    if($cell){$s=Send @{cmd='move_select';x=$cell.x;y=$cell.y};continue}
                    $s=Send @{cmd='battle_cancel'}
                }
                $s=Send @{cmd='command_select';index=5};continue
            }
            if($Stage98Preparation-and$s.stage-in@(98,99)-and$actor-in@(6,7)-and($s.stage-eq99-or$actor-eq6)){
                if($unit.hp-lt$unit.max_hp*0.8-and$unit.ap-ge45-and$unit.mp-ge32){
                    $s=Send @{cmd='command_select';index=0};$s=Send @{cmd='attack_select';index=2};$s=Send @{cmd='skill_select';skill_id=6}
                    if($actor-notin$s.skill_targets){throw 'Original rear-guard self-heal target unavailable'}
                    $pendingSkillEvidence=@{actor=$actor;skill=6;ap=$unit.ap;mp=$unit.mp;st=$unit.st};$s=Send @{cmd='target_select';index=$actor};continue
                }
                $s=Send @{cmd='command_select';index=5};continue
            }
            if($Stage97Rescue-and$s.stage-eq97-and$actor-in@(4,6)){
                if($actor-eq4-and$s.turn-eq4-and!$movedTurns.ContainsKey($turnKey)){
                    $s=Send @{cmd='command_select';index=1}
                    if(!($s.reachable_cells|Where-Object{$_.x-eq11-and$_.y-eq40})){throw 'Original T4 healing rendezvous unavailable'}
                    $movedTurns[$turnKey]=$true;$s=Send @{cmd='move_select';x=11;y=40};continue
                }
                if($actor-eq6-and($s.turn-lt4-or$movedTurns.ContainsKey($turnKey))-and$unit.hp-lt$unit.max_hp*0.8-and$unit.ap-ge45-and$unit.mp-ge32){
                    $s=Send @{cmd='command_select';index=0};$s=Send @{cmd='attack_select';index=2};$s=Send @{cmd='skill_select';skill_id=6}
                    if(6-notin$s.skill_targets){throw 'Original rescue self-healing out of range'}
                    $pendingSkillEvidence=@{actor=$actor;skill=6;ap=$unit.ap;mp=$unit.mp;st=$unit.st};$s=Send @{cmd='target_select';index=6};continue
                }
                if($actor-eq4-and(HexDistance $unit $s.units[6])-le5-and$s.units[6].hp-lt$s.units[6].max_hp*0.8-and$unit.ap-ge45-and$unit.mp-ge8){
                    $s=Send @{cmd='command_select';index=0};$s=Send @{cmd='attack_select';index=2};$s=Send @{cmd='skill_select';skill_id=1}
                    if(6-notin$s.skill_targets){throw 'Original rescue partner healing out of range'}
                    $pendingSkillEvidence=@{actor=$actor;skill=1;ap=$unit.ap;mp=$unit.mp;st=$unit.st}
                    $s=Send @{cmd='target_select';index=6};continue
                }
                if(!$movedTurns.ContainsKey($turnKey)){
                    $g=Send @{cmd='observe_movement_graph';index=$actor;occupied=$true}
                    $rescueAnchor=1;if($s.turn-ge4){$rescueAnchor=0}
                    $goals=@($g.movement_graph|ForEach-Object{[pscustomobject]@{x=$_[0];y=$_[1]}}|Where-Object{(HexDistance $_ $s.units[$rescueAnchor])-le4})
                    $route=OriginalRouteDistances $g.movement_graph $goals
                    $s=Send @{cmd='command_select';index=1}
                    $cell=$s.reachable_cells|Where-Object{$route.ContainsKey("$($_.x),$($_.y)")}|Sort-Object{$route["$($_.x),$($_.y)"]}|Select-Object -First 1
                    if(!$cell){$s=Send @{cmd='battle_cancel'};$s=Send @{cmd='command_select';index=5};continue}
                    $movedTurns[$turnKey]=$true;$s=Send @{cmd='move_select';x=$cell.x;y=$cell.y};continue
                }
                $s=Send @{cmd='command_select';index=5};continue
            }
            if($Campaign002-and$s.stage-eq97-and$actor-in@(4,6)-and$s.turn-eq2-and!$movedTurns.ContainsKey($turnKey)){
                $s=Send @{cmd='command_select';index=1}
                $gx=0;$gy=45;if($actor-eq4){$gx=1;$gy=44}
                if(!($s.reachable_cells|Where-Object{$_.x-eq$gx-and$_.y-eq$gy})){throw 'Reviewed prison rescue landing unavailable'}
                $movedTurns[$turnKey]=$true
                $s=Send @{cmd='move_select';x=$gx;y=$gy}
                continue
            }
            if($Campaign002-and$s.stage-eq97-and$actor-in@(4,6)-and$s.turn-ge3){
                if($unit.ap-ge45-and$unit.mp-ge18){
                    $s=Send @{cmd='command_select';index=0};$s=Send @{cmd='attack_select';index=2};$s=Send @{cmd='skill_select';skill_id=2}
                    $center=$s.skill_cells|Where-Object{@($_.targets|Where-Object{$s.units[$_].hostile}).Count-ge2}|Sort-Object{-@($_.targets|Where-Object{$s.units[$_].hostile}).Count}|Select-Object -First 1
                    if(!$center){throw 'Prison multi-guard original sleep area unavailable'}
                    $pendingSkillEvidence=@{actor=$actor;skill=2;ap=$unit.ap;mp=$unit.mp;st=$unit.st}
                    $s=Send @{cmd='skill_area_select';x=$center.x;y=$center.y};continue
                }
                if($unit.hp-lt$unit.max_hp*0.8-and$unit.mp-ge8-and$unit.ap-ge45){
                    $s=Send @{cmd='command_select';index=0};$s=Send @{cmd='attack_select';index=2};$s=Send @{cmd='skill_select';skill_id=1}
                    if($actor-notin$s.skill_targets){throw 'Prison guard self-heal not legal'}
                    $pendingSkillEvidence=@{actor=$actor;skill=1;ap=$unit.ap;mp=$unit.mp;st=$unit.st}
                    $s=Send @{cmd='target_select';index=$actor};continue
                }
                $s=Send @{cmd='command_select';index=5};continue
            }
            if($Campaign002-and$s.stage-eq97-and$actor-eq6-and$s.turn-eq2){$s=Send @{cmd='command_select';index=5};continue}
            if($Campaign002-and$Stage96GuardCircle-and$s.stage-eq96-and$actor-eq6-and$s.turn-ge14){
                if($unit.hp-lt$unit.max_hp-and$unit.ap-ge45-and$unit.mp-ge32){
                    $s=Send @{cmd='command_select';index=0}
                    $s=Send @{cmd='attack_select';index=2}
                    $s=Send @{cmd='skill_select';skill_id=6}
                    if($s.selected_skill_failure-ne'none'-or6-notin$s.skill_targets){throw 'Original Baoer self-healing unavailable'}
                    $pendingSkillEvidence=@{actor=$actor;skill=6;ap=$unit.ap;mp=$unit.mp;st=$unit.st}
                    $s=Send @{cmd='target_select';index=6}
                    continue
                }
                if($s.turn-ge16){$s=Send @{cmd='command_select';index=5};continue}
                if($s.turn-ge15-and!$movedTurns.ContainsKey($turnKey)){
                    $s=Send @{cmd='command_select';index=1}
                    $boss=$s.units|Where-Object{$_.hostile-and$_.hp-gt0}|Select-Object -First 1
                    $landing=$s.reachable_cells|Where-Object{(HexDistance $_ $s.units[3])-le4}|Sort-Object -Descending{HexDistance $_ $boss}|Select-Object -First 1
                    if(!$landing){throw 'No original reachable rescue landing outside boss close range'}
                    $movedTurns[$turnKey]=$true
                    $s=Send @{cmd='move_select';x=$landing.x;y=$landing.y}
                    continue
                }
                if($s.turn-eq14-and!$movedTurns.ContainsKey($turnKey)){
                    $s=Send @{cmd='command_select';index=1}
                    if(!($s.reachable_cells|Where-Object{$_.x-eq14-and$_.y-eq58})){throw 'Reviewed stage96 guard-circle landing unavailable'}
                    $movedTurns[$turnKey]=$true
                    $s=Send @{cmd='move_select';x=14;y=58}
                    continue
                }
                $s=Send @{cmd='command_select';index=5}
                continue
            }
            $stage17Objective = Stage17Objective $s
            $stage17Team = Stage17StrikeTeam $s
            $stage17Commit = $s.stage -eq 17 -and $stage17Objective -and @($stage17Team | Where-Object { (HexDistance $_ $stage17Objective) -le 5 }).Count -ge 2
            $attacked = $false
            if($Stage93CooperativePreparation-and$s.stage-eq93-and$s.turn-in@(50,61,65)-and$actor-in@(4,7)-and!$movedTurns.ContainsKey($turnKey)){
                $prepY=56;if($actor-eq7){$prepY=57}
                if($unit.x-eq16-and$unit.y-eq$prepY){$movedTurns[$turnKey]=$true;$s=Send @{cmd='command_select';index=5};continue}
                $s=Send @{cmd='command_select';index=1}
                $cell=$s.reachable_cells|Where-Object{$_.x-eq16-and$_.y-eq$prepY}|Select-Object -First 1
                if(!$cell){throw 'Forward cooperative safe cell unavailable'}
                $movedTurns[$turnKey]=$true;$s=Send @{cmd='move_select';x=$cell.x;y=$cell.y};continue
            }
            if($Stage93CooperativePreparation-and$s.stage-eq93-and$s.turn-ge45-and$actor-eq4){
                if($s.turn-in@(50,61,65)){$s=Send @{cmd='command_select';index=5};continue}
                if($unit.ap-lt45-or$unit.st-lt20-or$s.units[7].st-lt20){$s=Send @{cmd='command_select';index=5};continue}
                $s=Send @{cmd='command_select';index=0}
                $s=Send @{cmd='attack_select';index=3}
                if(!($s.skills|Where-Object{$_.id-eq106-and$_.resource_failure-eq'none'})){$s=Send @{cmd='skill_cancel'};$s=Send @{cmd='command_select';index=5};continue}
                $s=Send @{cmd='skill_select';skill_id=106}
                $cell=$s.skill_cells|Where-Object{11-in$_.targets-and@($_.targets|Where-Object{!$s.units[$_].hostile}).Count-eq0}|Select-Object -First 1
                if(!$cell){$s=Send @{cmd='skill_cancel'};$s=Send @{cmd='skill_cancel'};$s=Send @{cmd='command_select';index=5};continue}
                $pendingSkillEvidence=@{actor=$actor;skill=106;ap=$unit.ap;mp=$unit.mp;st=$unit.st}
                $s=Send @{cmd='skill_area_select';x=$cell.x;y=$cell.y};continue
            }
            if($Stage93CooperativePreparation-and$s.stage-eq93-and($s.turn-lt45-or$s.turn-eq50-or$actor-eq7)){
                if($s.turn-ge45){$s=Send @{cmd='command_select';index=5};continue}
                $prepX=12;$prepY=63
                if($s.turn-ge44){$prepX=16;$prepY=58}
                if($actor-eq7){$prepX=16;$prepY=59}
                if($actor-in@(4,7)-and($actor-eq4-or$s.turn-ge44)-and!$movedTurns.ContainsKey($turnKey)-and!($unit.x-eq$prepX-and$unit.y-eq$prepY)){
                    $s=Send @{cmd='command_select';index=1}
                    $cell=$s.reachable_cells|Where-Object{$_.x-eq$prepX-and$_.y-eq$prepY}|Select-Object -First 1
                    if(!$cell){throw 'Cooperative safe rendezvous is not original reachable'}
                    $movedTurns[$turnKey]=$true;$s=Send @{cmd='move_select';x=$cell.x;y=$cell.y};continue
                }
                $s=Send @{cmd='command_select';index=5};continue
            }
            if($Campaign002-and$s.stage-eq93-and$actor-in@(7,8,9,10)-and!$movedTurns.ContainsKey($turnKey)-and($s.turn-lt25-or(HexDistance $unit $s.units[11])-gt3)){
                $s=Send @{cmd='command_select';index=1}
                $rally=[pscustomobject]@{x=10;y=58}
                if($s.turn-ge25){$rally=$s.units[11]}
                $cell=$s.reachable_cells|Sort-Object {HexDistance $_ $rally}|Select-Object -First 1
                if(!$cell){$movedTurns[$turnKey]=$true;$s=Send @{cmd='battle_cancel'};continue}
                $movedTurns[$turnKey]=$true;$s=Send @{cmd='move_select';x=$cell.x;y=$cell.y};continue
            }
            if($Campaign002-and$s.stage-eq89-and$s.turn-in@(20,24)-and$actor-eq4-and!$movedTurns.ContainsKey($turnKey)){
                $swordY=48;if($s.turn-eq24){$swordY=47}
                $s=Send @{cmd='command_select';index=1}
                if(!($s.reachable_cells|Where-Object{$_.x-eq19-and$_.y-eq$swordY})){throw 'Verified sword landing no longer reachable'}
                $movedTurns[$turnKey]=$true;$s=Send @{cmd='move_select';x=19;y=$swordY};continue
            }
            if ($Campaign002 -and $s.stage -eq 89 -and $unit.id -eq 27) {
                if($s.turn-ge9-and$s.turn-notin@(11,13,18)){$s=Send @{cmd='command_select';index=5};continue}
                if (!$movedTurns.ContainsKey($turnKey) -and ($s.commands|Where-Object{$_.id-eq1-and$_.enabled})) {
                    $s=Send @{cmd='command_select';index=1}
                    $guards=@($s.units|Where-Object{$_.controllable-and$_.id-ne27-and$_.hp-gt0})
                    $g=Send @{cmd='observe_movement_graph';index=$actor;occupied=$true}
                    if($s.turn-le8-or$s.turn-in@(11,13,18)){
                        $px=15;$py=26
                        if($s.turn-eq2){$px=17;$py=28}
                        if($s.turn-eq3){$px=18;$py=30}
                        if($s.turn-eq4){$px=19;$py=32}
                        if($s.turn-eq5){$px=20;$py=34}
                        if($s.turn-eq6){$px=21;$py=37}
                        if($s.turn-eq7){$px=22;$py=40}
                        if($s.turn-eq8){$px=22;$py=43}
                        if($s.turn-eq11){$px=24;$py=44}
                        if($s.turn-eq13){$px=23;$py=40}
                        if($s.turn-eq18){$px=24;$py=42}
                        $cell=$s.reachable_cells|Where-Object{$_.x-eq$px-and$_.y-eq$py}|Select-Object -First 1
                        if(!$cell){throw 'Planned original Baoer rendezvous landing not reachable; do not improvise enemy phase'}
                        $movedTurns[$turnKey]=$true
                        @{turn=$s.turn;before=$unit;destination=$cell;guards=$guards}|ConvertTo-Json -Depth 10 -Compress|Add-Content "$run\baoer-controlled-retreat.jsonl"
                        $s=Send @{cmd='move_select';x=$cell.x;y=$cell.y};continue
                    }
                    $legal=@($s.reachable_cells)+@([pscustomobject]@{x=$unit.x;y=$unit.y})
                    $fields=@();$futureFields=@()
                    foreach($foe in $enemies){
                        $fg=Send @{cmd='observe_movement_graph';index=$foe.index;occupied=$false}
                        $reverse=@($fg.movement_graph|ForEach-Object{,@($_[2],$_[3],$_[0],$_[1],$_[4])})
                        $fd=OriginalRouteDistances $reverse @($foe)
                        foreach($horizon in 1,2){
                            $budget=$horizon*$foe.ap+5
                            $cells=@($fd.Keys|Where-Object{$fd[$_]-le$budget}|ForEach-Object{$xy=$_-split',';[pscustomobject]@{x=[int]$xy[0];y=[int]$xy[1]}})
                            $field=[pscustomobject]@{cells=$cells;range=[math]::Max(6,$fg.maximum_action_range)}
                            if($horizon-eq1){$fields+=$field}else{$futureFields+=$field}
                        }
                    }
                    if($s.turn-in@(2,3)){
                        foreach($spawn in @(@(1,30),@(2,32),@(2,35))){
                            $futureFields+=[pscustomobject]@{cells=@([pscustomobject]@{x=$spawn[0];y=$spawn[1]});range=18}
                        }
                    }
                    $goals=$guards
                    if($s.turn-lt5){$goals=@([pscustomobject]@{x=21;y=22})}
                    $dist=OriginalRouteDistances $g.movement_graph $goals
                    $cell=$legal|Where-Object{$dist.ContainsKey("$($_.x),$($_.y)")}|Sort-Object {HealerExposure $_ $fields},{HealerExposure $_ $futureFields},{ $dist["$($_.x),$($_.y)"] }|Select-Object -First 1
                    $movedTurns[$turnKey]=$true
                    @{turn=$s.turn;before=$unit;destination=$cell;guards=$guards}|ConvertTo-Json -Depth 10 -Compress|Add-Content "$run\baoer-controlled-retreat.jsonl"
                    if($cell-and($cell.x-ne$unit.x-or$cell.y-ne$unit.y)){$s=Send @{cmd='move_select';x=$cell.x;y=$cell.y};continue}
                    $s=Send @{cmd='battle_cancel'}
                }
                $s=Send @{cmd='command_select';index=5}
                continue
            }
            if ($Stage89Preparation -and $Campaign002 -and $s.stage -eq 89 -and $s.turn -eq 1 -and $actor -in @(0,1) -and !$protectionBuffs.ContainsKey($actor)) {
                $protectionBuffs[$actor]=$true
                $buff=22
                if($actor-eq1){$buff=23}
                $s=Send @{cmd='command_select';index=0}
                $s=Send @{cmd='attack_select';index=2}
                $s=Send @{cmd='skill_select';skill_id=$buff}
                $center=$s.skill_cells|Where-Object{4-in$_.targets-and5-in$_.targets}|Sort-Object{-$_.targets.Count}|Select-Object -First 1
                $recipient=4
                if($actor-eq1){$recipient=5}
                if(!$center-and$recipient-notin$s.skill_targets){throw 'Preparation has neither legal guard area nor legal individual guard target'}
                @{actor=$actor;skill=$buff;center=$center;before=$s.units}|ConvertTo-Json -Depth 12 -Compress|Add-Content "$run\protection-preparation.jsonl"
                $pendingSkillEvidence=@{actor=$actor;skill=$buff;ap=$unit.ap;mp=$unit.mp;st=$unit.st}
                if($s.skill_area_supported-and$center){$s=Send @{cmd='skill_area_select';x=$center.x;y=$center.y}}else{$s=Send @{cmd='target_select';index=$recipient}}
                continue
            }
            if ($Campaign002 -and $s.stage -eq 89 -and !($s.units[0].abilities-band0x40000) -and $actor -in @(2,4,5) -and !$movedTurns.ContainsKey($turnKey) -and ($s.commands|Where-Object{$_.id-eq1-and$_.enabled})) {
                $s=Send @{cmd='command_select';index=1}
                $g=Send @{cmd='observe_movement_graph';index=$actor;occupied=$true}
                $pursuer=$s.units[7]
                $goals=@($g.movement_graph|ForEach-Object{[pscustomobject]@{x=$_[0];y=$_[1]}}|Where-Object{(HexDistance $_ $pursuer)-le2})
                $dist=OriginalRouteDistances $g.movement_graph $goals
                $cell=$s.reachable_cells|Where-Object{$dist.ContainsKey("$($_.x),$($_.y)")}|Sort-Object{$dist["$($_.x),$($_.y)"]}|Select-Object -First 1
                @{turn=$s.turn;actor=$actor;target=$pursuer;destination=$cell;remaining_cost=$dist["$($unit.x),$($unit.y)"]}|ConvertTo-Json -Depth 8 -Compress|Add-Content "$run\protection-interception.jsonl"
                $movedTurns[$turnKey]=$true
                if($cell-and($cell.x-ne$unit.x-or$cell.y-ne$unit.y)){$s=Send @{cmd='move_select';x=$cell.x;y=$cell.y};continue}
                $s=Send @{cmd='battle_cancel'}
            }
            if ($Campaign002 -and ((HasHealingSkill $unit) -or ($s.stage-eq89-and$unit.id-eq1)) -and !($s.stage-eq89-and$actor-in@(1,3)) -and !((($Stage98Preparation-and$s.stage-in@(98,99))-or($Stage101Protection-and$s.stage-eq101))-and$actor-in@(0,1,2,4)) -and !($s.stage-in@(92,93)-and$actor-eq1) -and !$movedTurns.ContainsKey($turnKey) -and ($s.commands|Where-Object{$_.id-eq1-and$_.enabled})) {
                $s=Send @{cmd='command_select';index=1}
                $safe=SafeHealerPosition $s $actor
                $s=Send @{cmd='observe'}
                $movedTurns[$turnKey]=$true
                if($safe.x-ne$unit.x-or$safe.y-ne$unit.y){$s=Send @{cmd='move_select';x=$safe.x;y=$safe.y};continue}
                $s=Send @{cmd='battle_cancel'}
            }
            if (($CoordinatedStage78 -and $s.stage -eq 78) -or ($Campaign002 -and ($s.stage -in @(86,88)-or($s.stage-eq92-and!$s.item_cells)))) {
                $natalia=$s.units[0]
                if ($unit.id -eq 1 -and !$movedTurns.ContainsKey($turnKey) -and ($s.commands | Where-Object { $_.id -eq 1 -and $_.enabled })) {
                    $exit=$s.exit_cells | Sort-Object { HexDistance $_ $unit } | Select-Object -First 1
                    $s=Send @{cmd='command_select';index=1}
                    if($GlobalRouteStage78 -or $s.stage -in @(86,88,92)){
                        $s=Send @{cmd='observe_movement_graph';index=$actor;occupied=$true}
                        $dist=OriginalRouteDistances $s.movement_graph $s.exit_cells
                        $start="$($unit.x),$($unit.y)"
                        $enemyHP=(@($enemies|Select-Object index,hp)|ConvertTo-Json -Compress)
                        @{turn=$s.turn;actor=$actor;position=$start;remaining_cost=$dist[$start];enemy_hp=$enemies|Select-Object index,hp} | ConvertTo-Json -Depth 6 -Compress | Add-Content (Join-Path $run 'global-route-progress.jsonl') -Encoding utf8
                        if(!$dist.ContainsKey($start)){throw 'Original occupied movement graph has no exit route; stop for specific blocker clearing'}
                        if($exitRouteHistory-and$s.turn-gt$exitRouteHistory.turn-and$dist[$start]-ge$exitRouteHistory.cost-and$enemyHP-eq$exitRouteHistory.enemies){throw 'No decrease in original exit route cost or hostile HP; stop global route decision before another turn'}
                        $exitRouteHistory=@{turn=$s.turn;cost=$dist[$start];enemies=$enemyHP}
                        $cell=$s.reachable_cells|Where-Object{$k="$($_.x),$($_.y)";$dist.ContainsKey($k)-and$dist[$k]-lt$dist[$start]}|Sort-Object{$dist["$($_.x),$($_.y)"]}|Select-Object -First 1
                    }else{
                        $cell=$s.reachable_cells | Sort-Object { $c=$_; (HexDistance $c $exit)*5 + @($enemies | Where-Object { (HexDistance $c $_) -le 3 }).Count*8 } | Select-Object -First 1
                    }
                    if (!$cell) { throw 'Coordinated evacuation: Natalia blocked; stop before resting for ally rescue review' }
                    $movedTurns[$turnKey]=$true
                    $s=Send @{cmd='move_select';x=$cell.x;y=$cell.y};continue
                }
                if ($unit.id -ne 1 -and !$movedTurns.ContainsKey($turnKey) -and (HexDistance $unit $natalia) -gt 5 -and ($s.commands | Where-Object { $_.id -eq 1 -and $_.enabled })) {
                    $s=Send @{cmd='command_select';index=1}
                    if($GlobalRouteStage78 -or $s.stage -in @(86,88,92)){
                        $s=Send @{cmd='observe_movement_graph';index=$actor;occupied=$true}
                        $dist=OriginalRouteDistances $s.movement_graph @($natalia)
                        $cell=$s.reachable_cells|Where-Object{$dist.ContainsKey("$($_.x),$($_.y)")}|Sort-Object{$dist["$($_.x),$($_.y)"]}|Select-Object -First 1
                    }else{
                        $cell=$s.reachable_cells | Sort-Object { $c=$_; (HexDistance $c $natalia)*5 + @($enemies | Where-Object { (HexDistance $c $_) -le 2 }).Count*3 } | Select-Object -First 1
                    }
                    $movedTurns[$turnKey]=$true
                    if ($cell) { $s=Send @{cmd='move_select';x=$cell.x;y=$cell.y};continue }
                    $s=Send @{cmd='battle_cancel'}
                }
            }
            if ($EmergencyStage78Escape -and $s.stage -eq 78 -and $unit.id -eq 1 -and !$movedTurns.ContainsKey($turnKey) -and ($s.commands | Where-Object { $_.id -eq 1 -and $_.enabled })) {
                $exit = $s.exit_cells | Sort-Object { HexDistance $_ $unit } | Select-Object -First 1
                $s = Send @{cmd='command_select';index=1}
                $cell = $s.reachable_cells | Sort-Object { $c=$_; $danger=@($enemies | Where-Object { (HexDistance $c $_) -le 8 }).Count; $danger*100 + (HexDistance $c $exit) } | Select-Object -First 1
                if (!$cell) { throw 'Emergency Natalia movement has no legal reachable cell: enemy encirclement requires rescue review, not rest/end-turn' }
                $movedTurns[$turnKey]=$true
                if ($cell -and ($cell.x -ne $unit.x -or $cell.y -ne $unit.y)) { $s=Send @{cmd='move_select';x=$cell.x;y=$cell.y};continue }
                $s=Send @{cmd='battle_cancel'}
            }
            if ($Campaign002 -and $s.stage -ne 89 -and !$SuspendTreasure -and !$CoordinatedStage78 -and $unit.id -eq 2 -and $s.item_cells.Count -gt 0 -and !$movedTurns.ContainsKey($turnKey) -and $unit.hp -gt $unit.max_hp*0.5 -and ($s.commands | Where-Object { $_.id -eq 1 -and $_.enabled })) {
                $graph = Send @{cmd='observe_movement_graph';index=$actor;occupied=$true}
                $routes = @($s.item_cells | ForEach-Object {
                    $dist = OriginalRouteDistances $graph.movement_graph @($_)
                    $key = "$($unit.x),$($unit.y)"
                    if ($dist.ContainsKey($key)) { [pscustomobject]@{target=$_;dist=$dist;cost=$dist[$key]} }
                } | Sort-Object cost)
                if (!$routes.Count) { throw 'No original occupied treasure route; retain checkpoint for safety review' }
                $treasure = $routes[0].target
                $s = Send @{cmd='command_select';index=1}
                $route = $routes[0].dist
                $cell = $s.reachable_cells | Where-Object { ($_.x -ne $unit.x -or $_.y -ne $unit.y) -and $route.ContainsKey("$($_.x),$($_.y)") -and $route["$($_.x),$($_.y)"] -lt $routes[0].cost } | Sort-Object { $route["$($_.x),$($_.y)"] } | Select-Object -First 1
                $movedTurns[$turnKey] = $true
                if ($cell) {
                    @{stage=$s.stage;turn=$s.turn;actor=$actor;treasure=$treasure;destination=$cell;inventory_before=$s.inventory} | ConvertTo-Json -Depth 10 -Compress | Add-Content (Join-Path $run 'treasure-moves.jsonl') -Encoding utf8
                    $s = Send @{cmd='move_select';x=$cell.x;y=$cell.y}
                    continue
                }
                $s = Send @{cmd='battle_cancel'}
            }
            if ($victoryText -match '紅旗' -and $s.capture_cells.Count -gt 0 -and $actor -eq 0 -and !$movedTurns.ContainsKey($turnKey) -and ($s.commands | Where-Object { $_.id -eq 1 -and $_.enabled })) {
                $flag = $s.capture_cells | Sort-Object { HexDistance $_ $unit } | Select-Object -First 1
                $g=Send @{cmd='observe_movement_graph';index=$actor;occupied=$true}
                $flagRoute=OriginalRouteDistances $g.movement_graph @($flag)
                $s = Send @{cmd='command_select'; index=1}
                $cell = $s.reachable_cells | Where-Object{$flagRoute.ContainsKey("$($_.x),$($_.y)")}|Sort-Object { $flagRoute["$($_.x),$($_.y)"] } | Select-Object -First 1
                $movedTurns[$turnKey] = $true
                if ($cell -and ($cell.x -ne $unit.x -or $cell.y -ne $unit.y)) {
                    $result.capture_moves = @($result.capture_moves | Where-Object { $null -ne $_ }) + @{stage=$s.stage; turn=$s.turn; actor=$actor; target_x=$flag.x; target_y=$flag.y; x=$cell.x; y=$cell.y}
                    $s = Send @{cmd='move_select'; x=$cell.x; y=$cell.y}
                    continue
                }
                $s = Send @{cmd='battle_cancel'}
            }
            $protectOpal = $s.stage -eq 26 -and $unit.id -eq 22 -and (!$VerifyExperienceAssistance -or $unit.hp -lt $unit.max_hp * 0.6)
            if (((IsProtectedNatalia $unit) -or $protectOpal) -and $enemies.Count -gt 0 -and !$movedTurns.ContainsKey($turnKey) -and ($s.commands | Where-Object { $_.id -eq 1 -and $_.enabled })) {
                $s = Send @{cmd='command_select'; index=1}
                $cell = @($s.reachable_cells | Where-Object { $_.x -ne $unit.x -or $_.y -ne $unit.y } | Sort-Object -Descending {
                    $candidate = $_
                    ($enemies | ForEach-Object { HexDistance $candidate $_ } | Measure-Object -Minimum).Minimum
                } | Select-Object -First 1)
                $movedTurns[$turnKey] = $true
                if ($cell.Count) {
                    $result.natalia_protective_moves = @($result.natalia_protective_moves | Where-Object { $null -ne $_ }) + @{turn=$s.turn; x=$cell[0].x; y=$cell[0].y}
                    $s = Send @{cmd='move_select'; x=$cell[0].x; y=$cell[0].y}
                    continue
                }
                $s = Send @{cmd='battle_cancel'}
            }
            if ((IsProtectedNatalia $unit) -or $protectOpal) {
                $s = Send @{cmd='command_select'; index=5}
                continue
            }
            if ($ContinueStage -and $victoryText -match '脫離|撤退成功' -and !($Campaign002 -and !$EmergencyStage78Escape -and $s.stage -eq 78 -and $s.item_cells.Count -gt 0) -and $s.exit_cells.Count -gt 0 -and $actor -eq 0 -and !$movedTurns.ContainsKey($turnKey) -and ($s.commands | Where-Object { $_.id -eq 1 -and $_.enabled })) {
                $exit = $s.exit_cells | Sort-Object { [math]::Max([math]::Abs(2*($_.x-$unit.x)+($_.y-band 1)-($unit.y-band 1)),[math]::Abs($_.y-$unit.y)) } | Select-Object -First 1
                $s = Send @{cmd='command_select'; index=1}
                $cell = $s.reachable_cells | Sort-Object { [math]::Max([math]::Abs(2*($_.x-$exit.x)+($_.y-band 1)-($exit.y-band 1)),[math]::Abs($_.y-$exit.y)) } | Select-Object -First 1
                $movedTurns[$turnKey] = $true
                if ($cell -and ($cell.x -ne $unit.x -or $cell.y -ne $unit.y)) {
                    $s = Send @{cmd='move_select'; x=$cell.x; y=$cell.y}
                    continue
                }
                $s = Send @{cmd='battle_cancel'}
            }
            $strongest = ($enemies | Measure-Object attack -Maximum).Maximum
            if ($Campaign002 -and ($unit.known_skills | Where-Object { $_.id -in @(1,6) }) -and ($s.commands | Where-Object { $_.id -eq 0 -and $_.enabled })) {
                $wounded = @($s.units | Where-Object { !$_.hostile -and $_.hp -gt 0 -and ($_.status_flags -band 0xA0) -eq 0x80 -and $_.hp -lt $_.max_hp*0.8 })
                if ($wounded.Count) {
                    $s = Send @{cmd='command_select';index=0}
                    $magic = $s.attacks | Where-Object { $_.enabled -and $_.id -eq 2 } | Select-Object -First 1
                    if ($magic) {
                        $s = Send @{cmd='attack_select';index=2}
                        $heals = @($s.skills | Where-Object { $_.id -in @(1,6) -and $_.resource_failure -eq 'none' } | Sort-Object -Descending id)
                        foreach ($heal in $heals) {
                            $s = Send @{cmd='skill_select';skill_id=$heal.id}
                            $center = @($s.skill_cells | Where-Object { @($_.targets | Where-Object { $_ -in $wounded.index }).Count -gt 0 } | Sort-Object { -@($_.targets | Where-Object { $_ -in $wounded.index }).Count } | Select-Object -First 1)
                            if ($s.skill_area_supported -and $center.Count) {
                                $pendingSkillEvidence = @{actor=$actor;skill=$heal.id;ap=$unit.ap;mp=$unit.mp;st=$unit.st}
                                $s = Send @{cmd='skill_area_select';x=$center[0].x;y=$center[0].y}
                                $attacked = $true
                                break
                            }
                            $recipient = @($s.skill_targets | Where-Object { $_ -in $wounded.index } | Sort-Object { $s.units[$_].hp/$s.units[$_].max_hp } | Select-Object -First 1)
                            if ($recipient.Count -and $s.selected_skill_failure -eq 'none') {
                                $pendingSkillEvidence = @{actor=$actor;skill=$heal.id;ap=$unit.ap;mp=$unit.mp;st=$unit.st}
                                $s = Send @{cmd='target_select';index=$recipient[0]}
                                $attacked = $true
                                break
                            }
                            $s = Send @{cmd='skill_cancel'}
                        }
                        if (!$attacked) { $s = Send @{cmd='skill_cancel'} }
                    }
                    if ($attacked) { continue }
                    if ($s.battle_state -ne 1) { $s = Send @{cmd='battle_cancel'} }
                }
            }
            $criticalThreat = $Campaign002 -and $unit.hp -lt $strongest*2 -and $unit.hp -lt $unit.max_hp*0.65
            if ($enemies.Count -gt 0 -and ($criticalThreat -or $unit.hp -lt $unit.max_hp*0.3 -or ($s.stage -eq 26 -and $unit.id -eq 32 -and $unit.hp -lt $unit.max_hp*0.6) -or (!$unit.controllable -and $unit.hp -lt $strongest*2 -and !($Campaign002-and$s.stage-eq93-and$actor-in@(7,8,9)-and$unit.hp-ge$unit.max_hp*0.8)))) {
                if (!$movedTurns.ContainsKey($turnKey) -and ($s.commands | Where-Object { $_.id -eq 1 -and $_.enabled })) {
                    $s = Send @{cmd='command_select'; index=1}
                    $cell = @($s.reachable_cells) | Sort-Object -Descending {
                        $candidate = $_
                        ($enemies | ForEach-Object { [math]::Max([math]::Abs(2*($candidate.x-$_.x)+($candidate.y-band 1)-($_.y-band 1)),[math]::Abs($candidate.y-$_.y)) } | Measure-Object -Minimum).Minimum
                    } | Select-Object -First 1
                    $movedTurns[$turnKey] = $true
                    if ($cell -and ($cell.x -ne $unit.x -or $cell.y -ne $unit.y)) {
                        $result.protective_moves = @($result.protective_moves | Where-Object { $null -ne $_ }) + @{actor=$actor; turn=$s.turn; hp=$unit.hp; x=$cell.x; y=$cell.y}
                        $s = Send @{cmd='move_select'; x=$cell.x; y=$cell.y}
                        continue
                    }
                    $s = Send @{cmd='battle_cancel'}
                }
                $s = Send @{cmd='command_select'; index=5}
                continue
            }
            if (!($s.commands | Where-Object { $_.id -eq 0 -and $_.enabled })) {
                $s = Send @{cmd='command_select'; index=5}
                for ($confirm=0; $confirm -lt 3 -and $s.battle_state -eq 5 -and $s.response_required -and $s.modal -eq 'none'; $confirm++) { $s = Send @{cmd='battle_confirm'} }
                continue
            }
            if ($stage17Commit) {
                $s = Send @{cmd='command_select'; index=0}
                $magic = $s.attacks | Where-Object { $_.enabled -and $_.id -eq 2 } | Select-Object -First 1
                if ($magic) {
                    $s = Send @{cmd='attack_select'; index=$magic.id; expect_after=@{modal='skills'}}
                    $skills = @($s.skills | Where-Object { $_.resource_failure -eq 'none' -and !$unpaidSkills.ContainsKey("$($s.stage):$actor`:$($_.id)") } | Sort-Object @{Expression={ if ($_.id -eq 21) { 0 } else { 1 } }}, id)
                    foreach ($skill in $skills) {
                        $s = Send @{cmd='skill_select'; skill_id=$skill.id}
                        if ($s.skill_area_supported) {
                            $center = $s.skill_cells | Where-Object { $_.targets -contains $stage17Objective.index } | Select-Object -First 1
                            if ($center) {
                                $caster = $s.units[$actor]
                                $pendingSkillEvidence = @{actor=$actor; skill=$skill.id; ap=$caster.ap; mp=$caster.mp; st=$caster.st}
                                $result.stage17_terminal_skill = @{actor=$actor; skill=$skill.id; x=$center.x; y=$center.y; target=$stage17Objective.index}
                                $s = Send @{cmd='skill_area_select'; x=$center.x; y=$center.y}
                                $attacked = $true
                                break
                            }
                        }
                        if ($s.skill_targets -contains $stage17Objective.index -and $s.selected_skill_failure -eq 'none') {
                            $caster = $s.units[$actor]
                            $pendingSkillEvidence = @{actor=$actor; skill=$skill.id; ap=$caster.ap; mp=$caster.mp; st=$caster.st}
                            $result.stage17_terminal_skill = @{actor=$actor; skill=$skill.id; target=$stage17Objective.index}
                            $s = Send @{cmd='target_select'; index=$stage17Objective.index}
                            $attacked = $true
                            break
                        }
                        $s = Send @{cmd='skill_cancel'}
                    }
                    if ($attacked) { continue }
                    $s = Send @{cmd='skill_cancel'; expect_after=@{modal='none'}}
                }
                if ($s.battle_state -ne 1) { $s = Send @{cmd='battle_cancel'} }
            }
            $s = Send @{cmd='command_select'; index=0}
            if ($s.reward_report -or $s.campaign_rewards -or $s.campaign_defeated -or $s.modal -eq 'campaign') { continue }
            $basics = @($s.attacks | Where-Object { $_.enabled -and $_.id -notin @(2,3) })
            $attacked = $false
            foreach ($basic in $basics) {
                $s = Send @{cmd='attack_select'; index=$basic.id}
                $target = $s.attack_previews | Where-Object { $key="$($s.stage):$actor`:$($basic.id):$($_.index)"; $_.damage -gt 0 -and (!$ineffectiveAttacks.ContainsKey($key) -or $ineffectiveAttacks[$key] -lt 3) } | ForEach-Object {
                    $score = CombatTargetScore $unit $s.units[$_.index] (IsObjectiveTarget $s.units[$_.index])
                    if ($_.damage -ge $s.units[$_.index].hp) { $score += 20000 }
                    [pscustomobject]@{ index=$_.index; score=$score }
                } | Sort-Object -Property score -Descending | Select-Object -First 1
                if ($target) { $target = $target.index }
                if ($null -ne $target) {
                    $key="$($s.stage):$actor`:$($basic.id):$target"
                    $pendingAttack = @{key=$key; before=(CombatFingerprint $s)}
                    $s = Send @{cmd='target_select'; index=$target}
                    $attacked = $true
                    break
                }
                $s = Send @{cmd='battle_cancel'}
                if ($s.battle_state -eq 1) { $s = Send @{cmd='command_select'; index=0} }
            }
            if ($attacked) { continue }
            $magic = $s.attacks | Where-Object { $_.enabled -and $_.id -in @(2,3) } | Select-Object -First 1
            if ($magic) {
                $s = Send @{cmd='attack_select'; index=$magic.id; expect_after=@{modal='skills'}}
                $skills = @($s.skills | Where-Object { $_.resource_failure -eq 'none' -and !$unpaidSkills.ContainsKey("$($s.stage):$actor`:$($_.id)") } | Sort-Object {if($Stage89Preparation-and$s.stage-eq89-and$_.id-in@(2,34,54,25)){0}else{1}})
                if($Campaign002-and$s.stage-eq93-and$actor-eq7){$skills=@($skills|Where-Object{$_.id-in@(95,97,99)}|Sort-Object {if($_.id-eq99){0}else{1}});}
                if($Campaign002-and$s.stage-eq93-and$s.turn-ge40){$skills=@($skills|Where-Object{$_.id-ne33-and!($actor-eq7)});}
                if($Campaign002-and$s.stage-in@(89,92,93,96,97,98,99,101)-and$actor-ne7){$skills=@($skills|Where-Object{$_.effect-eq1-or$_.id-in@(2,25,34,54)-or($s.stage-eq93-and$_.id-eq33)}|Sort-Object {if($s.stage-eq93-and$_.id-eq33){-5}elseif($s.stage-eq93-and$_.id-eq36){-4}elseif($s.stage-eq93-and$_.id-eq24){-3}elseif($s.stage-eq93-and$s.turn-ge22-and$_.id-eq26){-3}elseif($s.turn-ge15-and$_.id-eq36){-2}elseif($s.turn-ge15-and$_.id-eq21){-1}elseif($_.id-eq24){0}elseif($_.id-eq36){1}elseif($_.effect-eq1){2}else{3}})}
                foreach ($skill in $skills) {
                    $s = Send @{cmd='skill_select'; skill_id=$skill.id}
                    if ($s.skill_area_supported) {
                        $targetedCells = @($s.skill_cells | Where-Object { $_.PSObject.Properties['targets'] -and @($_.targets).Count -gt 0 })
                        if (!$targetedCells.Count) { Write-Host "AREA SKIP skill=$($skill.id): no observed affected units; not treating destination-only cells as combat targets" }
                        foreach ($cell in $targetedCells) {
                            foreach ($targetIndex in $cell.targets) {
                                if ($null -eq $targetIndex -or $targetIndex -lt 0 -or $targetIndex -ge $s.units.Count) { throw "Invalid observed area target index for skill $($skill.id)" }
                            }
                        }
                        $center = $targetedCells | Where-Object { @($_.targets | Where-Object { $s.units[$_].hostile }).Count -gt 0 -and @($_.targets | Where-Object { !$s.units[$_].hostile }).Count -eq 0 } | Sort-Object { if($Campaign002-and$s.stage-eq89){$sum=0;foreach($i in $_.targets){$sum+=CombatTargetScore $unit $s.units[$i] $false};-$sum}else{-$_.targets.Count} } | Select-Object -First 1
                        if ($center) {
                            $caster = $s.units[$actor]
                            $pendingSkillEvidence = @{actor=$actor; skill=$skill.id; ap=$caster.ap; mp=$caster.mp; st=$caster.st}
                            $result.area_selection = @{skill=$skill.id; x=$center.x; y=$center.y; targets=@($center.targets)}
                            $s = Send @{cmd='skill_area_select'; x=$center.x; y=$center.y}
                            $attacked = $true
                            break
                        }
                    }
                    $candidate = $s.skill_targets | Where-Object { $s.units[$_].hostile } | Sort-Object { $candidate=$s.units[$_]; if($Campaign002-and$s.stage-eq89){-(CombatTargetScore $unit $candidate $false)} elseif (IsExternalHealer $candidate (IsObjectiveTarget $candidate)) { 0 } elseif (IsObjectiveTarget $candidate) { 1 } else { 2 } } | Select-Object -First 1
                    if ($null -ne $candidate -and $s.selected_skill_failure -eq 'none') {
                        $caster = $s.units[$actor]
                        $pendingSkillEvidence = @{actor=$actor; skill=$skill.id; ap=$caster.ap; mp=$caster.mp; st=$caster.st}
                        $s = Send @{cmd='target_select'; index=$candidate}
                        $result.skill_submitted = $skill.id
                        $attacked = $true
                        break
                    }
                    $s = Send @{cmd='skill_cancel'}
                }
                if (!$attacked) { $s = Send @{cmd='skill_cancel'; expect_after=@{modal='none'}} }
            }
            if ($attacked) { continue }
            if ($s.battle_state -ne 1) { $s = Send @{cmd='battle_cancel'} }
            if ($s.stage -eq 17 -and $stage17Objective -and !$movedTurns.ContainsKey($turnKey) -and ($s.commands | Where-Object { $_.id -eq 1 -and $_.enabled })) {
                $s = Send @{cmd='command_select'; index=1}
                $cell = @($s.reachable_cells | Where-Object { $_.x -ne $unit.x -or $_.y -ne $unit.y } | Sort-Object {
                    $candidate = $_
                    $distance = HexDistance $candidate $stage17Objective
                    $threat = @($enemies | ForEach-Object { HexDistance $candidate $_ } | Measure-Object -Minimum).Minimum
                    $distance + (if ($threat -le 1) { 3 } else { 0 })
                } | Select-Object -First 1)
                $movedTurns[$turnKey] = $true
                if ($cell.Count) {
                    $result.stage17_rally_moves = @($result.stage17_rally_moves | Where-Object { $null -ne $_ }) + @{actor=$actor; turn=$s.turn; x=$cell[0].x; y=$cell[0].y; target=$stage17Objective.index}
                    $s = Send @{cmd='move_select'; x=$cell[0].x; y=$cell[0].y}
                    continue
                }
                $s = Send @{cmd='battle_cancel'}
            }
            if ($s.battle_state -eq 1 -and !$movedTurns.ContainsKey($turnKey) -and ($s.commands | Where-Object { $_.id -eq 1 -and $_.enabled })) {
                $unit = $s.units[$actor]
                $collector = ChooseItemCollector $s
                $itemCell = if ($s.stage -ne 89 -and !$SuspendTreasure -and $collector -eq $actor -and $s.item_cells) { @($s.item_cells | Sort-Object { HexDistance $_ $unit } | Select-Object -First 1) } else { @() }
                $enemy = $s.units | Where-Object { $_.hostile -and $_.present -and $_.hp -gt 0 } | Sort-Object { -(CombatTargetScore $unit $_ (IsObjectiveTarget $_)) } | Select-Object -First 1
                if ($CoordinatedStage78 -and $s.stage -eq 78 -and $unit.id -ne 1) { $enemy=$s.units[0] }
                if ($itemCell.Count -and $s.stage -ne 26) { $enemy = [pscustomobject]@{ x=$itemCell[0].x; y=$itemCell[0].y; item=$true } }
                if ($enemy) {
                    $combatRoute = $null
                    if ($Campaign002 -and $SuspendTreasure) {
                        $graph = Send @{cmd='observe_movement_graph';index=$actor;occupied=$true}
                        $goals = @($graph.movement_graph | ForEach-Object { [pscustomobject]@{x=$_[0];y=$_[1]} } | Where-Object { (HexDistance $_ $enemy) -le 2 })
                        if ($s.stage -eq 89 -and !($s.units[0].abilities-band0x40000)) {
                            $ward=$s.units[6]
                            $goals=@($graph.movement_graph|ForEach-Object{[pscustomobject]@{x=$_[0];y=$_[1]}}|Where-Object{(HexDistance $_ $ward)-le4})
                        }
                        $combatRoute = OriginalRouteDistances $graph.movement_graph $goals
                    }
                    $s = Send @{cmd='command_select'; index=1}
                    $cell = $s.reachable_cells | Where-Object { $_.x -ne $unit.x -or $_.y -ne $unit.y } | Sort-Object { $key = "$actor`:$($_.x):$($_.y)"; $visits = 0; if ($visitedCells.ContainsKey($key)) { $visits = $visitedCells[$key] }; [math]::Max([math]::Abs(2*($_.x-$enemy.x)+($_.y-band 1)-($enemy.y-band 1)),[math]::Abs($_.y-$enemy.y)) + 2*$visits } | Select-Object -First 1
                    if ($combatRoute) {
                        $cell = $s.reachable_cells | Where-Object { $combatRoute.ContainsKey("$($_.x),$($_.y)") -and ($_.x -ne $unit.x -or $_.y -ne $unit.y) } | Sort-Object { $combatRoute["$($_.x),$($_.y)"] } | Select-Object -First 1
                    }
                    if ($Campaign002 -and (HasHealingSkill $unit) -and !($DynamicWeakProtection-and$actor-in@(0,2,4)) -and !((($Stage98Preparation-and$s.stage-in@(98,99))-or($Stage101Protection-and$s.stage-eq101))-and$actor-in@(0,1,2,4)) -and !($s.stage-in@(92,93)-and$actor-eq1)) {
                        $legalCells = @($s.reachable_cells) + @([pscustomobject]@{x=$unit.x;y=$unit.y})
                        $fields = @()
                        foreach ($foe in $enemies) {
                            $g = Send @{cmd='observe_movement_graph';index=$foe.index;occupied=$true}
                            $reverseEdges = @($g.movement_graph | ForEach-Object { ,@($_[2],$_[3],$_[0],$_[1],$_[4]) })
                            $distance = OriginalRouteDistances $reverseEdges @($foe)
                            $cells = @($distance.Keys | Where-Object { $distance[$_] -le $g.movement_budget } | ForEach-Object { $xy=$_ -split ','; [pscustomobject]@{x=[int]$xy[0];y=[int]$xy[1]} })
                            $fields += [pscustomobject]@{cells=$cells;range=$g.maximum_action_range}
                        }
                        $escorts = @($s.units | Where-Object { $_.controllable -and $_.hp -gt 0 -and $_.index -ne $actor -and !(HasHealingSkill $_) })
                        $cell = $legalCells | Sort-Object { HealerExposure $_ $fields }, { $p=$_; ($escorts | ForEach-Object { HexDistance $p $_ } | Measure-Object -Minimum).Minimum } | Select-Object -First 1
                        @{stage=$s.stage;turn=$s.turn;actor=$actor;from=@{x=$unit.x;y=$unit.y};destination=$cell;exposure=(HealerExposure $cell $fields);escorts=$escorts} | ConvertTo-Json -Depth 6 -Compress | Add-Content "$run\healer-safety.jsonl"
                        $s = Send @{cmd='observe'}
                        if ($cell.x -eq $unit.x -and $cell.y -eq $unit.y) { $cell=$null }
                    }
                    $movedTurns[$turnKey] = $true
                    if ($cell) {
                        $key = "$actor`:$($cell.x):$($cell.y)"
                        if (!$visitedCells.ContainsKey($key)) { $visitedCells[$key] = 0 }
                        $visitedCells[$key]++
                        $s = Send @{cmd='move_select'; x=$cell.x; y=$cell.y}
                        continue
                    }
                    $s = Send @{cmd='battle_cancel'}
                }
            }
            if ($s.battle_state -eq 1) {
                $s = Send @{cmd='command_select'; index=5}
                for ($confirm=0; $confirm -lt 3 -and $s.battle_state -eq 5 -and $s.response_required -and $s.modal -eq 'none'; $confirm++) { $s = Send @{cmd='battle_confirm'} }
            }
            continue
        }
        if ($s.scene -eq 'battle' -and $s.modal -eq 'none' -and $s.battle_state -eq 0) {
            $available = @($s.units | Where-Object { ($_.controllable -or ($Campaign002-and$s.stage-eq89-and$_.id-eq27) -or ($Campaign002-and$s.stage-eq93-and$_.index-in@(7,8,9,10))) -and $_.selectable }|Sort-Object {if($Stage93CooperativePreparation-and$_.index-eq4){-1}else{$_.index}})
            if ($Campaign002) { $available = @($available | Sort-Object { if($Stage89Preparation-and$s.stage-eq89-and$s.turn-eq1-and$_.index-in@(0,1)-and!$protectionBuffs.ContainsKey($_.index)){ -100+$_.index } elseif ($s.stage-eq89) { HexDistance $_ $s.units[6] } elseif (($EmergencyStage78Escape -or $CoordinatedStage78) -and $_.id -eq 1) { -2 } elseif ($_.promotion_eligible) { -1 } elseif ($_.id -eq 2) { 0 } elseif ($_.id -eq 1) { 1 } else { 2 } }) }
            if($Stage93CooperativePreparation-and$s.stage-eq93){$available=@($available|Sort-Object {if($_.index-eq4){-10}else{$_.index}})}
            if($Stage96GuardCircle-and$s.stage-eq96){
                $bao=$s.units[6]
                if($bao.selectable-and$bao.hp-gt0-and$bao.index-notin$available.index){$available+=,$bao}
                $available=@($available|Sort-Object{if($_.index-eq6){-20}elseif($_.index-eq3){-10}else{$_.index}})
            }
            if($Stage101Protection-and$s.stage-eq101){
                if($s.units[8].selectable-and8-notin$available.index){$available+=,$s.units[8]}
                $available=@($available|Sort-Object{if($_.index-eq8){-30}elseif($_.index-eq6){-20}elseif($_.index-eq3){-10}else{$_.index}})
            }
            if($DynamicWeakProtection){$available=@($available|Sort-Object{if($_.index-ne0-and(IsOriginalFailureTarget $s $_.index)){-40}elseif($_.hp-lt$_.max_hp*0.4){-38}elseif($s.stage-eq109-and$_.index-eq12){-35}elseif($_.index-in@(5,6,7,8)){-20+$_.index}elseif($_.index-eq3){-10}else{$_.index}})}
            $unit = $available | Select-Object -First 1
            if ($unit) {
                $s = Send @{cmd='select_unit'; index=$unit.index; expect_after=@{selected=$unit.index; battle_state=1}}
                continue
            }
            $s = Send @{cmd='end_turn'}
            continue
        }
        if ($s.scene -eq 'battle' -or $s.modal -notin @('none','campaign') -or $s.choosing) {
            $result.reason = "Missing semantic controller coverage: scene=$($s.scene), modal=$($s.modal), phase=$($s.prologue_phase)"
            break
        }
        if ($s.scene -eq 'prologue' -and $s.prologue_phase -eq 15 -and !$s.blocker) {
            $s = Send @{cmd='wait'; ms=120}
            continue
        }
        # 缺少玩家可读对白时，不以内部事件编号代替剧情观察。
        if (!$s.PSObject.Properties['dialogue']) {
            $result.reason = 'Missing structured player-visible dialogue content; refusing blind advance'
            break
        }
        $command = 'dialogue_advance'
        if ($s.text_revealing) { $command = 'dialogue_reveal' }
        $s = Send @{cmd=$command; expect_before=@{scene=$s.scene; prologue_phase=$s.prologue_phase}}
    }
    if (!$Visible) {
        $null = Send @{cmd='quit'}
        $game.StandardInput.Close()
        if (!$game.WaitForExit(60000)) { throw 'Game did not exit' }
        if ($game.ExitCode -ne 0) { throw "Game exit code $($game.ExitCode)" }
    }
} catch {
    $result.reason = $_.Exception.Message
    $result.error_location = $_.InvocationInfo.PositionMessage
    $result.error_stack = $_.ScriptStackTrace
} finally {
    if ($Visible -and !$game.HasExited -and !$script:requestPending) {
        $null = Send @{cmd='release_control'}
        $result.retained_window_pid = $game.Id
        Write-Host "Controller stopped; window retained for manual control, pid=$($game.Id)"
    } elseif (!$game.HasExited) { Stop-Process -Id $game.Id; $game.WaitForExit() }
    if ($game.HasExited) {
        if ($errors.Wait(5000)) { $errors.Result | Set-Content -LiteralPath (Join-Path $run 'stderr.log') }
        else {
            $result.stderr_capture_error = 'stderr stream did not close within five seconds after game exit'
            Write-Warning $result.stderr_capture_error
        }
    }
    $log.Dispose()
    $game.Dispose()
    $result.requests = $script:sequence
    $result.elapsed_ms = $clock.ElapsedMilliseconds
    $result | ConvertTo-Json -Depth 10 | Set-Content -LiteralPath (Join-Path $run 'result.json') -Encoding utf8
}
$result
Write-Output "Evidence: $run"
if ($result.status -ne 'passed') { exit 2 }
