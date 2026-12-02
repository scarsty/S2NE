param(
    [string]$ResourceDirectory = (Join-Path $PSScriptRoot '..\..'),
    [string]$Executable = 'S2NE.exe',
    [ValidateRange(1, 10)][int]$Runs = 3,
    [string]$Label = 'startup-measured'
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path -LiteralPath $ResourceDirectory).Path
$output = Join-Path $root 'S2NE\out'
[IO.Directory]::CreateDirectory($output) | Out-Null
$saved = @{}
foreach ($name in @('S2NE_STARTUP_TRACE','SDL_VIDEODRIVER','SDL_AUDIODRIVER')) {
    $saved[$name] = [Environment]::GetEnvironmentVariable($name, 'Process')
}
try {
    $env:S2NE_STARTUP_TRACE = '1'
    $env:SDL_VIDEODRIVER = 'dummy'
    $env:SDL_AUDIODRIVER = 'dummy'
    for ($run = 1; $run -le $Runs; ++$run) {
        $log = Join-Path $output "$Label-$run.log"
        $clock = [Diagnostics.Stopwatch]::StartNew()
        $process = Start-Process (Join-Path $root $Executable) -WorkingDirectory $root -ArgumentList '--smoke-opening-right-skip','.' -PassThru -RedirectStandardError $log -RedirectStandardOutput (Join-Path $output "$Label-$run.stdout.log")
        $seen = @{}
        try {
            while (!$process.HasExited) {
                if ($clock.Elapsed.TotalSeconds -gt 90) { throw "Startup exceeded 90 seconds, PID=$($process.Id)" }
                $stream = [IO.FileStream]::new($log, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
                $reader = [IO.StreamReader]::new($stream)
                try { $text = $reader.ReadToEnd() } finally { $reader.Dispose() }
                foreach ($stage in @('window-renderer','opening-first-present','event-loop','first-input-dispatched')) {
                    if (!$seen.ContainsKey($stage) -and $text.Contains("Startup $stage ")) {
                        $seen[$stage] = [Math]::Round($clock.Elapsed.TotalMilliseconds, 2)
                    }
                }
                Start-Sleep -Milliseconds 5
            }
            $process.WaitForExit()
            if ($process.ExitCode -ne 0) { throw "Startup failed: $($process.ExitCode); see $log" }
            [pscustomobject]@{ Run = $run; PID = $process.Id; ObservedFromLaunchMs = $seen; ExitMs = [Math]::Round($clock.Elapsed.TotalMilliseconds, 2); ExitCode = $process.ExitCode } |
                ConvertTo-Json -Compress | Tee-Object -FilePath (Join-Path $output "$Label-$run.process.json")
        } finally {
            if (!$process.HasExited) { Stop-Process -Id $process.Id }
            $process.Dispose()
        }
    }
} finally {
    foreach ($name in $saved.Keys) { [Environment]::SetEnvironmentVariable($name, $saved[$name], 'Process') }
}
