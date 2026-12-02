param([string]$Executable = "$PSScriptRoot\..\out\verify-run002-start\S2NE.exe", [string]$Save, [switch]$InspectDeployment, [switch]$ThirdRoute)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..\..").Path
$run = Join-Path $root ('S2NE\out\campaign002-start-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $run | Out-Null
$info = [Diagnostics.ProcessStartInfo]::new()
$info.FileName = (Resolve-Path $Executable).Path
$info.Arguments = "--stdio `"$root`" --save-root `"$run\session`" --headless-speed"
if ($Save) { $info.Arguments += " --load `"$((Resolve-Path $Save).Path)`"" }
$info.UseShellExecute = $false
$info.RedirectStandardInput = $true
$info.RedirectStandardOutput = $true
$info.RedirectStandardError = $true
$info.Environment['SDL_VIDEODRIVER'] = 'dummy'
$info.Environment['SDL_AUDIODRIVER'] = 'dummy'
$game = [Diagnostics.Process]::Start($info)
$errors = $game.StandardError.ReadToEndAsync()
$sequence = 0
$log = [IO.StreamWriter]::new("$run\interaction.jsonl", $false, [Text.UTF8Encoding]::new($false))
$encoding = [Text.Encoding]::GetEncoding(950)
function Send($request, [bool]$success = $true) {
    if ($request.cmd -in @('key','mouse','assist_experience')) { throw 'Forbidden campaign002 input' }
    $script:sequence++
    $request.id = $script:sequence
    $game.StandardInput.WriteLine(($request | ConvertTo-Json -Depth 20 -Compress))
    $game.StandardInput.Flush()
    $read = $game.StandardOutput.ReadLineAsync()
    if (!$read.Wait(180000)) { throw 'Transport timeout; no retry' }
    if (!$read.Result) { throw 'Unexpected EOF' }
    $response = $read.Result | ConvertFrom-Json
    $log.WriteLine((@{request=$request;response=$response}|ConvertTo-Json -Depth 100 -Compress)); $log.Flush()
    if ($response.id -ne $script:sequence -or $response.ok -ne $success) { throw "Unexpected response $($read.Result)" }
    return $response.state
}
try {
    Write-Host "RUN=$run PID=$($game.Id)"
    $s = Send @{cmd='observe'}
    if ($Save) {
        if ($s.modal -ne 'campaign') { throw 'Expected lawful interbattle source' }
        $dead = @($s.units | Where-Object { $_.controllable -and ($_.status_flags -band 32) })
        if ($dead.Count) {
            $s = Send @{cmd='interbattle_select';index=2}
            $s = Send @{cmd='church_revival'}
            foreach ($unit in $dead) {
                $s = Send @{cmd='church_recipient';index=[int]$unit.index}
                $s | ConvertTo-Json -Depth 100 | Set-Content "$run\revival-price-$($unit.index).json" -Encoding utf8
                $s = Send @{cmd='church_confirm'}
                $s | ConvertTo-Json -Depth 100 | Set-Content "$run\revived-$($unit.index).json" -Encoding utf8
            }
            $s = Send @{cmd='church_leave'}
        }
        $s = Send @{cmd='interbattle_select';index=0;expect_after=@{modal='inn'}}
        $s = Send @{cmd='inn_auto_equipment'}
        $s = Send @{cmd='inn_auto_confirm'}
        $s | ConvertTo-Json -Depth 100 | Set-Content "$run\equipped.json" -Encoding utf8
        $s = Send @{cmd='inn_leave';expect_after=@{modal='campaign'}}
        $s = Send @{cmd='save_checkpoint';slot=6}
        if (@($s.units | Where-Object { $_.controllable -and (($_.status_flags -band 32) -or $_.equipment[0] -eq 0) }).Count) { throw 'Unresolved death or empty weapon; lawful slot6 retained before departure' }
        $s = Send @{cmd='interbattle_select';index=3}
    } else {
    for ($i=0; $i -lt 100 -and $s.scene -eq 'opening'; $i++) { $s=Send @{cmd='wait';ms=10000} }
    if ($s.scene -ne 'title') { throw "Original opening did not reach title: $($s.scene)" }
    $null = Send @{cmd='setup_confirm'} $false
    $s = Send @{cmd='new_game';expect_after=@{scene='setup'}}
    $null = Send @{cmd='setup_difficulty';index=5} $false
    $s = Send @{cmd='setup_difficulty';index=0;expect_after=@{difficulty=1;scene='setup'}}
    $s = Send @{cmd='setup_confirm'}
    }
    for ($i=0; $i -lt 800; $i++) {
        Write-Host "stage=$($s.stage) scene=$($s.scene) phase=$($s.prologue_phase) modal=$($s.modal)"
        if ($s.dialogue) { Write-Host ($encoding.GetString([byte[]]$s.dialogue.text_bytes)) }
        if ($s.choosing) {
            $s | ConvertTo-Json -Depth 100 | Set-Content "$run\choice.json" -Encoding utf8
            foreach ($c in $s.choices) { Write-Host "CHOICE $($c.index): $($encoding.GetString([byte[]]$c.text_bytes))" }
            $choice = @($s.choices | Where-Object { $encoding.GetString([byte[]]$_.text_bytes) -match $(if ($ThirdRoute) { '第三|合流' } else { '娜塔' }) })
            if ($choice.Count -ne 1) { throw 'Unmapped original choice retained in choice.json; no default branch' }
            $s = Send @{cmd='story_choose';index=[int]$choice[0].index}
        }
        elseif ($s.scene -eq 'battle' -and $s.modal -eq 'none' -and !$s.input_locked -and !$s.dialogue -and !$s.showing_objectives -and !$s.battle_intro -and !$s.deployment_requested) {
            $s | ConvertTo-Json -Depth 100 | Set-Content "$run\entry.json" -Encoding utf8
            $s = Send @{cmd='save_checkpoint';slot=5}
            $s | ConvertTo-Json -Depth 100 | Set-Content "$run\saved.json" -Encoding utf8
            Write-Host 'CHECKPOINT SAVED'; break
        }
        elseif ($s.dialogue_scrolling) { $s=Send @{cmd='wait';ms=1000} }
        elseif ($s.text_revealing) { $s=Send @{cmd='dialogue_reveal'} }
        elseif ($s.dialogue -and !$s.dialogue_scrolling) { $s=Send @{cmd='dialogue_advance'} }
        elseif ($s.showing_objectives) { $s=Send @{cmd='objectives_confirm'} }
        elseif ($s.deployment_requested -or $s.modal -eq 'deployment') {
            if($InspectDeployment){$s|ConvertTo-Json -Depth 100|Set-Content "$run\deployment-observe.json";break}
            $s=Send @{cmd='deployment_auto'}
        }
        elseif ($s.prologue_phase -eq 4) { $s=Send @{cmd='briefing_advance'} }
        else { $s=Send @{cmd='wait';ms=1000} }
    }
}
finally {
    if (!$game.HasExited) { $null=Send @{cmd='quit'}; $game.StandardInput.Close(); $game.WaitForExit(10000) | Out-Null }
    $log.Dispose()
    if ($errors.IsCompleted) { [IO.File]::WriteAllText("$run\stderr.txt",$errors.Result) }
    Write-Host "EVIDENCE=$run"
}
