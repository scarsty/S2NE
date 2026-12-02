param([Parameter(Mandatory=$true)][string]$Save,[Parameter(Mandatory=$true)][string]$Executable)
$ErrorActionPreference='Stop';$root=(Resolve-Path "$PSScriptRoot\..\..").Path;$run=Join-Path $root ('S2NE\out\campaign002-126-story-'+[guid]::NewGuid().ToString('N'));New-Item $run -ItemType Directory|Out-Null
$i=[Diagnostics.ProcessStartInfo]::new();$i.FileName=(Resolve-Path $Executable).Path;$i.Arguments="--stdio `"$root`" --save-root `"$run\session`" --load `"$((Resolve-Path $Save).Path)`" --headless-speed";$i.UseShellExecute=$false;$i.RedirectStandardInput=$true;$i.RedirectStandardOutput=$true;$i.RedirectStandardError=$true;$i.Environment['SDL_VIDEODRIVER']='dummy';$i.Environment['SDL_AUDIODRIVER']='dummy';$p=[Diagnostics.Process]::Start($i);$id=0
function Send($q){$script:id++;$q.id=$script:id;$p.StandardInput.WriteLine(($q|ConvertTo-Json -Compress));$p.StandardInput.Flush();$l=$p.StandardOutput.ReadLine();if(!$l){throw "EOF $($q.cmd)"};$x=$l|ConvertFrom-Json;Add-Content "$run\interaction.jsonl" (@{request=$q;response=$x}|ConvertTo-Json -Depth 100 -Compress);if(!$x.ok){throw "$($q.cmd): $($x.error)"};$x.state}
try {
    $s=Send @{cmd='observe'}
    if($s.stage -ne 124){throw 'source stage mismatch'}
    $s=Send @{cmd='interbattle_select';index=3};$s=Send @{cmd='briefing_advance'}
    for($n=0;$n-lt200;$n++) {
        if($s.campaign_rewards){break}
        if($s.choosing -and !$s.dialogue_scrolling){$s=Send @{cmd='story_choose';index=1};continue}
        if($s.dialogue_scrolling){$s=Send @{cmd='await_state';max_frames=4000;expect_after=@{response_required=$true}};continue}
        if($s.dialogue){$s=Send @{cmd='dialogue_advance'};continue}
        if($s.modal -eq 'deployment'){$s=Send @{cmd='deployment_auto'};continue}
        $s=Send @{cmd='await_state';max_frames=4000;expect_after=@{response_required=$true}}
    }
    if(!$s.campaign_rewards){throw '126 reward boundary not reached'}
    $s=Send @{cmd='save_checkpoint';slot=4};$s=Send @{cmd='rewards_confirm'}
    for($n=0;$n-lt100 -and !$s.interbattle -and !$s.ending;$n++) {
        if($s.dialogue_scrolling){$s=Send @{cmd='await_state';max_frames=4000;expect_after=@{response_required=$true}}}
        elseif($s.dialogue){$s=Send @{cmd='dialogue_advance'}}
        elseif($s.campaign_rewards){$s=Send @{cmd='rewards_confirm'}}
        else{$s=Send @{cmd='await_state';max_frames=4000;expect_after=@{response_required=$true}}}
    }
    $s=Send @{cmd='save_checkpoint';slot=5};$s|ConvertTo-Json -Depth 100|Set-Content "$run\final-state.json" -Encoding utf8;Get-FileHash "$run\session\SAVE\UJ05.SAV"|Format-List;Write-Host "RUN=$run"
} finally {if(!$p.HasExited){try{$null=Send @{cmd='quit'}}catch{};$p.WaitForExit(10000)|Out-Null}}


