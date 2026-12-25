param(
    [string]$Executable = "$PSScriptRoot\..\out\x64\Release\S2NE.exe",
    [string]$ResourceDirectory = "$PSScriptRoot\..\.."
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path -LiteralPath $ResourceDirectory).Path
$folder = Join-Path ([IO.Path]::GetTempPath()) ('s2ne-switch-' + [Guid]::NewGuid().ToString('N'))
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
$info.Environment['S2NE_STARTUP_TRACE'] = '1'
$game = [Diagnostics.Process]::Start($info)
$errors = $game.StandardError.ReadToEndAsync()
$script:sequence = 0
function Send($Request) {
    $script:sequence++
    $Request.id = $script:sequence
    $game.StandardInput.WriteLine(($Request | ConvertTo-Json -Compress))
    $game.StandardInput.Flush()
    do {
        $read = $game.StandardOutput.ReadLineAsync()
        if (-not $read.Wait(60000)) { throw 'Content switch timed out' }
        if (-not $read.Result) { throw 'Game exited before responding' }
    } while (-not $read.Result.StartsWith('{'))
    $response = $read.Result | ConvertFrom-Json
    if ($response.id -ne $script:sequence -or -not $response.ok) { throw "Unexpected response: $($read.Result)" }
    return $response.state
}
try {
    $initial = Send @{cmd='skip_opening'}
    $windowId = $initial.window_id
    if (-not $windowId) { throw 'Missing persistent SDL window ID' }
    foreach ($expected in @(4, 0, 4)) {
        $null = Send @{cmd='mouse'; x=300; y=350; button='left'}
        $state = Send @{cmd='observe'}
        if ($state.window_id -ne $windowId) { throw 'Content switch recreated the SDL window' }
        if ($state.scene -ne 'title' -or $state.campaign -ne $expected) { throw 'Mouse switch did not reach the other title menu' }
    }
    $state = Send @{cmd='new_game'}
    if ($state.scene -ne 'setup' -or $state.campaign -ne 4) { throw 'DR difficulty page unavailable' }
    $state = Send @{cmd='key'; key='Escape'}
    if ($state.scene -ne 'title') { throw 'DR setup did not return to title' }
    $null = Send @{cmd='new_game'; campaign=1}
    $state = Send @{cmd='observe'}
    if ($state.scene -ne 'title' -or $state.campaign -ne 1) { throw 'S1 must initially show the static title' }
    $state = Send @{cmd='key'; key='Return'}
    if ($state.scene -ne 'setup') { throw 'S1 new game must show difficulty before CUT01' }
    $state = Send @{cmd='key'; key='Escape'}
    if ($state.scene -ne 'title') { throw 'Cancelling S1 setup must return to title without CUT01' }
    $state = Send @{cmd='new_game'}
    if ($state.scene -ne 'setup') { throw 'S1 difficulty page unavailable' }
    $index = if ($state.difficulty -eq 4) { 4 } else { 3 }
    $null = Send @{cmd='setup_difficulty'; index=$index}
    $state = Send @{cmd='key'; key='Return'}
    if ($state.scene -ne 'new_game_movie') { throw 'Confirming S1 difficulty did not start CUT01' }
    $state = Send @{cmd='await_state'; expect_after=@{stage=1}; max_frames=7000}
    if ($state.stage -ne 1 -or $state.units.Count -eq 0) { throw 'Finishing S1 CUT01 did not reach stage one' }
    if ($state.difficulty -ne ($index + 1)) { throw 'S1 did not start stage one at the confirmed difficulty' }
    $null = Send @{cmd='quit'}
    $game.StandardInput.Close()
    if (-not $game.WaitForExit(60000) -or $game.ExitCode -ne 0) { throw 'Game did not exit cleanly' }
    if ($errors.Result -match '(?i)\bFLIC\b(?!\s+bytes=)|terminating|unhandled') { throw $errors.Result }
    $frames = [regex]::Matches($errors.Result, 'opening-first-size=(\d+)')
    if ($frames.Count -ne 5) { throw 'Missing initial frame evidence for content sessions' }
    $sizes = @($frames | ForEach-Object { [long]$_.Groups[1].Value })
    $backgrounds = [regex]::Matches($errors.Result, '(?s)opening-frame-hash=(\d+).*?menu-background-hash=(\d+)')
    if ($backgrounds.Count -ne 5) { throw 'Missing switched title background evidence' }
    foreach ($background in @($backgrounds | Select-Object -Skip 1)) {
        if ($background.Groups[1].Value -ne $background.Groups[2].Value) {
            throw 'Switched first frame background differs from the full-width title background'
        }
    }
    if ($sizes[1] -ne $sizes[2] -or $sizes[2] -ne $sizes[3] -or $sizes[3] -ne $sizes[4] -or $sizes[1] -le 640*480*4) {
        throw "Switched title first frame is not consistently widescreen: $sizes"
    }
    Write-Output 'PASS NE/DR content switching, S1 setup cancellation, CUT01 after difficulty confirmation, and S1 stage one'
} finally {
    if (-not $game.HasExited) { Stop-Process -Id $game.Id; $game.WaitForExit() }
    $game.Dispose()
    if (Test-Path -LiteralPath $folder) { Remove-Item -LiteralPath $folder -Recurse -Force }
}
