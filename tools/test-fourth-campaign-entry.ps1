param([string]$Executable = "$PSScriptRoot\..\out\x64\Release\S2NE.exe")
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..\..").Path
$folder = Join-Path $root ('S2NE\out\fourth-entry-' + [Guid]::NewGuid().ToString('N'))
$info = [Diagnostics.ProcessStartInfo]::new()
$info.FileName = (Resolve-Path -LiteralPath $Executable).Path
$info.WorkingDirectory = $root
$info.Arguments = "--stdio `"$root`" --save-root `"$folder`" --headless-speed"
$info.UseShellExecute = $false
$info.RedirectStandardInput = $true
$info.RedirectStandardOutput = $true
$info.RedirectStandardError = $true
$info.Environment['SDL_VIDEODRIVER'] = 'dummy'
$info.Environment['SDL_AUDIODRIVER'] = 'dummy'
$game = [Diagnostics.Process]::Start($info)
$errors = $game.StandardError.ReadToEndAsync()
$script:sequence = 0
function Send($Request, [bool]$Success = $true) {
    $script:sequence++
    $Request.id = $script:sequence
    $game.StandardInput.WriteLine(($Request | ConvertTo-Json -Depth 10 -Compress))
    $game.StandardInput.Flush()
    $read = $game.StandardOutput.ReadLineAsync()
    if (-not $read.Wait(60000)) { throw 'Fourth-campaign entry test timed out' }
    if (-not $read.Result) { throw 'Game exited before responding' }
    $response = $read.Result | ConvertFrom-Json
    if ($response.id -ne $script:sequence -or $response.ok -ne $Success) { throw "Unexpected response: $($read.Result)" }
    return $response.state
}
try {
    $null = Send @{cmd='skip_opening'}
    $state = Send @{cmd='new_game'; campaign=4}
    if ($state.scene -ne 'setup' -or $state.campaign -ne 4) { throw "Fourth campaign did not use shared difficulty page: $($state | ConvertTo-Json -Depth 3 -Compress)" }
    $state = Send @{cmd='setup_difficulty'; index=3}
    if ($state.difficulty -ne 4) { throw 'Shared difficulty selection failed' }
    $state = Send @{cmd='setup_confirm'} $false
    if ($state.scene -ne 'setup' -or $state.campaign -ne 4 -or $state.units.Count -ne 0) { throw 'Unready fourth campaign entered another campaign' }
    $null = Send @{cmd='key'; key='Escape'}
    $null = Send @{cmd='key'; key='Return'}
    $state = Send @{cmd='observe'}
    if ($state.scene -ne 'setup' -or $state.campaign -ne 4) { throw 'Keyboard title activation lost fourth campaign' }
    $null = Send @{cmd='key'; key='Escape'}
    $null = Send @{cmd='mouse'; x=300; y=350; button='move'}
    $null = Send @{cmd='mouse'; x=300; y=350; button='left'}
    $state = Send @{cmd='observe'}
    if ($state.scene -ne 'setup' -or $state.campaign -ne 4) { throw 'Mouse title activation lost fourth campaign' }
    $null = Send @{cmd='key'; key='Escape'}
    $state = Send @{cmd='new_game'}
    if ($state.scene -ne 'setup' -or $state.campaign -ne 0) { throw 'Original new game retained fourth-campaign selection' }
    $null = Send @{cmd='setup_confirm'}
    $null = Send @{cmd='quit'}
    $game.StandardInput.Close()
    if (-not $game.WaitForExit(60000) -or $game.ExitCode -ne 0) { throw 'Game did not exit cleanly' }
    if ($errors.Result -notmatch 'Fourth campaign is not runtime-ready') { throw 'Missing explicit package readiness error' }
    Write-Output 'PASS shared title/difficulty, fourth-campaign rejection, original new-game isolation and clean exit'
} finally {
    if (-not $game.HasExited) { Stop-Process -Id $game.Id; $game.WaitForExit() }
    $game.Dispose()
    if ((Test-Path -LiteralPath $folder) -and @(Get-ChildItem -LiteralPath $folder -Force).Count -eq 0) { Remove-Item -LiteralPath $folder }
}
