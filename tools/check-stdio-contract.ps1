param(
    [Parameter(Mandatory=$true)][string]$Save,
    [string]$Executable = "$PSScriptRoot\..\out\x64\Release\S2NE.exe"
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..\..").Path
$folder = Join-Path $root ('S2NE\out\stdio-contract-' + [Guid]::NewGuid().ToString('N'))
$info = [Diagnostics.ProcessStartInfo]::new()
$info.FileName = (Resolve-Path $Executable).Path
$info.Arguments = "--stdio `"$root`" --save-root `"$folder`" --load `"$((Resolve-Path $Save).Path)`" --headless-speed"
$info.UseShellExecute = $false
$info.RedirectStandardInput = $true
$info.RedirectStandardOutput = $true
$info.RedirectStandardError = $true
$info.Environment['SDL_VIDEODRIVER'] = 'dummy'
$info.Environment['SDL_AUDIODRIVER'] = 'dummy'
$game = [Diagnostics.Process]::Start($info)
$errors = $game.StandardError.ReadToEndAsync()
$script:sequence = 0
function Send($request, [bool]$success = $true) {
    $script:sequence++
    $request.id = $script:sequence
    $game.StandardInput.WriteLine(($request | ConvertTo-Json -Depth 20 -Compress))
    $game.StandardInput.Flush()
    $read = $game.StandardOutput.ReadLineAsync()
    if (!$read.Wait(60000)) { throw 'Test transport timeout; no next command sent' }
    if (!$read.Result) { throw "Game exited: $($errors.Result)" }
    $response = ConvertFrom-Json $read.Result
    if ($response.id -ne $script:sequence -or $response.ok -ne $success -or !$response.state) { throw "Unexpected response id=$($response.id): $($response.error); scene=$($response.state.scene) modal=$($response.state.modal) battle_state=$($response.state.battle_state) selected=$($response.state.selected)" }
    if ($response.state.interaction.mode -notin @('input','advancing','blocked') -or $response.state.interaction.context -ne $response.state.modal) { throw 'Missing or inconsistent interaction diagnostics' }
    Write-Output $response
}
try {
    $s = (Send @{cmd='observe'}).state
    $stage = $s.stage
    $batch = Send @{cmd='transaction'; steps=@(
        @{cmd='observe'; expect_after=@{stage=$stage}},
        @{cmd='observe'; expect_after=@{stage=$stage}}
    )}
    if ($batch.completed_steps -ne 2) { throw 'Transaction did not complete both steps' }
    $failed = Send @{cmd='transaction'; steps=@(
        @{cmd='observe'; expect_after=@{stage=-1}},
        @{cmd='key'; key='Return'; expect_after=@{stage=$stage}}
    )} $false
    if ($failed.completed_steps -ne 0 -or $failed.failed_step -ne 0 -or $failed.state.stage -ne $stage) { throw 'Transaction failure did not stop remaining steps' }
    $rejected = Send @{cmd='key'; key='Return'; expect_before=@{stage=-1}} $false
    if ($rejected.state.stage -ne $stage) { throw 'Precondition failure changed stage' }
    $null = Send @{cmd='await_state'; expect_after=@{stage=-1}; max_frames=2} $false
    for ($step=0; $step -lt 100; $step++) {
        $s = (Send @{cmd='observe'}).state
        if ($s.scene -eq 'battle' -and !$s.battle_intro -and !$s.showing_objectives) { break }
        if ($s.prologue_phase -in @(11,12,13,14) -or $s.dialogue_scrolling -or $s.battle_intro) {
            $null = Send @{cmd='wait'; ms=1000}
        } else {
            $null = Send @{cmd='key'; key='Left Alt'}
            $null = Send @{cmd='key'; key='Return'}
        }
    }
    if ($step -eq 100) { throw 'Intro did not reach battle within input budget' }
    $null = Send @{cmd='await_state'; expect_after=@{computer_actions=$false; battle_intro=$false; showing_objectives=$false}; max_frames=2000}
    $null = Send @{cmd='key'; key='Escape'}
    $null = Send @{cmd='select_unit'; index=0; expect_after=@{selected=0; battle_state=1}}
    $null = Send @{cmd='command_select'; index=5; expect_before=@{selected=0; battle_state=1}; expect_after=@{selected=0; battle_state=5}}
    $cancel = Send @{cmd='key'; key='Escape'; expect_after=@{selected=-1; battle_state=0}}
    if ($cancel.state.units[0].action_state -eq 2) { throw 'Cancelled finish committed the action' }
    $null = Send @{cmd='select_unit'; index=0; expect_after=@{selected=0; battle_state=1}}
    $null = Send @{cmd='command_select'; index=5; expect_after=@{battle_state=5}}
    $null = Send @{cmd='key'; key='Return'; expect_before=@{battle_state=5}}
    $done = Send @{cmd='await_state'; expect_after=@{selected=-1; battle_state=0}; max_frames=200} $false
    if ($done.state.battle_state -eq 5) {
        $done = Send @{cmd='key'; key='Return'; expect_before=@{battle_state=5}; expect_after=@{selected=1; battle_state=1}}
    }
    if ($done.state.units[0].action_state -ne 2) { throw 'Finish action was not committed' }
    $null = Send @{cmd='observe'; expect_after=@{stage=-1}} $false
    $null = Send @{cmd='quit'}
    $game.StandardInput.Close()
    if (!$game.WaitForExit(60000) -or $game.ExitCode -ne 0) { throw 'Game did not exit cleanly' }
    Write-Output 'PASS: precondition rejection, frame-bound await failure/success, selection, finish cancel/retry/commit, postcondition failure and quit'
}
finally {
    if (!$game.HasExited) { Stop-Process -Id $game.Id; $game.WaitForExit() }
    $game.Dispose()
}
