[CmdletBinding()]
param(
    [string]$Executable = "$PSScriptRoot\..\out\x64\Release\S2NE.exe",
    [string]$ResourceDirectory = "$PSScriptRoot\..\..\s1",
    [switch]$Preview,
    [switch]$MainOnly,
    [int]$OnlyBranch,
    [switch]$FirstChest,
    [switch]$BattleStartSave
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path -LiteralPath $ResourceDirectory).Path
$manifest = Get-Content -LiteralPath (Join-Path $root 'content.json') -Raw | ConvertFrom-Json
$stages = @{}
foreach ($id in $manifest.available_stages) {
    $stages[[int]$id] = (Get-Content -LiteralPath (Join-Path $root "stage\stage-$id.json") -Raw | ConvertFrom-Json).header
}
if (!$Preview -and $stages.Count -ne 52) { throw 'Expected all 52 S1 chapters' }
$tested = [Collections.Generic.HashSet[string]]::new()
$visited = [Collections.Generic.HashSet[int]]::new()

function Test-Route([int[]]$Branches, [bool]$Accept) {
    $branchLabel = $Branches -join ','
    $prompts = [Collections.Generic.HashSet[int]]::new()
    $folder = Join-Path ([IO.Path]::GetTempPath()) ('s2ne-s1-flow-' + [Guid]::NewGuid().ToString('N'))
    $reloadFolder = "$folder-reload"
    $info = [Diagnostics.ProcessStartInfo]::new()
    $info.FileName = (Resolve-Path -LiteralPath $Executable).Path
    $info.WorkingDirectory = Split-Path -Parent $root
    $info.Arguments = "--stdio `"$root`" --save-root `"$folder`" --headless-speed"
    $info.UseShellExecute = $false
    $info.RedirectStandardInput = $true
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $info.Environment['SDL_VIDEODRIVER'] = 'dummy'
    $info.Environment['SDL_AUDIODRIVER'] = 'dummy'
    $game = [Diagnostics.Process]::Start($info)
    $stderr = $game.StandardError.ReadToEndAsync()
    $script:sequence = 0
    function Send($request) {
        $script:sequence++
        $request.id = $script:sequence
        Write-Debug "Chapter $current #$script:sequence $($request.cmd)"
        $game.StandardInput.WriteLine(($request | ConvertTo-Json -Compress))
        $game.StandardInput.Flush()
        do {
            $line = $game.StandardOutput.ReadLineAsync()
            if (!$line.Wait(15000)) { throw "Timed out at chapter ${current}: $($request.cmd)" }
            if ($null -eq $line.Result) { throw "Game closed stdout during $($request.cmd)" }
        } while (!$line.Result.StartsWith('{'))
        $reply = $line.Result | ConvertFrom-Json
        if (!$reply.ok -or $reply.id -ne $script:sequence) { throw "Command $($request.cmd) at stage $current failed: $($line.Result)" }
        return $reply.state
    }
    $current = 0
    try {
        $null = Send @{cmd='new_game'}
        $state = Send @{cmd='setup_confirm'}
        if ($state.scene -eq 'new_game_movie') {
            $state = Send @{cmd='skip_opening'}
        }
        $expected = [int]$manifest.entry_stage
        $sawInterlude = $false
        $sawEnding = $false
        $route = [Collections.Generic.List[int]]::new()
        for ($step = 0; $step -lt 10000; ++$step) {
            if ($state.scene -eq 'title' -and !$state.stage) {
                if ($expected -ne 0) { throw "Returned to title instead of entering chapter $expected" }
                if (!$Preview -and (!$sawInterlude -or !$sawEnding -or $prompts.Count -ne $Branches.Count)) { throw 'Missing the S1 interlude, finale, or requested side-route prompt' }
                if ($sawEnding) { $null = $tested.Add('52->0') }
                Write-Output "PASS branches=$branchLabel accept=$Accept : $($route -join ' -> ') -> title"
                $null = Send @{cmd='quit'}
                if (!$game.WaitForExit(15000) -or $game.ExitCode -ne 0) { throw 'Game did not exit cleanly' }
                return
            }
            if ($state.stage -and $current -ne $state.stage) {
                if ($state.stage -ne $expected) { throw "Expected chapter $expected from $current; entered $($state.stage)" }
                if ($current) { $null = $tested.Add("$current->$expected") }
                $current = [int]$state.stage
                $null = $visited.Add($current)
                $route.Add($current)
                Write-Verbose "Entered chapter $current (branches=$branchLabel accept=$Accept)"
                $header = $stages[$current]
                $expected = [int]$header.next_stage
                if ($Preview -and $current -eq $manifest.preview_last_stage) { $expected = 0 }
                elseif ($current -in $Branches -and $Accept) { $expected = [int]$header.alternate_stage }
                $forced = $false
            }
            if ($state.blocker) { throw "Chapter $current blocked: $($state.blocker)" }
            if ($state.campaign_defeated) { throw "Chapter $current was unexpectedly defeated" }
            if ($state.s1_side_prompt) {
                if ($current -notin $Branches -or !$prompts.Add($current)) { throw "Unexpected side prompt at chapter $current" }
                $state = Send @{cmd='s1_side_choose'; accept=$Accept}
            }
            elseif ($state.ending) {
                if ($current -eq 35) { $sawInterlude = $true }
                elseif ($current -eq 52) {
                    if (!$sawEnding) {
                        $opening = if ($Accept) { 'S1 ending still=29 text=6' } else { 'S1 ending still=31 text=2' }
                        if ($state.ending.description -ne $opening) { throw "Wrong epilogue: $($state.ending.description)" }
                    }
                    $sawEnding = $true
                }
                else { throw "Unexpected ending presentation in chapter $current" }
                if ($state.ending.done) { $state = Send @{cmd='wait'; ms=32} }
                else { $state = Send @{cmd='ending_advance'} }
            }
            elseif ($state.modal -in 'growth','experience','learning') { $state = Send @{cmd='growth_confirm'} }
            elseif ($Preview -and !$expected -and $state.scene -eq 'setup') { $state = Send @{cmd='key'; key='Escape'} }
            elseif ($Preview -and !$expected -and $state.reward_report) { $state = Send @{cmd='wait'; ms=32} }
            elseif ($state.reward_report) { $state = Send @{cmd='rewards_confirm'} }
            elseif ($state.showing_objectives) { $state = Send @{cmd='objectives_confirm'} }
            elseif ($state.briefing) { $state = Send @{cmd='briefing_advance'} }
            elseif ($state.choosing -and !$state.dialogue_scrolling) {
                $index = if ($current -eq 52 -and $Accept) { 1 } else { 0 }
                $state = Send @{cmd='story_choose'; index=$index}
            }
            elseif ($state.dialogue -and $state.interaction.mode -eq 'input') {
                if ($state.text_revealing) { $state = Send @{cmd='dialogue_reveal'} }
                else { $state = Send @{cmd='dialogue_advance'} }
            }
            elseif ($FirstChest -and $state.scene -eq 'battle' -and !$state.battle_intro -and !$state.computer_actions -and !$state.input_locked) {
                $chest = @($state.item_cells | Where-Object { $_.x -eq 5 -and $_.y -eq 27 })
                if ($chest.Count -ne 1 -or $chest[0].item_candidates[0] -ne 1) { throw 'Original first chest is missing' }
                $before = $state.inventory[0]
                $actor = $state.units | Where-Object { $_.id -eq 1 -and !$_.hostile }
                if ($state.selected -ne $actor.index) { $state = Send @{cmd='select_unit'; index=$actor.index} }
                $state = Send @{cmd='command_select'; index=1}
                $state = Send @{cmd='move_select'; x=5; y=27}
                for ($wait = 0; $wait -lt 30 -and $state.inventory[0] -eq $before; ++$wait) { $state = Send @{cmd='wait'; ms=160} }
                if ($state.inventory[0] -ne ($before + 1) -or @($state.item_cells | Where-Object { $_.x -eq 5 -and $_.y -eq 27 }).Count) {
                    $actor = $state.units | Where-Object { $_.id -eq 1 -and !$_.hostile }
                    throw "Moving onto (5,27) did not collect item 1 exactly once; actor=$($actor.x),$($actor.y) state=$($state.battle_state) inventory=$($state.inventory[0])"
                }
                $null = Send @{cmd='key'; key='Return'}
                $state = Send @{cmd='wait'; ms=320}
                if ($state.inventory[0] -ne ($before + 1)) { throw 'The opened chest awarded its item again' }
                $null = Send @{cmd='save_checkpoint'; slot=1}
                $save = Join-Path $folder 's1\SAVE\UJ01.SAV'
                if (!(Test-Path -LiteralPath $save -PathType Leaf)) { throw 'Missing isolated chest checkpoint' }
                $null = Send @{cmd='quit'}
                if (!$game.WaitForExit(15000) -or $game.ExitCode -ne 0) { throw 'Game did not exit cleanly' }
                $game.Dispose()
                $info.Arguments = "--stdio `"$root`" --save-root `"$reloadFolder`" --headless-speed --load `"$save`""
                $game = [Diagnostics.Process]::Start($info)
                $stderr = $game.StandardError.ReadToEndAsync()
                $state = Send @{cmd='wait'; ms=320}
                if ($state.scene -ne 'battle' -or $state.inventory[0] -ne ($before + 1) -or @($state.item_cells | Where-Object { $_.x -eq 5 -and $_.y -eq 27 }).Count) {
                    throw 'Saved chest was not restored as already collected'
                }
                $null = Send @{cmd='quit'}
                if (!$game.WaitForExit(15000) -or $game.ExitCode -ne 0) { throw 'Game did not exit cleanly' }
                Write-Output 'PASS S1 stage 1: moving onto (5,27) awarded the original item once; the chest stayed collected after reload'
                return
            }
            elseif ($BattleStartSave -and $state.scene -eq 'battle' -and !$state.battle_intro -and !$state.computer_actions -and !$state.input_locked -and $state.battle_state -eq 0) {
                $save = Join-Path $folder 's1\SAVE\UJ52.SAV'
                $before = (Get-FileHash -LiteralPath $save).Hash
                if ($state.turn -ne 1) { throw 'Expected first player round' }
                $state = Send @{cmd='end_turn'}
                for ($i = 0; $i -lt 250 -and ($state.turn -lt 2 -or $state.battle_intro -or $state.computer_actions); ++$i) {
                    if ($state.modal -in 'growth','experience','learning') { $state = Send @{cmd='growth_confirm'} }
                    else { $state = Send @{cmd='wait'; ms=320} }
                }
                if ($state.turn -ne 2 -or $state.battle_intro -or $state.computer_actions) { throw 'Did not reach the second player round' }
                if ((Get-FileHash -LiteralPath $save).Hash -eq $before) { throw 'Slot 52 did not advance to round 2' }
                $backup = Join-Path $folder 's1\SAVE\UJ53.SAV'
                if ((Get-FileHash -LiteralPath $backup).Hash -ne $before) { throw 'Slot 53 did not preserve the previous autosave' }
                $null = Send @{cmd='quit'}
                if (!$game.WaitForExit(15000) -or $game.ExitCode -ne 0) { throw 'Game did not exit cleanly' }
                $game.Dispose()
                $info.Arguments = "--stdio `"$root`" --save-root `"$reloadFolder`" --headless-speed --load `"$backup`""
                $game = [Diagnostics.Process]::Start($info)
                $stderr = $game.StandardError.ReadToEndAsync()
                $state = Send @{cmd='wait'; ms=320}
                if ($state.scene -ne 'battle' -or $state.stage -ne $current -or $state.turn -ne 1) { throw 'Slot 53 did not restore the first round' }
                $null = Send @{cmd='quit'}
                if (!$game.WaitForExit(15000) -or $game.ExitCode -ne 0) { throw 'Reload did not exit cleanly' }
                Write-Output 'PASS S1 slot 52 advances each round; slot 53 preserves and reloads the previous autosave'
                return
            }
            elseif (!$forced -and $state.scene -eq 'battle' -and !$state.battle_intro -and !$state.computer_actions -and !$state.input_locked) {
                if ($state.battle_state -eq 1) { $state = Send @{cmd='key'; key='Escape'} }
                elseif ($state.battle_state -eq 0) {
                    $state = Send @{cmd='verify_s1_victory'; discover_side=($current -in $Branches)}
                    $forced = $true
                }
                else { throw "Unexpected battle state $($state.battle_state) at chapter $current" }
            }
            else {
                Write-Debug "Waiting: scene=$($state.scene) phase=$($state.prologue_phase) modal=$($state.modal) line=$($state.story_line) scrolling=$($state.dialogue_scrolling) mode=$($state.interaction.mode) battle=$($state.battle_state) locked=$($state.input_locked)"
                $state = Send @{cmd='wait'; ms=400}
            }
        }
        throw "Exceeded flow limit at chapter $current : $($state | ConvertTo-Json -Depth 4 -Compress)"
    } catch {
        if (!$game.HasExited) { Stop-Process -Id $game.Id }
        if ($stderr.Wait(3000)) { Write-Verbose $stderr.Result }
        throw
    } finally {
        if (!$game.HasExited) { Stop-Process -Id $game.Id; $game.WaitForExit() }
        $game.Dispose()
        foreach ($path in @($folder, $reloadFolder)) {
            if (Test-Path -LiteralPath $path) { Remove-Item -LiteralPath $path -Recurse }
        }
    }
}

