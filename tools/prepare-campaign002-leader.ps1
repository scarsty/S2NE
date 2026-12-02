param([Parameter(Mandatory=$true)][string]$Save,[string]$Executable="$PSScriptRoot\..\out\verify-run002-leader-hub\S2NE.exe",[switch]$VerifyOnly)
$ErrorActionPreference='Stop'
$root=(Resolve-Path "$PSScriptRoot\..\..").Path
$run=Join-Path $root ('S2NE\out\campaign002-leader-hub-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $run|Out-Null
$info=[Diagnostics.ProcessStartInfo]::new()
$info.FileName=(Resolve-Path $Executable).Path
$info.Arguments="--stdio `"$root`" --save-root `"$run\session`" --load `"$((Resolve-Path $Save).Path)`" --headless-speed"
$info.UseShellExecute=$false;$info.RedirectStandardInput=$true;$info.RedirectStandardOutput=$true;$info.RedirectStandardError=$true
$info.Environment['SDL_VIDEODRIVER']='dummy';$info.Environment['SDL_AUDIODRIVER']='dummy'
$p=[Diagnostics.Process]::Start($info);$stderr=$p.StandardError.ReadToEndAsync();$sequence=0
function Send($q) {
    $script:sequence++;$q.id=$script:sequence
    $p.StandardInput.WriteLine(($q|ConvertTo-Json -Compress));$p.StandardInput.Flush()
    $task=$p.StandardOutput.ReadLineAsync();if(!$task.Wait(180000)){throw 'Timeout, do not replay'}
    $response=$task.Result|ConvertFrom-Json
    @{request=$q;response=$response}|ConvertTo-Json -Depth 100 -Compress|Add-Content "$run\interaction.jsonl"
    if(!$response.ok){throw $response.error};return $response.state
}
try {
    $s=Send @{cmd='observe'}
    $s|ConvertTo-Json -Depth 100|Set-Content "$run\before.json"
    if($s.stage-ne88-or!$s.interbattle-or$s.units[0].id-ne1){throw 'Required stage88 original interbattle source'}
    if(!$VerifyOnly) {
        $u=$s.units[0]
        if($u.class_id-ne88-or$u.level-ne7-or$u.xp-ne60-or$u.xp_threshold-ne120){throw 'Source growth differs from authorized minimum'}
        $s=Send @{cmd='assist_experience';index=0;amount=420}
        for($n=0;$n-lt100;$n++) {
            $s|ConvertTo-Json -Depth 100|Set-Content "$run\growth-$n.json"
            if($s.modal-in@('growth','learning','experience')) {$s=Send @{cmd='growth_confirm'};continue}
            if($s.input_locked-and!$s.interbattle) {$s=Send @{cmd='wait';ms=1000};continue}
            break
        }
        $s=Send @{cmd='observe'}
        if($s.units[0].level-ne11-or$s.units[0].xp-ne0){throw 'Original four-level growth not committed'}
        $s=Send @{cmd='promotion_open';index=0}
        $choices=@($s.promotion_candidates)
        $index=-1
        for($i=0;$i-lt$choices.Count;$i++){if($choices[$i].kind-eq91){$index=$i}}
        if($index-lt0){throw 'Original highest-lord candidate not offered'}
        $s=Send @{cmd='promotion_choose';index=$index}
        $groups=@(0..10|Where-Object{($choices[$index].training_mask-band(1-shl$_))-ne0})
        if($groups.Count){$group=$groups|Get-Random;$s=Send @{cmd='promotion_train';group=$group}}
        $s=Send @{cmd='promotion_confirm'}
        $s=Send @{cmd='observe'}
        if($s.units[0].class_id-ne91-or!($s.units[0].abilities-band0x40000)){throw 'Original leadership promotion did not commit'}
        $s=Send @{cmd='save_checkpoint';slot=5}
    } else {
        if($s.units[0].class_id-ne91-or!($s.units[0].abilities-band0x40000)){throw 'Reloaded stage88 leadership missing'}
    }
    $s|ConvertTo-Json -Depth 100|Set-Content "$run\after.json"
    @{source=(Resolve-Path $Save).Path;source_sha256=(Get-FileHash $Save).Hash;executable_sha256=(Get-FileHash $info.FileName).Hash;authorized_id=1;amount=$(if($VerifyOnly){0}else{420});training_group=$group}|ConvertTo-Json|Set-Content "$run\result.json"
} finally {
    if(!$p.HasExited){$null=Send @{cmd='quit'};$p.WaitForExit(10000)|Out-Null}
    $stderr.Result|Set-Content "$run\stderr.txt"
    Write-Host "EVIDENCE=$run"
}
