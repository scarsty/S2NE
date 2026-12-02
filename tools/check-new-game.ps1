param(
    [string]$Executable = "$PSScriptRoot\..\out\x64\Release\S2NE.exe",
    [int[]]$Difficulty = @(0, 1, 2, 3, 4)
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..\..").Path
foreach ($index in $Difficulty) {
    $info = [Diagnostics.ProcessStartInfo]::new()
    $info.FileName = (Resolve-Path $Executable).Path
    $folder = Join-Path $PSScriptRoot ('..\out\new-game-regression-' + [Guid]::NewGuid().ToString('N'))
    $info.Arguments = "--stdio `"$root`" --save-root `"$folder`" --headless-speed"
    $info.UseShellExecute = $false
    $info.RedirectStandardInput = $true
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $info.Environment['SDL_VIDEODRIVER'] = 'dummy'
    $info.Environment['SDL_AUDIODRIVER'] = 'dummy'
    $game = [Diagnostics.Process]::Start($info)
    $errors = $game.StandardError.ReadToEndAsync()
    try {
        $sequence = 0
        foreach ($request in @(@{cmd='new_game'}, @{cmd='setup_difficulty'; index=$index}, @{cmd='setup_confirm'}, @{cmd='wait'; ms=1000}, @{cmd='observe'})) {
            $request.id = ++$sequence
            $game.StandardInput.WriteLine(($request | ConvertTo-Json -Compress))
            $game.StandardInput.Flush()
            $read = $game.StandardOutput.ReadLineAsync()
            if (!$read.Wait(60000)) { throw "New game timeout: difficulty=$index command=$($request.cmd)" }
            if (!$read.Result) { throw "New game exited: difficulty=$index command=$($request.cmd): $($errors.GetAwaiter().GetResult())" }
            $response = $read.Result | ConvertFrom-Json
            if (!$response.ok -or $response.id -ne $sequence) { throw "New game failed: $($read.Result)" }
            if ($request.cmd -eq 'setup_difficulty' -and $response.state.difficulty -ne ($index + 1)) { throw "Setup difficulty was not applied: $($response.state.difficulty)" }
        }
        if ($response.state.scene -eq 'title' -or $response.state.scene -eq 'setup') { throw 'New game did not enter prologue' }
        $game.StandardInput.Close()
        if (!$game.WaitForExit(10000)) { throw 'New game did not exit after EOF' }
        if ($game.ExitCode -ne 0) { throw "New game exit code $($game.ExitCode): $($errors.GetAwaiter().GetResult())" }
        Write-Output "PASS new game difficulty=$index scene=$($response.state.scene) phase=$($response.state.prologue_phase)"
    } finally {
        if (!$game.HasExited) { Stop-Process -Id $game.Id }
        $game.Dispose()
    }
}