if ($Preview -or $FirstChest -or $BattleStartSave) { Test-Route @() $false; return }
$branches = @($stages.Keys | Where-Object { $stages[$_].alternate_stage -gt 0 } | Sort-Object)
if ($branches.Count -eq 0) { throw 'No original S1 side routes found' }
if ($OnlyBranch) {
    if ($OnlyBranch -notin $branches) { throw "No original side route at chapter $OnlyBranch" }
    Test-Route $OnlyBranch $true
    return
}
Test-Route $branches[0] $false
if ($MainOnly) { return }
$alternateEntries = @($branches | Where-Object { $_ -eq 18 })
Test-Route @($branches | Where-Object { $_ -notin $alternateEntries }) $true
if ($alternateEntries.Count) { Test-Route $alternateEntries $true }
foreach ($id in $stages.Keys) {
    if (!$visited.Contains($id)) { throw "Unvisited original chapter $id" }
    foreach ($destination in @($stages[$id].next_stage, $stages[$id].alternate_stage) | Where-Object { $_ -gt 0 }) {
        if (!$tested.Contains("$id->$destination")) { throw "Unverified S1 transition $id->$destination" }
    }
}
Write-Output "PASS $($visited.Count) original chapters, $($tested.Count) transitions including ending; no battles fought"
