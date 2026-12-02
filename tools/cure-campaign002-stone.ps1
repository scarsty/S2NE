param([Parameter(Mandatory=$true)][string]$Save)
$ErrorActionPreference='Stop'
$root=(Resolve-Path "$PSScriptRoot\..\..").Path
$run=Join-Path $root ('S2NE\out\campaign002-cure-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $run|Out-Null
$info=[Diagnostics.ProcessStartInfo]::new()
$info.FileName=(Resolve-Path "$PSScriptRoot\..\out\verify-run002-safety\S2NE.exe").Path
$info.Arguments="--stdio `"$root`" --save-root `"$run\session`" --load `"$((Resolve-Path $Save).Path)`" --headless-speed"
$info.UseShellExecute=$false
$info.RedirectStandardInput=$true
$info.RedirectStandardOutput=$true
$info.RedirectStandardError=$true
$info.Environment['SDL_VIDEODRIVER']='dummy'
$info.Environment['SDL_AUDIODRIVER']='dummy'
$game=[Diagnostics.Process]::Start($info)
$err=$game.StandardError.ReadToEndAsync()
$seq=0
function Send($q){
    $script:seq++;$q.id=$script:seq
    $game.StandardInput.WriteLine(($q|ConvertTo-Json -Compress));$game.StandardInput.Flush()
    $read=$game.StandardOutput.ReadLineAsync()
    if(!$read.Wait(180000)){throw 'Timeout; no replay'}
    $v=$read.Result|ConvertFrom-Json
    @{request=$q;response=$v}|ConvertTo-Json -Depth 100 -Compress|Add-Content "$run\interaction.jsonl"
    if(!$v.ok){throw $v.error}
    return $v.state
}
try{
    $s=Send @{cmd='observe'}
    foreach($target in @(0,1)){
        if($s.battle_state-eq0){$s=Send @{cmd='select_unit';index=3}}
        $s=Send @{cmd='command_select';index=1}
        $pos=if($target-eq0){@{x=5;y=55}}else{@{x=4;y=55}}
        $s=Send @{cmd='move_select';x=$pos.x;y=$pos.y}
        $s=Send @{cmd='await_state';max_frames=4000;expect_after=@{movement_active=$false;computer_actions=$false;combat_feedback_active=$false}}
        $s=Send @{cmd='command_select';index=2}
        $s=Send @{cmd='item_select';item_id=260}
        $s=Send @{cmd='item_confirm'}
        $s=Send @{cmd='item_confirm'}
        $s=Send @{cmd='item_target_select';index=$target}
        $s=Send @{cmd='await_state';max_frames=4000;expect_after=@{response_required=$true}}
        $s=Send @{cmd='wait';ms=10000}
        $s|ConvertTo-Json -Depth 100|Set-Content "$run\cured-$target.json"
        if($s.modal-eq'items'){$s=Send @{cmd='item_cancel'}}
        if($s.battle_state-ne0){$s=Send @{cmd='battle_cancel'}}
    }
    $s=Send @{cmd='save_checkpoint';slot=5}
}finally{
    if(!$game.HasExited){$null=Send @{cmd='quit'};$game.WaitForExit(10000)|Out-Null}
    Write-Host "EVIDENCE=$run"
}
