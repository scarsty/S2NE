param([Parameter(Mandatory=$true)][string]$Save,[Parameter(Mandatory=$true)][string]$Executable)
$ErrorActionPreference='Stop'
$root=(Resolve-Path "$PSScriptRoot\..\..").Path
$run=Join-Path $root ('S2NE\out\story-choose-scroll-test-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $run | Out-Null
$i=[Diagnostics.ProcessStartInfo]::new();$i.FileName=(Resolve-Path $Executable).Path
$i.Arguments="--stdio `"$root`" --save-root `"$run\session`" --load `"$((Resolve-Path $Save).Path)`" --headless-speed"
$i.UseShellExecute=$false;$i.RedirectStandardInput=$true;$i.RedirectStandardOutput=$true;$i.RedirectStandardError=$true
$i.Environment['SDL_VIDEODRIVER']='dummy';$i.Environment['SDL_AUDIODRIVER']='dummy'
$p=[Diagnostics.Process]::Start($i);$id=0
function Send($q){$script:id++;$q.id=$script:id;$p.StandardInput.WriteLine(($q|ConvertTo-Json -Compress));$p.StandardInput.Flush();$l=$p.StandardOutput.ReadLine();if(!$l){throw 'EOF'};$l|ConvertFrom-Json}
try {
    $s=(Send @{cmd='observe'}).state
    $s=(Send @{cmd='interbattle_select';index=3}).state
    $s=(Send @{cmd='briefing_advance'}).state
    while(!$s.choosing){
        if($s.dialogue_scrolling){$s=(Send @{cmd='await_state';max_frames=4000;expect_after=@{response_required=$true}}).state;continue}
        if($s.dialogue){$s=(Send @{cmd='dialogue_advance'}).state;continue}
        if($s.modal -eq 'deployment'){$s=(Send @{cmd='deployment_auto'}).state;continue}
        $s=(Send @{cmd='await_state';max_frames=4000;expect_after=@{response_required=$true}}).state
    }
    if(!$s.dialogue_scrolling){throw 'Choice did not reach scrolling boundary'}
    $before=@($s.stage,$s.turn,$s.prologue_phase,$s.story_event,$s.story_line,$s.choosing,$s.dialogue_scrolling,$s.selection)|ConvertTo-Json -Compress
    $rejected=Send @{cmd='story_choose';index=1}
    $after=@($rejected.state.stage,$rejected.state.turn,$rejected.state.prologue_phase,$rejected.state.story_event,$rejected.state.story_line,$rejected.state.choosing,$rejected.state.dialogue_scrolling,$rejected.state.selection)|ConvertTo-Json -Compress
    if($rejected.ok -or $after -ne $before){throw 'Scrolling choice was accepted or mutated state'}
    while($s.dialogue_scrolling){$s=(Send @{cmd='await_state';max_frames=4000;expect_after=@{response_required=$true}}).state}
    $accepted=Send @{cmd='story_choose';index=1}
    if(!$accepted.ok -or $accepted.state.choosing){throw 'Settled choice was not accepted'}
    Write-Host "PASS rejected scrolling choice without mutation; accepted after settle. Evidence=$run"
} finally {if(!$p.HasExited){try{$null=Send @{cmd='quit'}}catch{};$p.WaitForExit(10000)|Out-Null}}
