param([string]$Executable = "$PSScriptRoot\..\out\x64\Release\S2NE.exe")
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..\..").Path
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
    $null = Send @{cmd='skip_opening'}
    foreach ($expected in @(4, 0, 4)) {
        $null = Send @{cmd='mouse'; x=300; y=350; button='left'}
        $state = Send @{cmd='observe'}
        if ($state.scene -ne 'title' -or $state.campaign -ne $expected) { throw 'Mouse switch did not reach the other title menu' }
    }
    $state = Send @{cmd='new_game'}
    if ($state.scene -ne 'setup' -or $state.campaign -ne 4) { throw 'DR difficulty page unavailable' }
    $state = Send @{cmd='setup_confirm'}
    if ($state.stage -ne 103 -or $state.units.Count -eq 0) { throw 'DR start game unavailable' }
    $null = Send @{cmd='quit'}
    $game.StandardInput.Close()
    if (-not $game.WaitForExit(60000) -or $game.ExitCode -ne 0) { throw 'Game did not exit cleanly' }
    if ($errors.Result -match 'Unsupported FLIC|terminating|unhandled') { throw $errors.Result }
    Write-Output 'PASS mouse NE -> DR -> NE -> DR, title retained, difficulty and DR start, clean exit'
} finally {
    if (-not $game.HasExited) { Stop-Process -Id $game.Id; $game.WaitForExit() }
    $game.Dispose()
    if (Test-Path -LiteralPath (Join-Path $folder 'content') -PathType Container) {
        if (@(Get-ChildItem -LiteralPath (Join-Path $folder 'content') -Force).Count -eq 0) { Remove-Item -LiteralPath (Join-Path $folder 'content') }
    }
    if ((Test-Path -LiteralPath $folder) -and @(Get-ChildItem -LiteralPath $folder -Force).Count -eq 0) { Remove-Item -LiteralPath $folder }
}
