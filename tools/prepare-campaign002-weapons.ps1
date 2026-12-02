param([Parameter(Mandatory=$true)][string]$Save, [string]$Executable = "$PSScriptRoot\..\out\verify-run002-shop\S2NE.exe", [int[]]$Items = @(47,18), [int]$Stage = 74, [switch]$InspectOnly, [switch]$ReviveOnly, [switch]$EquipmentOnly)
$ErrorActionPreference='Stop'
$root=(Resolve-Path "$PSScriptRoot\..\..").Path
$run=Join-Path $root ('S2NE\out\campaign002-weapons-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $run | Out-Null
$info=[Diagnostics.ProcessStartInfo]::new()
$info.FileName=(Resolve-Path $Executable).Path
$info.Arguments="--stdio `"$root`" --save-root `"$run\session`" --load `"$((Resolve-Path $Save).Path)`" --headless-speed"
$info.UseShellExecute=$false
$info.RedirectStandardInput=$true
$info.RedirectStandardOutput=$true
$info.RedirectStandardError=$true
$info.Environment['SDL_VIDEODRIVER']='dummy'
$info.Environment['SDL_AUDIODRIVER']='dummy'
$game=[Diagnostics.Process]::Start($info)
$errors=$game.StandardError.ReadToEndAsync()
$sequence=0
function Send($request) {
    $script:sequence++;$request.id=$script:sequence
    $game.StandardInput.WriteLine(($request|ConvertTo-Json -Compress));$game.StandardInput.Flush()
    $pending=$game.StandardOutput.ReadLineAsync()
    if (!$pending.Wait(180000)) { throw 'Transport timeout; no replay' }
    $response=$pending.Result|ConvertFrom-Json
    @{request=$request;response=$response}|ConvertTo-Json -Depth 100 -Compress|Add-Content "$run\interaction.jsonl" -Encoding utf8
    if (!$response.ok) { throw $response.error }
    return $response.state
}
try {
    $s=Send @{cmd='observe'}
    if ($s.modal-ne'campaign'-or$s.stage-ne$Stage) { throw 'Unexpected lawful predeparture source' }
    if($EquipmentOnly){
        $s|ConvertTo-Json -Depth 100|Set-Content "$run\before.json" -Encoding utf8
        $s=Send @{cmd='interbattle_select';index=0}
        $s=Send @{cmd='inn_auto_equipment'};$s=Send @{cmd='inn_auto_confirm'}
        $s|ConvertTo-Json -Depth 100|Set-Content "$run\equipped.json" -Encoding utf8
        $s=Send @{cmd='inn_leave'};$s=Send @{cmd='save_checkpoint';slot=5}
        return
    }
    if($ReviveOnly){
        $s=Send @{cmd='interbattle_select';index=2};$s=Send @{cmd='church_revival'}
        $s|ConvertTo-Json -Depth 100|Set-Content "$run\church-before.json" -Encoding utf8
        $recipients=@($s.revival_recipients)
        foreach($index in $recipients){
            if($index-notin$s.revival_recipients){throw 'Expected original dead recipient unavailable'}
            $s=Send @{cmd='church_recipient';index=$index};$before=$s.money;$fee=$s.revival_cost
            $s=Send @{cmd='church_confirm'}
            if($s.money-ne$before-$fee-or($s.units[$index].status_flags-band0x20)){throw 'Original revival payment/status mismatch'}
            Write-Host "REVIVE index=$index quote=$fee money=$before->$($s.money) hp=$($s.units[$index].hp) xy=$($s.units[$index].x),$($s.units[$index].y)"
        }
        $s=Send @{cmd='church_leave'};$s=Send @{cmd='interbattle_select';index=0}
        $s=Send @{cmd='inn_auto_equipment'};$s=Send @{cmd='inn_auto_confirm'}
        $s|ConvertTo-Json -Depth 100|Set-Content "$run\equipped.json" -Encoding utf8
        $s=Send @{cmd='inn_leave'};$s=Send @{cmd='save_checkpoint';slot=5}
        $s|ConvertTo-Json -Depth 100|Set-Content "$run\prepared.json" -Encoding utf8
        return
    }
    $s=Send @{cmd='interbattle_select';index=1}
    $s=Send @{cmd='wait';ms=1000}
    if($InspectOnly){
        foreach($category in 0..2){
            $s=Send @{cmd='shop_category';index=$category}
            $s=Send @{cmd='wait';ms=1000}
            $s|ConvertTo-Json -Depth 100|Set-Content "$run\shop-category-$category.json"
            $s=Send @{cmd='shop_back'}
            $s=Send @{cmd='wait';ms=1000}
        }
        return
    }
    $s=Send @{cmd='shop_category';index=0}
    $s=Send @{cmd='wait';ms=1000}
    foreach($id in $Items) {
        $s=Send @{cmd='shop_item';index=$id}
        $s=Send @{cmd='wait';ms=1000}
        $s=Send @{cmd='shop_commit'}
    }
    $s=Send @{cmd='shop_back'}
    $s=Send @{cmd='shop_back'}
    $s=Send @{cmd='interbattle_select';index=0}
    $s=Send @{cmd='inn_auto_equipment'}
    $s=Send @{cmd='inn_auto_confirm'}
    $s|ConvertTo-Json -Depth 100|Set-Content "$run\equipped.json" -Encoding utf8
    if(@($s.units|Where-Object{$_.controllable-and$_.equipment[0]-eq0}).Count) { throw 'Original automatic equipment did not fill missing weapons' }
    $s=Send @{cmd='inn_leave'}
    $s=Send @{cmd='save_checkpoint';slot=6}
    Write-Host "PREPARED=$run money=$($s.money)"
} finally {
    if(!$game.HasExited) { $null=Send @{cmd='quit'};$game.StandardInput.Close();$game.WaitForExit(10000)|Out-Null }
    if($errors.IsCompleted) { [IO.File]::WriteAllText("$run\stderr.txt",$errors.Result) }
    Write-Host "EVIDENCE=$run"
}
