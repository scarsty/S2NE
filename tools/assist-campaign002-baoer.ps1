param([Parameter(Mandatory=$true)][string]$Save,[int]$Amount=35,[string]$Executable="$PSScriptRoot\..\out\verify-run002-baoer\S2NE.exe")
$ErrorActionPreference='Stop'
$root=(Resolve-Path "$PSScriptRoot\..\..").Path
$run=Join-Path $root ('S2NE\out\campaign002-baoer-assist-'+[guid]::NewGuid().ToString('N'))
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
    $target=@($s.units|Where-Object{$_.id-eq27-and!$_.hostile})
    if($s.stage-ne89-or$target.Count-ne1-or$target[0].hp-le0){throw 'Only living Baoer at stage89 is authorized'}
    $s|ConvertTo-Json -Depth 100|Set-Content "$run\before.json"
    $s=Send @{cmd='assist_experience';index=$target[0].index;amount=$Amount}
    for($n=0;$n-lt100;$n++) {
        if($s.modal-in@('growth','learning','experience')) {$s=Send @{cmd='growth_confirm'};continue}
        if($s.input_locked-or$s.combat_feedback_active) {$s=Send @{cmd='wait';ms=10000};continue}
        break
    }
    $s=Send @{cmd='observe'}
    $s|ConvertTo-Json -Depth 100|Set-Content "$run\after.json"
    $s=Send @{cmd='save';slot=5}
    @{source=(Resolve-Path $Save).Path;source_sha256=(Get-FileHash $Save).Hash;executable_sha256=(Get-FileHash $info.FileName).Hash;authorized_id=27;amount=$Amount;after=$s.units[$target[0].index]}|ConvertTo-Json -Depth 20|Set-Content "$run\result.json"
} finally {
    if(!$p.HasExited){$null=Send @{cmd='quit'};$p.WaitForExit(10000)|Out-Null}
    $stderr.Result|Set-Content "$run\stderr.txt"
    Write-Host "EVIDENCE=$run"
}
