param([Parameter(Mandatory=$true)][string]$Save, [string]$Executable="$PSScriptRoot\..\out\verify-run002-safety\S2NE.exe", [int]$MoveActor=-1, [int]$MoveX, [int]$MoveY, [switch]$TerrainOnly, [switch]$VerifyOnly, [int]$RecoverMuItem=0)
$ErrorActionPreference='Stop'
$root=(Resolve-Path "$PSScriptRoot\..\..").Path
$run=Join-Path $root ('S2NE\out\campaign002-rescue-probe-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $run|Out-Null
$i=[Diagnostics.ProcessStartInfo]::new()
$i.FileName=(Resolve-Path $Executable).Path
$i.Arguments="--stdio `"$root`" --save-root `"$run\session`" --load `"$((Resolve-Path $Save).Path)`" --headless-speed"
$i.UseShellExecute=$false;$i.RedirectStandardInput=$true;$i.RedirectStandardOutput=$true;$i.RedirectStandardError=$true
$i.Environment['SDL_VIDEODRIVER']='dummy';$i.Environment['SDL_AUDIODRIVER']='dummy'
$p=[Diagnostics.Process]::Start($i);$errors=$p.StandardError.ReadToEndAsync();$sequence=0
function Send($q) {
    $script:sequence++;$q.id=$script:sequence
    $p.StandardInput.WriteLine(($q|ConvertTo-Json -Compress));$p.StandardInput.Flush()
    $t=$p.StandardOutput.ReadLineAsync();if(!$t.Wait(180000)){throw 'Timeout; no replay'}
    $a=$t.Result|ConvertFrom-Json
    @{request=$q;response=$a}|ConvertTo-Json -Depth 100 -Compress|Add-Content "$run\interaction.jsonl" -Encoding utf8
    if(!$a.ok){throw $a.error};return $a.state
}
try {
    $s=Send @{cmd='observe'}
    if($VerifyOnly){$s|ConvertTo-Json -Depth 100|Set-Content "$run\verified-state.json" -Encoding utf8;return}
    if($RecoverMuItem-gt0){
        $before=$s.units[1];$count=$s.inventory[$RecoverMuItem-1]
        $s=Send @{cmd='select_unit';index=1}
        $s=Send @{cmd='command_select';index=2}
        $s=Send @{cmd='item_select';item_id=$RecoverMuItem}
        $s=Send @{cmd='item_confirm'}
        $s=Send @{cmd='item_confirm'}
        if($s.modal-eq'item_target'){$s=Send @{cmd='item_target_select';index=1}}
        $s=Send @{cmd='await_state';max_frames=4000;expect_after=@{response_required=$true}}
        for($n=0;$n-lt20-and$s.units[1].mp-eq$before.mp;$n++){$s=Send @{cmd='wait';ms=1000}}
        if($s.modal-eq'items'){$s=Send @{cmd='item_cancel'}}
        $s=Send @{cmd='observe'}
        if($s.units[1].mp-le$before.mp-or$s.inventory[$RecoverMuItem-1]-ne$count-1){throw 'Original Mu recovery payment/effect not verified'}
        Write-Host "Mu original recovery MP $($before.mp)->$($s.units[1].mp); AP $($before.ap)->$($s.units[1].ap); quantity $count->$($s.inventory[$RecoverMuItem-1])"
        $s=Send @{cmd='save_checkpoint';slot=5}
        return
    }
    if($MoveActor-ge0){
        $s=Send @{cmd='select_unit';index=$MoveActor}
        $s=Send @{cmd='command_select';index=1}
        if(!($s.reachable_cells|Where-Object{$_.x-eq$MoveX-and$_.y-eq$MoveY})){throw 'Requested observation landing is not original reachable'}
        $s=Send @{cmd='move_select';x=$MoveX;y=$MoveY}
        for($n=0;$n-lt40-and($s.movement_active-or$s.presentation_pending);$n++){$s=Send @{cmd='wait';ms=10000}}
        $s=Send @{cmd='observe'}
    }
    $indices=@(1,0,3,2,4,5)
    if($s.stage-eq96){$indices=@(6,1,0,3,2,4)}
    if($s.stage-eq97){$indices=@(6,4,5,1,0,3,2)}
    if($s.stage-eq99){$indices=@(6,7,3,5,4,1,0,2)}
    if($s.stage-eq93){$indices=@(4,7,8,9,10,1,0)}
    foreach($index in $indices) {
        if($MoveActor-ge0-and$index-ne$MoveActor){continue}
        if($s.units[$index].hp-le0){continue}
        if(($s.units[$index].status_flags-band0x80)-eq0){continue}
        if($MoveActor-lt0){$s=Send @{cmd='select_unit';index=$index}}
        Write-Host "actor=$index HP=$($s.units[$index].hp) AP=$($s.units[$index].ap) state=$($s.units[$index].action_state)"
        $g=Send @{cmd='observe_movement_graph';index=$index;occupied=(!$TerrainOnly)}
        $g|ConvertTo-Json -Depth 100|Set-Content "$run\graph-$index.json"
        if($index-eq1-and@($s.commands|Where-Object{$_.id-eq2-and$_.enabled}).Count){
            $s=Send @{cmd='command_select';index=2}
            $s|ConvertTo-Json -Depth 100|Set-Content "$run\items-$index.json"
            Write-Host "item modal=$($s.modal)"
            if($s.modal-in@('item_use','items')){$s=Send @{cmd='item_cancel'}}
            if($s.battle_state-eq0){$s=Send @{cmd='select_unit';index=$index}}
        }
        if($MoveActor-lt0-and@($s.commands|Where-Object{$_.id-eq1-and$_.enabled}).Count) {
            $s=Send @{cmd='command_select';index=1}
            $s|ConvertTo-Json -Depth 100|Set-Content "$run\movement-$index.json"
            Write-Host "reachable=$($s.reachable_cells.Count)"
            if($s.battle_state-ne0){$s=Send @{cmd='battle_cancel'}}
        }
        if(@($s.commands|Where-Object{$_.id-eq0-and$_.enabled}).Count) {
            $s=Send @{cmd='command_select';index=0}
            foreach($type in @($s.attacks|Where-Object{$_.enabled})) {
                if($s.battle_state-eq0){$s=Send @{cmd='select_unit';index=$index}}
                if($s.battle_state-eq1){$s=Send @{cmd='command_select';index=0}}
                $s=Send @{cmd='attack_select';index=$type.id}
                $s|ConvertTo-Json -Depth 100|Set-Content "$run\attack-$index-$($type.id).json"
                if($s.modal-eq'skills') {
                    foreach($skill in @($s.skills|Where-Object{$_.resource_failure-eq'none'})) {
                        $s=Send @{cmd='skill_select';skill_id=$skill.id}
                        $s|ConvertTo-Json -Depth 100|Set-Content "$run\skill-$index-$($skill.id).json"
                        Write-Host "skill=$($skill.id) targets=$($s.skill_targets-join',') centers=$($s.skill_cells.Count)"
                        $s=Send @{cmd='skill_cancel'}
                    }
                    if($s.modal-eq'skills'){$s=Send @{cmd='skill_cancel'}}
                }
                $s=Send @{cmd='battle_cancel'}
            }
            if($s.battle_state-notin@(0,1)){$s=Send @{cmd='battle_cancel'}}
        }
        if($s.battle_state-ne0){$s=Send @{cmd='battle_cancel'}}
    }
} finally {
    if(!$p.HasExited){$null=Send @{cmd='quit'};$p.WaitForExit(10000)|Out-Null}
    Write-Host "EVIDENCE=$run"
}
