param(
    [Parameter(Mandatory=$true)][string]$Save,
    [Parameter(Mandatory=$true)][string]$ExpectedHash,
    [Parameter(Mandatory=$true)][int]$ExpectedStage,
    [Parameter(Mandatory=$true)][int]$ExpectedTurn,
    [Parameter(Mandatory=$true)][string]$Executable,
    [Parameter(Mandatory=$true)][string]$Actions,
    [string]$PostActions='',
    [switch]$ApproachFlag,
    [switch]$AdvanceNarrative,
    [switch]$FinishVictory,
    [switch]$ValidateDeparture,
    [switch]$FinishTimedTarget,
    [switch]$CoordinatedTimedTarget,
    [switch]$AssistTimedMain,
    [switch]$CollectFinalMineral,
    [switch]$SettleAutomaticRound,
    [switch]$EnterBattle,
    [switch]$PromoteRoster,
    [int]$FocusEnemyId=-1,
    [string]$PromotionHistory='',
    [int]$VictoryChoice=-1,
    [string]$VictoryChoiceText='',
    [switch]$CommitAutomaticVictory,
    [ValidateRange(1,100)][int]$AutomaticRounds=1,
    [ValidateRange(1,300)][int]$RecoveryTimeoutSeconds=15,
    [ValidateRange(1,15)][int]$RecoveryHeartbeatSeconds=15,
    [ValidateRange(10,3600)][int]$AutomaticTimeoutSeconds=900,
    [int]$ApproachEnemy=-1
)
$ErrorActionPreference='Stop'
. "$PSScriptRoot\campaign002-branch.ps1"
$source=(Resolve-Path $Save).Path
if((Get-FileHash $source).Hash-ne$ExpectedHash){throw 'Source hash mismatch; not loading'}
$root=(Resolve-Path "$PSScriptRoot\..\..").Path
$run=Join-Path $root ('S2NE\out\campaign002-direct-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $run|Out-Null
$info=[Diagnostics.ProcessStartInfo]::new()
$info.FileName=(Resolve-Path $Executable).Path
$info.Arguments="--stdio `"$root`" --save-root `"$run\session`" --load `"$source`" --headless-speed"
$info.UseShellExecute=$false
$info.RedirectStandardInput=$true
$info.RedirectStandardOutput=$true
$info.RedirectStandardError=$true
$info.StandardInputEncoding=[Text.UTF8Encoding]::new($false)
$info.StandardOutputEncoding=[Text.UTF8Encoding]::new($false)
$info.Environment['SDL_VIDEODRIVER']='dummy'
$info.Environment['SDL_AUDIODRIVER']='dummy'
$game=[Diagnostics.Process]::Start($info)
$errors=$game.StandardError.ReadToEndAsync()
$sequence=0
$safeToClose=$false
$readPending=$null
$progressWatch=@{key=$null;since=[DateTime]::UtcNow}
$terminalReturned=$false
if(($PromoteRoster -or $SettleAutomaticRound) -and !$PromotionHistory){throw 'Original automatic path requires verified continuous-source promotion history'}
$attempts=@{}
if($PromotionHistory){$attempts=Get-Content $PromotionHistory -Raw|ConvertFrom-Json -AsHashtable}
function Audit-Roster($State){
    $audit=[Collections.Generic.List[object]]::new()
    $State=Invoke-CampaignRosterAudit $State $attempts {param($q) Send $q} $audit
    $audit|ConvertTo-Json -Depth 30|Add-Content "$run\promotion-audits.jsonl" -Encoding utf8
    $attempts|ConvertTo-Json -Depth 15|Set-Content "$run\promotion-history.json" -Encoding utf8
    return $State
}
function Protect-WeakCompanion($State){
    $actor=@($State.units|Where-Object{$_.id-eq11-and$_.hp-gt0-and$_.selectable})
    if(!$actor.Count){return $State}
    $State=Send @{cmd='select_unit';index=$actor[0].index}
    if(@($State.commands|Where-Object{$_.id-eq1-and$_.enabled}).Count){
        $State=Send @{cmd='command_select';index=1}
        $enemies=@($State.units|Where-Object{$_.hostile-and$_.hp-gt0-and($_.status_flags-band128)})
        $cell=$State.reachable_cells|Sort-Object -Descending { $p=$_;($enemies|ForEach-Object{[Math]::Abs($_.x-$p.x)+[Math]::Abs($_.y-$p.y)}|Measure-Object -Minimum).Minimum }|Select-Object -First 1
        if($cell){$State=Send @{cmd='move_select';x=$cell.x;y=$cell.y};$State=Send @{cmd='await_state';max_frames=4000;expect_after=@{movement_active=$false}}}
        else{$State=Send @{cmd='battle_cancel'}}
    }
    if(@($State.commands|Where-Object{$_.id-eq5-and$_.enabled}).Count){$State=Send @{cmd='command_select';index=5};for($i=0;$i-lt3-and$State.battle_state-eq5;$i++){$State=Send @{cmd='battle_confirm'}}}
    if($State.battle_state-ne0){$State=Send @{cmd='battle_cancel'}}
    return $State
}
function Approach-OriginalTarget($State){
        if($FocusEnemyId-lt0){return $State}
        $enemy=@($State.units|Where-Object{$_.id-eq$FocusEnemyId-and$_.hp-gt0})
        $actor=@($State.units|Where-Object{$_.id-eq1-and$_.selectable})
        if(!$enemy.Count-or!$actor.Count){return $State}
        $graph=Send @{cmd='observe_movement_graph';index=$actor[0].index;occupied=$false}
        $reverse=@{}
        foreach($edge in $graph.movement_graph){$key="$($edge[2]),$($edge[3])";if(!$reverse.ContainsKey($key)){$reverse[$key]=[Collections.Generic.List[object]]::new()};$reverse[$key].Add($edge)}
        $dist=@{};$queue=[Collections.Generic.PriorityQueue[string,int]]::new()
        foreach($edge in $graph.movement_graph){if([Math]::Abs($edge[2]-$enemy[0].x)+[Math]::Abs($edge[3]-$enemy[0].y)-le2){$key="$($edge[2]),$($edge[3])";if(!$dist.ContainsKey($key)){$dist[$key]=0;$queue.Enqueue($key,0)}}}
        while($queue.Count){$key=$queue.Dequeue();foreach($edge in $reverse[$key]){if(!$edge){continue};$from="$($edge[0]),$($edge[1])";$cost=$dist[$key]+$edge[4];if(!$dist.ContainsKey($from)-or$cost-lt$dist[$from]){$dist[$from]=$cost;$queue.Enqueue($from,$cost)}}}
        $State=Send @{cmd='select_unit';index=$actor[0].index}
        if(@($State.commands|Where-Object{$_.id-eq1-and$_.enabled}).Count){
            $State=Send @{cmd='command_select';index=1}
            $cell=$State.reachable_cells|Where-Object{$dist.ContainsKey("$($_.x),$($_.y)")}|Sort-Object{$dist["$($_.x),$($_.y)"]}|Select-Object -First 1
            if($cell){$State=Send @{cmd='move_select';x=$cell.x;y=$cell.y};$State=Send @{cmd='await_state';max_frames=4000;expect_after=@{movement_active=$false}}}
            else{$State=Send @{cmd='battle_cancel'}}
        }
        if(@($State.commands|Where-Object{$_.id-eq5-and$_.enabled}).Count){$State=Send @{cmd='command_select';index=5};for($i=0;$i-lt3-and$State.battle_state-eq5;$i++){$State=Send @{cmd='battle_confirm'}}}
        if($State.battle_state-ne0){$State=Send @{cmd='battle_cancel'}}
        return $State
    }
function Send($q){
    if($q.cmd-eq'assist_experience'-and$ExpectedStage-ge201){throw 'Campaign003 has no experience assistance authorization'}
    if($FinishTimedTarget-and$q.cmd-eq'end_turn'-and$script:s.turn-ge15){
        throw 'Timed branch stops at T15 legal boundary; do not silently commit departure branch'
    }
    if($script:readPending){
        if(!$script:readPending.Wait(60000)){throw 'Prior response pending for 60 seconds; no new request sent'}
        $late=$script:readPending.Result|ConvertFrom-Json
        @{late_response=$late}|ConvertTo-Json -Depth 100 -Compress|Add-Content "$run\interaction.jsonl" -Encoding utf8
        $script:s=$late.state
        $script:readPending=$null
    }
    $script:sequence++;$q.id=$script:sequence
    $game.StandardInput.WriteLine(($q|ConvertTo-Json -Compress -Depth 20))
    $game.StandardInput.Flush()
    $responseClock=[Diagnostics.Stopwatch]::StartNew()
    while($true){
    $pending=$game.StandardOutput.ReadLineAsync()
    $script:readPending=$pending
    $remaining=[Math]::Max(1,60000-$responseClock.ElapsedMilliseconds)
    if($responseClock.ElapsedMilliseconds-ge60000-or!$pending.Wait($remaining)){
        @{reason='protocol_response_timeout_60s';request=$q;last_state=$script:s|Select-Object stage,turn,scene,modal,prologue_phase,story_event,story_line,interaction;pending_response=$true}|ConvertTo-Json -Depth 10|Set-Content "$run\stall.json" -Encoding utf8
        throw 'Protocol response exceeded 60 seconds; pending action must not be repeated'
    }
    if($null-eq$pending.Result){
        $script:readPending=$null
        $snapshot=Join-Path $root "S2NE\out\strengthened-flow-acceptance\run-$($game.Id)-white-ending-viewed.sav"
        if($script:s.ending-and$game.WaitForExit(10000)-and$game.ExitCode-eq0-and$errors.IsCompleted-and
            $errors.Result.Contains("Native ending presentation phase=$([int]$script:s.ending.pages+1)/$($script:s.ending.pages) returned")-and
            $errors.Result.Contains('Native41E9CF presentation returned after movie3;40D7CB returns to WinMain428F2E cleanup/exit.')-and
            (Test-Path $snapshot)-and(Get-Item $snapshot).LastWriteTimeUtc-ge$game.StartTime.ToUniversalTime()){
            $script:terminalReturned=$true;$script:safeToClose=$true
            @{request=$q;normal_native_exit=$true;exit_code=0;snapshot=$snapshot;sha256=(Get-FileHash $snapshot).Hash}|ConvertTo-Json -Compress|Add-Content "$run\interaction.jsonl" -Encoding utf8
            Copy-Item $snapshot "$run\ending-terminal.sav"
            @{native_returned=$true;exit_code=0;sha256=(Get-FileHash $snapshot).Hash}|ConvertTo-Json|Set-Content "$run\ending-complete.json" -Encoding utf8
            return $script:s
        }
        throw 'Unexpected protocol EOF; no verified native terminal return'
    }
    $responseText=$pending.Result
    if(!$responseText.TrimStart().StartsWith('{')){
        $jsonStart=$responseText.IndexOf('{"')
        if($jsonStart-gt0){$responseText=$responseText.Substring($jsonStart)}
    }
    try{$response=$responseText|ConvertFrom-Json -ErrorAction Stop}
    catch{Add-Content "$run\stdout-non-json.log" $pending.Result -Encoding utf8;continue}
    if($response.id-ne$script:sequence){Add-Content "$run\stdout-unmatched-json.log" $pending.Result -Encoding utf8;continue}
    break
    }
    $script:readPending=$null
    @{request=$q;response=$response}|ConvertTo-Json -Depth 100 -Compress|Add-Content "$run\interaction.jsonl" -Encoding utf8
    $response.state|ConvertTo-Json -Depth 100|Set-Content "$run\state-$sequence.json" -Encoding utf8
    $script:s=$response.state
    if($q.cmd-eq'save_checkpoint'-and$response.ok){$script:safeToClose=$true}
    elseif($q.cmd-notin@('observe','save_checkpoint')){$script:safeToClose=$false}
    if(!$response.ok){throw $response.error}
    if((Update-CampaignProgressWatch $progressWatch $response.state ([DateTime]::UtcNow)) -and $q.cmd -ne 'quit'){
        @{reason='semantic_no_progress_60s';request=$q;response=$response|Select-Object id,ok,error,progress;state=$response.state|Select-Object stage,turn,scene,modal,prologue_phase,story_event,story_line,interaction}|ConvertTo-Json -Depth 10|Set-Content "$run\stall.json" -Encoding utf8
        throw 'No real semantic progress for 60 seconds; inspect original input/successor before retry'
    }
    Write-Host "request=$sequence cmd=$($q.cmd) stage=$($response.state.stage) turn=$($response.state.turn) modal=$($response.state.modal)"
    foreach($list in @('battle_menu_items','commands','attacks','skills','choices','interbattle_items','inn_items','church_items','shop_options','shop_items','deployment_items','settings_items','promotion_candidates','attack_targets_items','skill_targets_items','revival_recipients_items','usable_item_options','semantic_actions')){
        foreach($item in $response.state.$list){
            $label=$item.name;if(!$label){$label=$item.text}
            Write-Host "  $list index=$($item.index) id=$($item.id) kind=$($item.kind) return=$($item.return_code) command=$($item.command) name=$label"
        }
    }
    if($response.state.confirmation){Write-Host "  confirmation id=$($response.state.confirmation.id) text=$($response.state.confirmation.text)"}
    return $response.state
}
try{
    $s=Send @{cmd='observe'}
    if($s.stage-ne$ExpectedStage-or$s.turn-ne$ExpectedTurn){throw 'Source stage/turn mismatch; no actions dispatched'}
    while($s.briefing){$s=Send @{cmd='briefing_advance'}}
    if($s.prologue_phase -eq 4 -and $s.showing_objectives -and $s.response_required -and $s.interaction.mode -eq 'input' -and $s.interaction.context -eq 'campaign'){$s=Send @{cmd='objectives_confirm'}}
    while($s.stage -eq $ExpectedStage -and $s.scene -eq 'prologue' -and !$s.battle_intro -and !$s.deployment_requested -and !$s.computer_actions -and !$s.interaction.context -and $s.response_required -and !$s.showing_objectives){
        if($s.dialogue -and $s.dialogue.text){
            $cmd='dialogue_advance';if($s.text_revealing){$cmd='dialogue_reveal'}
            $s=Send @{cmd=$cmd};continue
        }
        $s=Send @{cmd='await_state';max_frames=1200;expect_after=@{response_required=$true}}
        if($s.showing_objectives -and $s.interaction.mode -eq 'input' -and $s.interaction.context -eq 'campaign'){$s=Send @{cmd='objectives_confirm'}}
    }
    if($s.deployment_requested){$s=Send @{cmd='deployment_auto'}}
    if($EnterBattle){$s=Send @{cmd='interbattle_select';index=3}}
    if($EnterBattle -and $s.deployment_requested){$s=Send @{cmd='deployment_auto'}}
    while($EnterBattle -and $s.scene -ne 'battle'){
        if($s.briefing){$s=Send @{cmd='briefing_advance'};continue}
        if($s.response_required -and $s.dialogue -and $s.dialogue.text){
            $cmd='dialogue_advance';if($s.text_revealing){$cmd='dialogue_reveal'}
            $s=Send @{cmd=$cmd};continue
        }
        if($s.deployment_requested){$s=Send @{cmd='deployment_auto'};continue}
        if($s.modal -eq 'deployment'){$s=Send @{cmd='await_state';max_frames=1200;expect_after=@{response_required=$true}};continue}
        $s=Send @{cmd='await_state';max_frames=4000;expect_after=@{response_required=$true}}
    }
    if($EnterBattle -and $s.scene -eq 'battle'){$s=Send @{cmd='wait';ms=1000}}
    $battleStage=$s.stage
    if($PromoteRoster -or $SettleAutomaticRound){
        $s=Audit-Roster $s
        if($SettleAutomaticRound){$s=Protect-WeakCompanion $s}
        if($SettleAutomaticRound){$s=Approach-OriginalTarget $s}
        $s=Send @{cmd='save_checkpoint';slot=5}
    }
    foreach($q in (Get-Content $Actions -Raw|ConvertFrom-Json -AsHashtable)){
        if($q.cmd-eq'select_unit'){
            for($settle=0;$settle-lt200-and($s.battle_intro-or$s.computer_actions-or$s.input_locked-or$s.modal-in@('experience','growth','learning','campaign'));$settle++){
                if($s.modal-in@('experience','growth','learning')-and!$s.computer_actions){$s=Send @{cmd='growth_confirm'}}
                elseif($s.response_required-and$s.dialogue.text){$s=Send @{cmd='dialogue_advance'}}
                else{$s=Send @{cmd='wait';ms=1000}}
            }
        }
        if($q.cmd-eq'select_unit'-and$s.selected-eq$q.index-and$s.battle_state-eq1){continue}
        $s=Send $q
        if($q.cmd -eq 'open_system_menu' -and $s.modal -ne 'battle_menu'){$s=Send @{cmd='open_system_menu'}}
        if($q.cmd -eq 'menu_select' -and $s.modal -ne 'battle_menu'){throw 'Original battle menu was not presented; evidence preserved'}
    }
    if($AssistTimedMain){
        foreach($actorId in @(1,2,3,5,6)){
            for($pass=0;$pass-lt80;$pass++){
                $actor=@($s.units|Where-Object{$_.id-eq$actorId})[0]
                if(!$actor-or$actor.hp-le0){break}
                if($actor.level-ge90){break}
                $before=$actor
                $s=Send @{cmd='assist_experience';index=$actor.index;amount=999}
                $added=999
                for($g=0;$g-lt150;$g++){
                    if($s.modal-in@('growth','learning','experience')){$s=Send @{cmd='growth_confirm'};continue}
                    if($s.modal-eq'none'-and!$s.computer_actions-and!$s.input_locked){break}
                    $s=Send @{cmd='wait';ms=1000}
                }
                @{actor_id=$actorId;requested=$added;before=$before;after=$s.units[$actor.index]}|ConvertTo-Json -Depth 25 -Compress|Add-Content "$run\authorized-xp-ledger.jsonl" -Encoding utf8
            }
        }
        $s=Send @{cmd='save_checkpoint';slot=5}
    }
                if($CollectFinalMineral){
                    for($n=0;$n-lt1600;$n++){
                        if($s.campaign_defeated){throw 'Final mineral route defeated'}
                        if($s.modal-in@('growth','learning','experience')){if($s.computer_actions){$s=Send @{cmd='wait';ms=1000}}else{$s=Send @{cmd='growth_confirm'}};continue}
                        if($s.response_required-and$s.dialogue-and$s.dialogue.text){$cmd='dialogue_advance';if($s.text_revealing){$cmd='dialogue_reveal'};$s=Send @{cmd=$cmd};continue}
                        if($s.computer_actions-or$s.input_locked-or$s.movement_active-or$s.combat_feedback_active-or$s.battle_intro){$s=Send @{cmd='wait';ms=1000};continue}
                        if($s.inventory[300]-gt0){$s|ConvertTo-Json -Depth 100|Set-Content "$run\mineral-collected.json" -Encoding utf8;$s=Send @{cmd='save_checkpoint';slot=5};break}
                        $actor=$s.units[0]
                        if($s.battle_state-ne0){$s=Send @{cmd='battle_cancel'};continue}
                        if(!$actor.selectable){
                            $s=Protect-WeakCompanion $s
                            if($s.computer_actions-or$s.modal-ne'none'){continue}
                            $s=Send @{cmd='save_checkpoint';slot=5};$s=Send @{cmd='end_turn'};continue
                        }
                        $graph=Send @{cmd='observe_movement_graph';index=0;occupied=$true}
                        $reverse=@{}
                        foreach($edge in $graph.movement_graph){$key="$($edge[2]),$($edge[3])";if(!$reverse.ContainsKey($key)){$reverse[$key]=[Collections.Generic.List[object]]::new()};$reverse[$key].Add($edge)}
                        $dist=@{'3,65'=0};$queue=[Collections.Generic.PriorityQueue[string,int]]::new();$queue.Enqueue('3,65',0)
                        while($queue.Count){$key=$queue.Dequeue();foreach($edge in $reverse[$key]){if(!$edge){continue};$from="$($edge[0]),$($edge[1])";$cost=$dist[$key]+$edge[4];if(!$dist.ContainsKey($from)-or$cost-lt$dist[$from]){$dist[$from]=$cost;$queue.Enqueue($from,$cost)}}}
                        $s=Send @{cmd='select_unit';index=0}
                        $s=Send @{cmd='command_select';index=1}
                        $cell=@($s.reachable_cells|Where-Object{$dist.ContainsKey("$($_.x),$($_.y)")}|Sort-Object{$dist["$($_.x),$($_.y)"]})[0]
                        if(!$cell){
                            $pads131=@('9,11','19,11','3,24','26,24','14,31','7,46','22,46','14,61','3,68','26,68','9,81','19,81')
                            $cell=@($s.reachable_cells|Where-Object{"$($_.x),$($_.y)"-in$pads131}|Sort-Object{[Math]::Abs($_.x-3)+[Math]::Abs($_.y-65)})[0]
                        }
                        if(!$cell-and"$($actor.x),$($actor.y)"-in$pads131){
                            $s=Send @{cmd='battle_cancel'}
                        }else{
                            if(!$cell){throw 'No native legal route or known pad to mineral; inspect actual occupied graph'}
                            $s=Send @{cmd='move_select';x=$cell.x;y=$cell.y}
                            $s=Send @{cmd='await_state';max_frames=4000;expect_after=@{movement_active=$false}}
                        }
                        $s=Send @{cmd='command_select';index=5}
                        while($s.battle_state-eq5){$s=Send @{cmd='battle_confirm'}}
                        $s=Send @{cmd='battle_cancel'}
                    }
                    if(!(Test-Path "$run\mineral-collected.json")){throw 'Final mineral acquisition not verified'}
                }
    if($CoordinatedTimedTarget){
        $handled=@{};$active=-1;$phase='choose';$lastTurn=0;$spellTried=@{}
        $pads=@('11,17','11,19','3,34','4,34','19,34','20,34','11,49','11,51','3,66','4,66','19,66','20,66','11,81','11,82','12,82','11,83')
        $finalStage=$s.stage-in@(61,131,261)
        $mineralUserId=1
        if($s.stage-in@(61,261)){$mineralUserId=11}
        if($finalStage){$pads=@('9,11','19,11','3,24','26,24','14,31','7,46','22,46','14,61','3,68','26,68','9,81','19,81')}
        for($n=0;$n-lt4000;$n++){
            if(!$finalStage-and$s.stage-ne260-and$s.turn-gt15){throw 'Coordinated timed target budget exhausted'}
            if($s.campaign_defeated){throw 'Coordinated timed branch defeated'}
            if($s.reward_report-or$s.campaign_rewards){$s|ConvertTo-Json -Depth 100|Set-Content "$run\timed-victory.json" -Encoding utf8;$s=Send @{cmd='save_checkpoint';slot=4};break}
            if($s.modal-in@('growth','learning','experience')){if($s.computer_actions){$s=Send @{cmd='wait';ms=1000}}else{$s=Send @{cmd='growth_confirm'}};continue}
            if($s.response_required-and$s.dialogue-and$s.dialogue.text){$cmd='dialogue_advance';if($s.text_revealing){$cmd='dialogue_reveal'};$s=Send @{cmd=$cmd};continue}
            if($s.computer_actions-or$s.input_locked-or$s.movement_active-or$s.combat_feedback_active-or$s.scene-ne'battle'){$s=Send @{cmd='wait';ms=1000};continue}
            $boss=@($s.units|Where-Object{$_.id-eq20-and$_.hostile-and($_.status_flags-band0xA0)-eq0x80-and$_.hp-gt0})[0]
            if($s.stage-in@(260,261)-and!$boss){
                $boss=@($s.units|Where-Object{$_.hostile-and$_.present-and($_.status_flags-band0xA0)-eq0x80-and$_.hp-gt0}|Sort-Object hp)[0]
            }
            if(!$boss){$s=Send @{cmd='save_checkpoint';slot=5};throw 'No living objective target; inspect victory or scripted departure boundary'}
            if($boss.hp-le0){$s=Send @{cmd='wait';ms=1000};continue}
            if($s.turn-ne$lastTurn){$handled=@{};$active=-1;$phase='choose';$lastTurn=$s.turn;$spellTried=@{}}
            if($phase-eq'choose'){
                if($s.battle_state-ne0){$s=Send @{cmd='battle_cancel'};continue}
                $actor=@($s.units|Where-Object{$_.selectable-and($_.id-ne11-or$s.stage-in@(60,61,261))-and!$handled.ContainsKey("$($_.index)")}|Sort-Object{[Math]::Abs($_.x-$boss.x)+[Math]::Abs($_.y-$boss.y)})[0]
                if($finalStage-and237-in$boss.equipment){$actor=@($s.units|Where-Object{$_.selectable-and$_.id-eq$mineralUserId-and!$handled.ContainsKey("$($_.index)")})[0]}
                if(!$actor){
                    $s=Protect-WeakCompanion $s
                    if($s.computer_actions-or$s.input_locked-or$s.modal-ne'none'){continue}
                    $s=Send @{cmd='save_checkpoint';slot=5}
                    if(!$finalStage-and$s.stage-ne260-and$s.turn-ge15){throw 'No unhandled legal T15 actor remains; timed attempt retained'}
                    $s=Send @{cmd='end_turn'};continue
                }
                $active=$actor.index;$phase='act';$s=Send @{cmd='select_unit';index=$active};continue
            }
            $actor=$s.units[$active]
            if($s.modal-eq'skills'){
                $spell=@($s.skills|Where-Object{$_.effect-eq1-and$_.resource_failure-eq'none'}|Sort-Object cost -Descending)[0]
                if($finalStage-and237-in$boss.equipment){$spell=@($s.skills|Where-Object{$_.id-eq32-and$_.resource_failure-in@('none','world_unresolved')})[0]}
                if($phase-eq'spell-target'){
                    $center=@($s.skill_cells|Where-Object{$boss.index-in$_.targets-and$active-notin$_.targets}|Sort-Object{$_.targets.Count} -Descending)[0]
                    if($center){$phase='act';$s=Send @{cmd='skill_area_select';x=$center.x;y=$center.y};continue}
                    if($boss.index-in$s.skill_targets){$phase='act';$s=Send @{cmd='target_select';index=$boss.index};continue}
                    $s=Send @{cmd='skill_cancel'}
                    if($s.modal-eq'skills'){$s=Send @{cmd='skill_cancel'}}
                    if($finalStage-and237-in$boss.equipment-and@($s.commands|Where-Object{$_.id-eq1-and$_.enabled}).Count){
                        $graph=Send @{cmd='observe_movement_graph';index=$active;occupied=$true}
                        $rev=@{}
                        foreach($e in $graph.movement_graph){$k="$($e[2]),$($e[3])";if(!$rev.ContainsKey($k)){$rev[$k]=[Collections.Generic.List[object]]::new()};$rev[$k].Add($e)}
                        $distance=@{};$queue=[Collections.Generic.Queue[string]]::new()
                        foreach($e in $graph.movement_graph){if([Math]::Abs($e[2]-$boss.x)+[Math]::Abs($e[3]-$boss.y)-le2){$k="$($e[2]),$($e[3])";if(!$distance.ContainsKey($k)){$distance[$k]=0;$queue.Enqueue($k)}}}
                        while($queue.Count){$k=$queue.Dequeue();foreach($e in $rev[$k]){if(!$e){continue};$f="$($e[0]),$($e[1])";if(!$distance.ContainsKey($f)){$distance[$f]=$distance[$k]+1;$queue.Enqueue($f)}}}
                        $s=Send @{cmd='command_select';index=1}
                        $cell=@($s.reachable_cells|Where-Object{$distance.ContainsKey("$($_.x),$($_.y)")}|Sort-Object{$distance["$($_.x),$($_.y)"]})[0]
                        if(!$cell-and"$($actor.x),$($actor.y)"-notin$pads){$cell=@($s.reachable_cells|Where-Object{"$($_.x),$($_.y)"-in$pads})[0]}
                        if($cell){
                            $s=Send @{cmd='move_select';x=$cell.x;y=$cell.y}
                            $s=Send @{cmd='await_state';max_frames=4000;expect_after=@{movement_active=$false}}
                            $spellTried.Remove("$active")
                        }else{$s=Send @{cmd='battle_cancel'}}
                    }
                    $phase='act';continue
                }
                if(!$spell){$s=Send @{cmd='skill_cancel'};$phase='act';continue}
                $phase='spell-target';$s=Send @{cmd='skill_select';skill_id=$spell.id};continue
            }
            if($phase-eq'finish'){
                if($s.battle_state-eq5){$s=Send @{cmd='battle_confirm'};continue}
                $handled["$active"]=$true;$phase='choose';if($s.battle_state-ne0){$s=Send @{cmd='battle_cancel'}};continue
            }
            if($s.battle_state-eq1){
                if(($finalStage-or$s.stage-eq260)-and237-notin$boss.equipment-and@($s.commands|Where-Object{$_.id-eq1-and$_.enabled}).Count-and!$spellTried.ContainsKey("route-$active")){
                    $spellTried["route-$active"]=$true
                    $graph=Send @{cmd='observe_movement_graph';index=$active;occupied=$true}
                    $rev=@{};$distance=@{};$queue=[Collections.Generic.Queue[string]]::new()
                    foreach($e in $graph.movement_graph){$k="$($e[2]),$($e[3])";if(!$rev.ContainsKey($k)){$rev[$k]=[Collections.Generic.List[object]]::new()};$rev[$k].Add($e);if([Math]::Abs($e[2]-$boss.x)+[Math]::Abs($e[3]-$boss.y)-le2-and!$distance.ContainsKey($k)){$distance[$k]=0;$queue.Enqueue($k)}}
                    while($queue.Count){$k=$queue.Dequeue();foreach($e in $rev[$k]){if(!$e){continue};$f="$($e[0]),$($e[1])";if(!$distance.ContainsKey($f)){$distance[$f]=$distance[$k]+1;$queue.Enqueue($f)}}}
                    $s=Send @{cmd='command_select';index=1}
                    $cell=@($s.reachable_cells|Where-Object{$distance.ContainsKey("$($_.x),$($_.y)")}|Sort-Object{$distance["$($_.x),$($_.y)"]})[0]
                    if(!$cell-and"$($actor.x),$($actor.y)"-notin$pads){$cell=@($s.reachable_cells|Where-Object{"$($_.x),$($_.y)"-in$pads})[0]}
                    if($cell){
                        $s=Send @{cmd='move_select';x=$cell.x;y=$cell.y};$s=Send @{cmd='await_state';max_frames=4000;expect_after=@{movement_active=$false}}
                        if(@($s.commands|Where-Object{$_.id-eq0-and$_.enabled}).Count){$s=Send @{cmd='command_select';index=0}}
                        else{$phase='finish';$s=Send @{cmd='command_select';index=5}}
                    }
                    else{$s=Send @{cmd='battle_cancel'};$phase='finish';$s=Send @{cmd='command_select';index=5}}
                    continue
                }
                if([Math]::Abs($actor.y-$boss.y)-gt8-and@($s.commands|Where-Object{$_.id-eq1-and$_.enabled}).Count){
                    $s=Send @{cmd='command_select';index=1}
                    $cell=@($s.reachable_cells|Where-Object{"$($_.x),$($_.y)"-in$pads}|Sort-Object{[Math]::Abs($_.x-$boss.x)+[Math]::Abs($_.y-$boss.y)})[0]
                    if($finalStage-and"$($actor.x),$($actor.y)"-in$pads){$cell=@($s.reachable_cells|Where-Object{"$($_.x),$($_.y)"-notin$pads}|Sort-Object{[Math]::Abs($_.x-$boss.x)+[Math]::Abs($_.y-$boss.y)})[0]}
                    if(!$cell){$cell=@($s.reachable_cells|Sort-Object{[Math]::Abs($_.x-$boss.x)+[Math]::Abs($_.y-$boss.y)})[0]}
                    if($cell){$s=Send @{cmd='move_select';x=$cell.x;y=$cell.y};$s=Send @{cmd='await_state';max_frames=4000;expect_after=@{movement_active=$false}}}else{$s=Send @{cmd='battle_cancel'}}
                    $phase='finish';$s=Send @{cmd='command_select';index=5};continue
                }
                if(@($s.commands|Where-Object{$_.id-eq0-and$_.enabled}).Count){$s=Send @{cmd='command_select';index=0};continue}
                $phase='finish';$s=Send @{cmd='command_select';index=5};continue
            }
            if($s.battle_state-eq3){
                if($finalStage-and237-in$boss.equipment-and!$spellTried.ContainsKey("$active")-and@($s.attacks|Where-Object{$_.index-eq2-and$_.enabled}).Count){$spellTried["$active"]=$true;$s=Send @{cmd='attack_select';index=2};continue}
                if(@($s.attacks|Where-Object{$_.index-eq0-and$_.enabled}).Count){$s=Send @{cmd='attack_select';index=0};continue}
                if(!$spellTried.ContainsKey("$active")-and@($s.attacks|Where-Object{$_.index-eq2-and$_.enabled}).Count){$spellTried["$active"]=$true;$s=Send @{cmd='attack_select';index=2};continue}
                $s=Send @{cmd='battle_cancel'};$phase='finish';$s=Send @{cmd='command_select';index=5};continue
            }
            if($s.battle_state-eq4){
                if($boss.index-in$s.attack_targets){$s=Send @{cmd='target_select';index=$boss.index};continue}
                $s=Send @{cmd='battle_cancel'}
                if(@($s.commands|Where-Object{$_.id-eq1-and$_.enabled}).Count){
                    $s=Send @{cmd='command_select';index=1}
                    $near=@($s.reachable_cells|Where-Object{"$($_.x),$($_.y)"-notin$pads}|Sort-Object{[Math]::Abs($_.x-$boss.x)+[Math]::Abs($_.y-$boss.y)})[0]
                    $pad=@($s.reachable_cells|Where-Object{"$($_.x),$($_.y)"-in$pads}|Sort-Object{[Math]::Abs($_.x-$boss.x)+[Math]::Abs($_.y-$boss.y)})[0]
                    $cell=$near
                    if([Math]::Abs($actor.y-$boss.y)-gt16-and$pad){$cell=$pad}
                    if($cell){
                        $s=Send @{cmd='move_select';x=$cell.x;y=$cell.y}
                        $s=Send @{cmd='await_state';max_frames=4000;expect_after=@{movement_active=$false}}
                        if($finalStage){$spellTried.Remove("$active")}
                        if($finalStage-and237-in$boss.equipment){$s=Send @{cmd='command_select';index=0}}
                        elseif([Math]::Abs($cell.x-$boss.x)+[Math]::Abs($cell.y-$boss.y)-gt2){$phase='finish';$s=Send @{cmd='command_select';index=5}}
                        continue
                    }
                    $s=Send @{cmd='battle_cancel'}
                }
                if(!$spellTried.ContainsKey("$active")){
                    $s=Send @{cmd='command_select';index=0}
                    if(@($s.attacks|Where-Object{$_.index-eq2-and$_.enabled}).Count){$spellTried["$active"]=$true;$s=Send @{cmd='attack_select';index=2};continue}
                    $s=Send @{cmd='battle_cancel'}
                }
                $phase='finish';$s=Send @{cmd='command_select';index=5};continue
            }
            throw "Coordinated target unexpected native input $($s.battle_state)/$($s.modal)"
        }
        if(!(Test-Path "$run\timed-victory.json")){throw 'Coordinated timed victory not verified'}
    }
    if($FinishTimedTarget){
        for($n=0;$n-lt600;$n++){
            if($s.turn-gt15){throw 'Timed target budget exhausted; no late branch silently accepted'}
            if($s.campaign_defeated){throw 'Timed objective branch defeated'}
            if($s.reward_report-or$s.campaign_rewards){$s|ConvertTo-Json -Depth 100|Set-Content "$run\timed-victory.json" -Encoding utf8;$s=Send @{cmd='save_checkpoint';slot=4};break}
            if($s.modal-in@('growth','learning','experience')){
                if($s.computer_actions){$s=Send @{cmd='wait';ms=1000};continue}
                $s=Send @{cmd='growth_confirm'};continue
            }
            if($s.response_required-and$s.dialogue-and$s.dialogue.text){$cmd='dialogue_advance';if($s.text_revealing){$cmd='dialogue_reveal'};$s=Send @{cmd=$cmd};continue}
            if($s.scene-ne'battle'-or$s.computer_actions-or$s.input_locked-or$s.combat_feedback_active-or$s.movement_active){$s=Send @{cmd='wait';ms=1000};continue}
            $boss=@($s.units|Where-Object{$_.id-eq20-and$_.hostile})[0]
            $hero=@($s.units|Where-Object{$_.id-eq1})[0]
            if($s.modal-eq'skills'){
                $spellId=30
                if(238-in$boss.equipment-or237-in$boss.equipment){$spellId=32}
                $spell=@($s.skills|Where-Object{$_.id-eq$spellId-and$_.resource_failure-eq'none'})[0]
                if(!$spell){throw 'Native skill menu has no payable lightning beam; inspect original candidates'}
                $s=Send @{cmd='skill_select';skill_id=$spell.id}
                $center=@($s.skill_cells|Where-Object{$boss.index-in$_.targets})[0]
                if($center){$s=Send @{cmd='skill_area_select';x=$center.x;y=$center.y};continue}
                if($boss.index-in$s.skill_targets){$s=Send @{cmd='target_select';index=$boss.index};continue}
                $s=Send @{cmd='skill_cancel'}
                if($s.modal-eq'skills'){$s=Send @{cmd='skill_cancel'}}
                if($s.battle_state-eq3){$s=Send @{cmd='battle_cancel'}}
                if($s.battle_state-eq0){$s=Send @{cmd='select_unit';index=$hero.index}}
                $s=Send @{cmd='command_select';index=1}
                $pads=@('11,17','11,19','3,34','4,34','19,34','20,34','11,49','11,51','3,66','4,66','19,66','20,66','11,81','11,82','12,82','11,83')
                $cell=@($s.reachable_cells|Where-Object{"$($_.x),$($_.y)"-in$pads}|Sort-Object{[Math]::Abs($_.x-$boss.x)+[Math]::Abs($_.y-$boss.y)})[0]
                if(!$cell){
                    $cell=@($s.reachable_cells|Sort-Object{[Math]::Abs($_.x-$boss.x)+[Math]::Abs($_.y-$boss.y)})[0]
                }
                if(!$cell){
                    $s=Send @{cmd='battle_cancel'}
                    $s=Send @{cmd='command_select';index=0}
                    $s=Send @{cmd='attack_select';index=2}
                    $s=Send @{cmd='skill_select';skill_id=55}
                    if($hero.index-notin$s.skill_targets){throw 'No native movement routes and original float self-target unavailable'}
                    $s=Send @{cmd='target_select';index=$hero.index};continue
                }
                $s=Send @{cmd='move_select';x=$cell.x;y=$cell.y}
                $s=Send @{cmd='await_state';max_frames=4000;expect_after=@{movement_active=$false}}
                $s=Send @{cmd='command_select';index=5}
                while($s.battle_state-eq5){$s=Send @{cmd='battle_confirm'}}
                $s=Send @{cmd='battle_cancel'}
                $s=Protect-WeakCompanion $s
                $s=Send @{cmd='save_checkpoint';slot=5}
                $s=Send @{cmd='end_turn'};continue
            }
            if($boss.hp-le0){$s=Send @{cmd='wait';ms=1000};continue}
            if($s.battle_state-eq0){$s=Send @{cmd='select_unit';index=$hero.index};continue}
            if($s.battle_state-eq1){
                if("$($hero.x),$($hero.y)"-in@('11,49','11,51')-and@($s.commands|Where-Object{$_.id-eq1-and$_.enabled}).Count){
                    $s=Send @{cmd='command_select';index=1}
                    $cell=@($s.reachable_cells|Where-Object{"$($_.x),$($_.y)"-notin@('11,49','11,51')}|Sort-Object{[Math]::Abs($_.x-$boss.x)+[Math]::Abs($_.y-$boss.y)})[0]
                    if(!$cell){
                        $s=Send @{cmd='battle_cancel'}
                        $s=Send @{cmd='command_select';index=0}
                        $s=Send @{cmd='attack_select';index=0}
                        $blocker=@($s.units|Where-Object{$_.index-in$s.attack_targets-and$_.hostile-and$_.hp-gt0-and$_.id-ne20}|Sort-Object hp)[0]
                        if(!$blocker){throw 'Contact pad encircled; no payable physical clearance target'}
                        $s=Send @{cmd='target_select';index=$blocker.index};continue
                    }
                    $s=Send @{cmd='move_select';x=$cell.x;y=$cell.y};continue
                }
                if(@($s.commands|Where-Object{$_.id-eq0-and$_.enabled}).Count){$s=Send @{cmd='command_select';index=0};continue}
                if(@($s.commands|Where-Object{$_.id-eq5-and$_.enabled}).Count){
                    $s=Send @{cmd='command_select';index=5}
                    while($s.battle_state-eq5){$s=Send @{cmd='battle_confirm'}}
                }
                $s=Send @{cmd='battle_cancel'}
                if($s.battle_state-ne0){throw 'Manual target action did not return native idle'}
                $s=Protect-WeakCompanion $s
                if($s.battle_state-eq1){$s=Send @{cmd='battle_cancel'}}
                $s=Send @{cmd='save_checkpoint';slot=5}
                $s=Send @{cmd='end_turn'};continue
            }
            if($s.battle_state-eq3){
                $attack=@($s.attacks|Where-Object{$_.enabled-and$_.index-eq0})[0]
                if(!$attack){$attack=@($s.attacks|Where-Object{$_.enabled-and$_.index-eq2})[0]}
                if(!$attack){
                    $s=Send @{cmd='battle_cancel'}
                    $s=Send @{cmd='command_select';index=5}
                    while($s.battle_state-eq5){$s=Send @{cmd='battle_confirm'}}
                    $s=Send @{cmd='battle_cancel'}
                    $s=Protect-WeakCompanion $s
                    $s=Send @{cmd='save_checkpoint';slot=5}
                    $s=Send @{cmd='end_turn'};continue
                }
                $s=Send @{cmd='attack_select';index=$attack.index};continue
            }
            if($s.battle_state-eq4){
                if($boss.index-notin$s.attack_targets){
                    $s=Send @{cmd='battle_cancel'}
                    if($s.battle_state-eq3){$s=Send @{cmd='battle_cancel'}}
                    if($s.battle_state-eq0){$s=Send @{cmd='select_unit';index=$hero.index}}
                    if(!@($s.commands|Where-Object{$_.id-eq1-and$_.enabled}).Count){
                        $s=Send @{cmd='command_select';index=5}
                        while($s.battle_state-eq5){$s=Send @{cmd='battle_confirm'}}
                        $s=Send @{cmd='battle_cancel'}
                        $s=Protect-WeakCompanion $s
                        $s=Send @{cmd='save_checkpoint';slot=5}
                        $s=Send @{cmd='end_turn'};continue
                    }
                    $s=Send @{cmd='command_select';index=1}
                    $pads=@('11,17','11,19','3,34','4,34','19,34','20,34','11,49','11,51','3,66','4,66','19,66','20,66','11,81','11,82','12,82','11,83')
                    $cell=$s.reachable_cells|Where-Object{"$($_.x),$($_.y)"-notin$pads}|Sort-Object{[Math]::Abs($_.x-$boss.x)+[Math]::Abs($_.y-$boss.y)}|Select-Object -First 1
                    if(!$cell){
                        $s=Send @{cmd='battle_cancel'}
                        $s=Send @{cmd='command_select';index=0}
                        $s=Send @{cmd='attack_select';index=0}
                        $blocker=@($s.units|Where-Object{$_.index-in$s.attack_targets-and$_.hostile-and$_.hp-gt0}|Sort-Object hp)[0]
                        if(!$blocker){throw 'Native route blocked and no legal adjacent hostile to clear'}
                        $s=Send @{cmd='target_select';index=$blocker.index};continue
                    }
                    $s=Send @{cmd='move_select';x=$cell.x;y=$cell.y};continue
                }
                $s=Send @{cmd='target_select';index=$boss.index};continue
            }
            throw "Unexpected timed objective input state $($s.battle_state)"
        }
        if(!(Test-Path "$run\timed-victory.json")){throw 'Timed objective victory not verified'}
    }
    if($ValidateDeparture){
        for($n=0;$n-lt2000;$n++){
            if($s.campaign_defeated){throw 'Departure validation defeated; do not claim ending'}
            if($s.ending){
                $s|ConvertTo-Json -Depth 100|Set-Content "$run\ending-$($s.ending.page).json" -Encoding utf8
                if($s.ending.done){$s|ConvertTo-Json -Depth 100|Set-Content "$run\ending-complete.json" -Encoding utf8;$safeToClose=$true;break}
                $beforePage=$s.ending.page
                $s=Send @{cmd='ending_advance'}
                if($terminalReturned){break}
                if(!$s.ending.done-and$s.ending.page-eq$beforePage){$s=Send @{cmd='wait';ms=1000}}
                if($terminalReturned){break}
                continue
            }
            if($s.choosing){throw 'Departure choice requires review'}
            if($s.modal-in@('growth','learning','experience')){$s=Send @{cmd='growth_confirm'};continue}
            if($s.response_required-and$s.dialogue-and$s.dialogue.text){
                $cmd='dialogue_advance';if($s.text_revealing){$cmd='dialogue_reveal'}
                $s=Send @{cmd=$cmd};continue
            }
            if($s.reward_report-or$s.campaign_rewards){
                $s|ConvertTo-Json -Depth 100|Set-Content "$run\departure-before-settlement.json" -Encoding utf8
                $s=Send @{cmd='save_checkpoint';slot=4}
                $s=Send @{cmd='rewards_confirm'};continue
            }
            if($s.scene-eq'battle'-and!$s.battle_intro-and!$s.computer_actions-and!$s.input_locked-and!$s.movement_active-and!$s.combat_feedback_active-and$s.modal-eq'none'){
                if($s.turn-gt16){throw 'Departure failed to finish by T16; diagnose instead of ending another turn'}
                $s=Send @{cmd='save_checkpoint';slot=5}
                $s=Protect-WeakCompanion $s
                if($s.battle_state-eq1-and$null-eq$s.battle_selected){$s=Send @{cmd='battle_cancel'}}
                $s=Send @{cmd='end_turn'};continue
            }
            $s=Send @{cmd='wait';ms=1000}
        }
        if(!(Test-Path "$run\ending-complete.json")){throw 'Departure did not complete original ending'}
    }
    if($SettleAutomaticRound){
        $automaticRound=0
        $automaticDeadline=[DateTime]::UtcNow.AddSeconds($AutomaticTimeoutSeconds)
        $automaticHeartbeat=[DateTime]::UtcNow
        for($n=0;$n-lt(2000*$AutomaticRounds);$n++){
            $s|ConvertTo-Json -Depth 100|Set-Content "$run\automatic-latest.json" -Encoding utf8
            if([DateTime]::UtcNow-ge$automaticDeadline){
                $detail=@{status='automatic_timeout';uncommitted=$true;stage=$s.stage;turn=$s.turn;modal=$s.modal;computer_actions=$s.computer_actions;ai_skill_pending=$s.ai_skill_pending;response_required=$s.response_required;last_request=$sequence}|ConvertTo-Json -Depth 20
                $detail|Set-Content "$run\automatic-timeout.json" -Encoding utf8
                throw "Automatic battle bounded timeout after $AutomaticTimeoutSeconds seconds; evidence preserved in $run"
            }
            if([DateTime]::UtcNow-ge$automaticHeartbeat){
                Write-Host "AUTOMATIC_HEARTBEAT stage=$($s.stage) turn=$($s.turn) modal=$($s.modal) computer=$($s.computer_actions) pending=$($s.ai_skill_pending) request=$sequence"
                $automaticHeartbeat=[DateTime]::UtcNow.AddSeconds($RecoveryHeartbeatSeconds)
            }
            if($s.stage-ne$battleStage){throw 'Automatic battle crossed stage boundary; stop before any further action'}
            if($s.campaign_defeated){
                $s|ConvertTo-Json -Depth 100|Set-Content "$run\automatic-defeat.json" -Encoding utf8
                $s=Send @{cmd='quit'}
                break
            }
            if($s.scene-eq'title'){throw 'Automatic battle reached title without captured defeat; do not infer casualties'}
            if($s.choosing){
                if($VictoryChoice-lt0){throw 'Original victory choice requires explicit review'}
                $before=$s
                $q=New-CampaignBranchRequest $s $VictoryChoice $VictoryChoiceText
                $before|ConvertTo-Json -Depth 100|Set-Content "$run\branch-before.json" -Encoding utf8
                $s=Send $q
                Assert-CampaignBranchReceipt $before $s
                $s|ConvertTo-Json -Depth 100|Set-Content "$run\branch-receipt.json" -Encoding utf8
                continue
            }
            if($s.modal-in@('growth','learning','experience')){$s=Send @{cmd='growth_confirm'};continue}
            if($s.campaign_dialogue -and $s.scene -eq 'prologue' -and $s.response_required){
                $cmd='dialogue_advance';if($s.text_revealing){$cmd='dialogue_reveal'}
                $s=Send @{cmd=$cmd};continue
            }
            if($s.reward_report-or$s.campaign_rewards){
                $s=Send @{cmd='save_checkpoint';slot=4}
                if($CommitAutomaticVictory){
                    $s=Send @{cmd='rewards_confirm'}
                    $s=Send @{cmd='save_checkpoint';slot=5}
                }
                break
            }
            if($s.scene-eq'battle'-and!$s.battle_intro-and!$s.interbattle-and!$s.computer_actions-and!$s.input_locked-and!$s.combat_feedback_active-and!$s.movement_active-and$s.modal-eq'none'){
                $s=Send @{cmd='save_checkpoint';slot=5}
                $s=Audit-Roster $s
                $s=Send @{cmd='save_checkpoint';slot=5}
                $automaticRound++
                $s|ConvertTo-Json -Depth 100|Set-Content "$run\round-$automaticRound.json" -Encoding utf8
                if($automaticRound-lt$AutomaticRounds){
                    $s=Protect-WeakCompanion $s
                    $s=Approach-OriginalTarget $s
                    $s=Send @{cmd='open_system_menu'}
                    if($s.modal-eq'none'){$s=Send @{cmd='open_system_menu'}}
                    $s=Send @{cmd='menu_select';index=3}
                    $s=Send @{cmd='key';key='Return'}
                    if(!$s.computer_actions){throw "Automatic Return did not enter computer actions; evidence preserved in $run"}
                    $s|ConvertTo-Json -Depth 100|Set-Content "$run\automatic-after-return.json" -Encoding utf8
                    continue
                }
                break
            }
            $s=Send @{cmd='wait';ms=10000}
        }
    }
    if($PostActions){foreach($q in (Get-Content $PostActions -Raw|ConvertFrom-Json -AsHashtable)){$s=Send $q}}
    if($ApproachFlag){
        for($flagStep=0;$flagStep-lt20;$flagStep++){
            if($s.campaign_rewards-or$s.reward_report){break}
            if($s.modal-in@('growth','learning','experience')){$s=Send @{cmd='growth_confirm'};continue}
            if($s.computer_actions){$s=Send @{cmd='wait';ms=10000};continue}
            if($s.scene-ne'battle'){break}
            $muer=$s.units[1]
            if($muer.x-eq5-and$muer.y-eq60){break}
            if($muer.action_state-ne0){$s=Send @{cmd='end_turn'};continue}
            if($s.battle_state-ne0){
                if($s.battle_state -eq 1 -and $null -eq $s.battle_selected){$s=Send @{cmd='battle_cancel'};continue}
                $s=Send @{cmd='wait';ms=5000};continue
            }
            $s=Send @{cmd='select_unit';index=1}
            $s=Send @{cmd='command_select';index=1}
            $cells=@($s.reachable_cells)
            if(!$cells){$s=Send @{cmd='battle_cancel'}; $s=Send @{cmd='end_turn'};continue}
            $cell=$cells|Sort-Object{[math]::Abs($_.x-5)+[math]::Abs($_.y-60)}|Select-Object -First 1
            $s=Send @{cmd='move_select';x=$cell.x;y=$cell.y}
            $s=Send @{cmd='await_state';max_frames=4000;expect_after=@{movement_active=$false}}
            if($s.scene -eq 'battle' -and $s.modal -eq 'none' -and !$s.computer_actions -and !$s.input_locked){$s=Send @{cmd='save_checkpoint';slot=5}}
            elseif($s.scene -eq 'prologue'){break}
        }
    }
    if($FinishVictory){
        for($n=0;$n-lt200;$n++){
            if($s.stage-ne$ExpectedStage){break}
            if($s.choosing){throw 'Victory choice requires explicit review'}
            if($s.modal-in@('growth','learning','experience')){$s=Send @{cmd='growth_confirm'};continue}
            if($s.campaign_dialogue -and $s.scene -eq 'prologue' -and $s.response_required){
                $cmd='dialogue_advance';if($s.text_revealing){$cmd='dialogue_reveal'}
                $s=Send @{cmd=$cmd};continue
            }
            if($s.campaign_dialogue -and $s.scene -eq 'prologue'){$s=Send @{cmd='wait';ms=1000};continue}
            if($s.reward_report-or$s.campaign_rewards){
                $s|ConvertTo-Json -Depth 100|Set-Content "$run\victory-before-reward.json" -Encoding utf8
                $s=Send @{cmd='save_checkpoint';slot=4}
                $s=Send @{cmd='rewards_confirm'}
                $s=Send @{cmd='save_checkpoint';slot=5}
                break
            }
            if($s.scene-eq'battle'-and!$s.computer_actions-and$n-ge10){
                $s=Send @{cmd='save_checkpoint';slot=5}
                break
            }
            $s=Send @{cmd='wait';ms=10000}
        }
        $s|ConvertTo-Json -Depth 100|Set-Content "$run\post-victory.json" -Encoding utf8
    }
    if($ApproachEnemy-ge0){
        foreach($actor in @(0,2,4,3,5)){
            if($s.battle_state-ne0){break}
            $s=Send @{cmd='select_unit';index=$actor}
            if(!@($s.commands|Where-Object{$_.id-eq1-and$_.enabled}).Count){$s=Send @{cmd='battle_cancel'};continue}
            $s=Send @{cmd='command_select';index=1}
            $enemy=$s.units[$ApproachEnemy]
            $cell=$s.reachable_cells|Sort-Object{[Math]::Max([Math]::Abs(2*($_.x-$enemy.x)+($_.y-band1)-($enemy.y-band1)),[Math]::Abs($_.y-$enemy.y))}|Select-Object -First 1
            if($cell){$s=Send @{cmd='move_select';x=$cell.x;y=$cell.y};$s=Send @{cmd='await_state';max_frames=4000;expect_after=@{movement_active=$false}}}
            $s=Send @{cmd='command_select';index=5}
            for($c=0;$c-lt3-and$s.battle_state-eq5;$c++){$s=Send @{cmd='battle_confirm'}}
            $s=Send @{cmd='await_state';max_frames=4000;expect_after=@{combat_feedback_active=$false;movement_active=$false}}
        }
        $s=Send @{cmd='save_checkpoint';slot=5}
    }
    if($AdvanceNarrative){
        for($n=0;$n-lt200;$n++){
            if($s.reward_report -or $s.campaign_rewards){$s=Send @{cmd='save_checkpoint';slot=4};break}
            if($s.choosing){throw 'Original choice requires explicit AI decision; not choosing default'}
            if($s.briefing){$s=Send @{cmd='briefing_advance'};continue}
            if($s.showing_objectives -and $s.response_required -and $s.interaction.mode -eq 'input'){$s=Send @{cmd='objectives_confirm'};continue}
            if($s.interbattle){if($PromotionHistory){$s=Audit-Roster $s};$s=Send @{cmd='save_checkpoint';slot=5};break}
            if($s.response_required -and $s.dialogue -and $s.dialogue.text){
                $cmd='dialogue_advance';if($s.text_revealing){$cmd='dialogue_reveal'}
                $s=Send @{cmd=$cmd};continue
            }
            if($s.deployment_requested){$s=Send @{cmd='deployment_auto'};continue}
            if($s.scene-eq'battle'-and!$s.battle_intro-and!$s.computer_actions-and!$s.input_locked){
                $s=Send @{cmd='save_checkpoint';slot=5};break
            }
            $s=Send @{cmd='await_state';max_frames=4000;expect_after=@{response_required=$true}}
        }
    }
    if(!$safeToClose){throw 'Action batch ended without a safe checkpoint; preserve same process for continuation'}
}catch{
    $_|Out-String|Set-Content "$run\transport-error.txt"
    if(Test-Path "$run\stall.json"){$script:recoveryFailed=$true;if(!$readPending){$null=Send @{cmd='quit'}};throw}
    $branchWaiting=(Get-CampaignBoundary $s)-eq'branch'
    $resumeName='resume.json';if($branchWaiting){$resumeName='branch-resume.json'}
    Write-Host "RECOVERY=$run\$resumeName PID=$($game.Id); process retained; no action replay"
    @{status='review_required';boundary=(Get-CampaignBoundary $s);pid=$game.Id;resume=$resumeName;state=$s}|ConvertTo-Json -Depth 100|Set-Content "$run\recovery-status.json" -Encoding utf8
    $recoveryDeadline=[DateTime]::UtcNow.AddSeconds($RecoveryTimeoutSeconds)
    $nextHeartbeat=[DateTime]::UtcNow
    while(!$game.HasExited-and!$safeToClose){
        if([DateTime]::UtcNow-ge$recoveryDeadline){
            Write-Host "RECOVERY_TIMEOUT: uncommitted state retained in evidence; returning to last checkpoint"
            @{status='timeout';uncommitted=$true;state=$s;last_request=$sequence;pending_response=[bool]$readPending}|ConvertTo-Json -Depth 100|Set-Content "$run\recovery-timeout.json" -Encoding utf8
            $script:recoveryFailed=$true
            if(!$readPending){$null=Send @{cmd='quit'}}
            break
        }
        if([DateTime]::UtcNow-ge$nextHeartbeat){
            Write-Host "WAITING_FOR_REVIEW stage=$($s.stage) turn=$($s.turn) modal=$($s.modal) choosing=$($s.choosing) PID=$($game.Id) deadline=$($recoveryDeadline.ToString('o'))"
            $nextHeartbeat=[DateTime]::UtcNow.AddSeconds($RecoveryHeartbeatSeconds)
        }
        $branchWaiting=(Get-CampaignBoundary $s)-eq'branch'
        $resumeName='resume.json';if($branchWaiting){$resumeName='branch-resume.json'}
        $resume=Join-Path $run $resumeName
        if(Test-Path $resume){
            $batch=Get-Content $resume -Raw|ConvertFrom-Json
            if ($batch -isnot [System.Array]) { $batch = @($batch) }
            $archive = Join-Path $run "$($resumeName.Replace('.json',''))-$sequence.json"
            if (Test-Path $archive) { $archive = Join-Path $run "$($resumeName.Replace('.json',''))-$sequence-$([guid]::NewGuid().ToString('N')).json" }
            Move-Item $resume $archive
            try{
                Assert-CampaignResumeRoute $s $batch $branchWaiting
                if($branchWaiting){
                    $before=$s
                    $q=New-CampaignBranchRequest $s $batch[0].index $batch[0].expected_text
                    $s=Send $q
                    Assert-CampaignBranchReceipt $before $s
                    $s|ConvertTo-Json -Depth 100|Set-Content "$run\branch-receipt.json" -Encoding utf8
                    for($n=0;$n-lt200;$n++){
                        if($s.choosing){break}
                        if($s.briefing){$s=Send @{cmd='briefing_advance'};continue}
                        if($s.deployment_requested){$s=Send @{cmd='deployment_auto'};continue}
                        if($s.response_required -and $s.dialogue -and $s.dialogue.text){
                            $cmd='dialogue_advance';if($s.text_revealing){$cmd='dialogue_reveal'}
                            $s=Send @{cmd=$cmd};continue
                        }
                        if($s.scene -eq 'battle' -or $s.reward_report -or $s.campaign_rewards){break}
                        $s=Send @{cmd='await_state';max_frames=4000;expect_after=@{response_required=$true}}
                    }
                }else{foreach($q in $batch){$s=Send $q}}
            }catch{$_|Out-String|Add-Content "$run\transport-error.txt"}
        }else{Start-Sleep -Milliseconds 250}
    }
}finally{
    if(!$game.HasExited-and$safeToClose){$null=Send @{cmd='quit'};$game.WaitForExit(10000)|Out-Null}
    if($errors.IsCompleted){$errors.Result|Set-Content "$run\stderr.log"}
    Write-Host "EVIDENCE=$run"
}
if($recoveryFailed){throw "Recovery timed out; uncommitted evidence preserved in $run; resume from last committed checkpoint"}






