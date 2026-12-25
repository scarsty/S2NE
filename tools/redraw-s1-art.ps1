#Requires -Version 7.0
[CmdletBinding(SupportsShouldProcess)]
param(
    [ValidateSet('Pilot', 'ScenePilot', 'PortraitFix', 'All')][string]$Batch = 'Pilot',
    [string]$OutputDirectory = (Join-Path $PSScriptRoot '..\out\s1-art-redraw'),
    [string]$ImagegenCli = $env:S2NE_IMAGEGEN_CLI,
    [string]$Python = $env:S2NE_IMAGEGEN_PYTHON,
    [switch]$Plan,
    [switch]$Check
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..\..')).Path
$originals = Join-Path $root 'S2NE\analysis\content-imports\s1\media-original'
$output = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDirectory)
if ($output.TrimEnd('\') -ieq $root.TrimEnd('\') -or
    !$output.StartsWith((Join-Path $root 'S2NE\out\'), [StringComparison]::OrdinalIgnoreCase)) {
    throw 'OutputDirectory must be inside S2NE\out (never point it at the game or artbook).'
}

$style = @{
    portraits = @('ne\texture\portraits\20.png', 'dr\texture\portraits\0.png')
}
$sceneRules = 'Redraw the supplied image as a polished, hand-painted fantasy tactical RPG illustration. The source is the composition, not a loose inspiration. Preserve framing, camera angle and scale, all major shapes and their relative positions, foreground/background layers and negative space. Keep exactly the same figures and creatures in the same positions, sizes, poses and viewing directions; do not add, remove, replace or move any of them. A landscape with no figures must remain unpopulated: no extra people, animals, silhouettes, statues or faces hidden in scenery. Do not invent props or events. Improve only linework, color, material texture and lighting. Output landscape 4:3 without cropping away source elements.'
$prompts = @{
    opening = "$sceneRules Preserve the original starfield, planet arrangement, border ornament and existing title position; keep any silhouettes already visible in the title ornament, but add no people or creatures anywhere. Keep the original title spelling, or leave its existing position clear for typesetting if necessary. Do not render menu entries; keep their area dark and uncluttered."
    ending = "$sceneRules Preserve the same narrative moment and palette. Do not add captions, lettering, borders or watermarks."
    portraits = 'Repaint the entire single portrait in image 1; images 2 and 3 are style references only. Preserve silhouette, costume and colors, head angle, gaze, expression, apparent age and species. Preserve armor, face and clothing opacity. Use crisp fantasy RPG illustration and controlled painted shading. No new ornaments, no new characters, no crop, no lettering. Use a transparent exterior, or a uniform pure magenta exterior only if transparency is unavailable. No magenta fringe or holes inside the subject. Portrait aspect ratio 106:124.'
}
$portraitFixSubjects = [ordered]@{
    '80' = 'A gray tower with blue windows and red details on its base. Preserve the isometric view, silhouette, and proportions. This is a building, not a person or a robot.'
    '124' = 'A tiny, full-body hooded spirit in dark teal with orange and blue details above a translucent gray tapering whirlwind. Keep the whole spirit and whirlwind, their scale, and the empty space around them. Do not turn it into a close-up of a human face.'
    '134' = 'A vivid green, gelatinous slime mound with a rounded top and a broad, irregular base. Keep the simple silhouette and highlights. No face, limbs, humanoid anatomy, or additional creatures.'
    '138' = 'One brown scorpion shown whole, with two pincers, legs and the segmented tail curved upward. Preserve its orientation, pose and silhouette. No human features.'
    '200' = 'The green and orange multi-headed serpent creature shown in the source. Preserve the exact visible head count, pose, spacing and markings. No human, humanoid, or extra heads.'
}
$ids = if ($Batch -eq 'All') {
    [ordered]@{opening = @(19); ending = @(26..35); portraits = @(0..101 | ForEach-Object { $_ * 2 })}
} elseif ($Batch -eq 'PortraitFix') {
    [ordered]@{portraits = @($portraitFixSubjects.Keys)}
} elseif ($Batch -eq 'ScenePilot') {
    [ordered]@{opening = @(19); ending = @(34)}
} else {
    [ordered]@{opening = @(19); ending = @(34); portraits = @(0, 4, 12)}
}

$jobs = foreach ($group in $ids.Keys) {
    $references = @()
    if ($style.ContainsKey($group) -and $Batch -ne 'PortraitFix') {
        $references = @($style[$group] | ForEach-Object { (Resolve-Path -LiteralPath (Join-Path $root $_)).Path })
    }
    foreach ($id in $ids[$group]) {
        $relative = "$group\$id.png"
        $prompt = $prompts[$group]
        $outputGroup = if ($group -eq 'portraits') { 'raw' } else { 'scene-revision' }
        if ($Batch -eq 'PortraitFix') {
            $prompt = "Repaint only the subject of the supplied S1 image: $($portraitFixSubjects[$id]) Treat the source as the sole authority for subject, pose, colors and composition. Never substitute a reference character, a blue-haired hero, or any other subject. Add hand-painted linework, shading and material detail without redesigning the source. Preserve the whole visible subject. Keep interiors opaque and only the exterior transparent, or pure solid magenta if transparency is unavailable. No text or frame. Portrait aspect ratio 106:124."
            $outputGroup = 'portrait-revision'
        }
        [pscustomobject]@{
            Relative = $relative
            Original = (Resolve-Path -LiteralPath (Join-Path $originals $relative)).Path
            References = $references
            Prompt = $prompt
            Size = if ($group -eq 'portraits') { '848x992' } else { '1024x768' }
            Destination = Join-Path $output (Join-Path $outputGroup $relative)
        }
    }
}

if ($Plan) {
    $jobs | Select-Object Relative, Original, @{n='StyleReferences';e={$_.References -join '; '}}, Destination
    return
}

function Test-PngHeader([string]$Path) {
    if (!(Test-Path -LiteralPath $Path -PathType Leaf)) { return $false }
    $stream = [IO.File]::OpenRead($Path)
    try {
        $header = [byte[]]::new(24)
        return $stream.Length -ge 45 -and $stream.Read($header, 0, 24) -eq 24 -and
            [Convert]::ToHexString($header, 0, 16) -eq '89504E470D0A1A0A0000000D49484452'
    } finally { $stream.Dispose() }
}

function Get-ImagegenArguments($job, [string]$destination) {
    $arguments = @('edit', '--model', 'gpt-image-2', '--image', $job.Original)
    foreach ($reference in $job.References) { $arguments += @('--image', $reference) }
    $arguments += @('--prompt', $job.Prompt, '--size', $job.Size, '--quality', 'high', '--output-format', 'png', '--out', $destination)
    return $arguments
}

function Get-ImagegenRunner {
    if (!$ImagegenCli) {
        $ImagegenCli = Join-Path $HOME '.codex\skills\.system\imagegen\scripts\image_gen.py'
    }
    if (!(Test-Path -LiteralPath $ImagegenCli -PathType Leaf)) {
        throw 'Image CLI not found. Supply -ImagegenCli with the full path to image_gen.py.'
    }
    if (!$Python) {
        $candidates = @(
            (Join-Path $PSScriptRoot '..\out\s1-imagegen-venv\Scripts\python.exe'),
            (Join-Path $PSScriptRoot '..\.venv\Scripts\python.exe')
        )
        $Python = $candidates | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Select-Object -First 1
        if (!$Python) { $Python = 'python.exe' }
    }
    $cli = (Resolve-Path -LiteralPath $ImagegenCli).Path
    $runner = (Get-Command -Name $Python -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1).Source
    if (!$runner -or $runner -like '*\Microsoft\WindowsApps\python.exe') {
        throw 'No real Python interpreter found (the Windows Store alias is not Python). Supply -Python with the full path to a Python environment containing the openai package.'
    }
    if ($cli -eq (Join-Path $HOME '.codex\skills\.system\imagegen\scripts\image_gen.py')) {
        & $runner -c 'import openai' 2>$null
        if ($LASTEXITCODE -ne 0) {
            throw 'This Python environment cannot import openai. Install it in the selected environment with python -m pip install openai, or select another environment with -Python.'
        }
    }
    return @{Cli = $cli; Python = $runner}
}

if ($Check) {
    $config = Get-ImagegenRunner
    Write-Host "CLI: $($config.Cli)"
    Write-Host "Python: $($config.Python)"
    foreach ($job in $jobs) {
        $arguments = Get-ImagegenArguments $job $job.Destination
        & $config.Python $config.Cli @arguments --dry-run | Out-Null
        if ($LASTEXITCODE -ne 0) { throw "CLI dry run failed: $($job.Relative)" }
    }
    Write-Host "Offline CLI check passed for $($jobs.Count) images."
    return
}


function Get-ApiBaseUrl([string]$value) {
    $uri = $null
    if (![Uri]::TryCreate($value.Trim(), [UriKind]::Absolute, [ref]$uri) -or
        $uri.Scheme -notin 'http', 'https' -or !$uri.Host -or $uri.UserInfo -or $uri.Query -or $uri.Fragment) {
        throw 'OPENAI_BASE_URL must be an HTTP(S) API base URL without credentials, query or fragment.'
    }
    if ($uri.AbsolutePath.TrimEnd('/').EndsWith('/images/edits', [StringComparison]::OrdinalIgnoreCase)) {
        throw 'OPENAI_BASE_URL must be the API base URL, not the /images/edits endpoint.'
    }
    if ($uri.AbsolutePath -eq '/') { return ($uri.GetLeftPart([UriPartial]::Authority) + '/v1') }
    return $value.Trim()
}

$failed = [System.Collections.Generic.List[string]]::new()
$cliReady = $false
foreach ($job in $jobs) {
    if (Test-PngHeader $job.Destination) {
        Write-Host "Reuse: $($job.Relative)"
        continue
    }
    if (!$PSCmdlet.ShouldProcess($job.Destination, 'Generate GPT Image draft')) { continue }
    if (!$cliReady) {
        $config = Get-ImagegenRunner
        $cli = $config.Cli
        $runner = $config.Python
        $missing = @('OPENAI_API_KEY', 'OPENAI_BASE_URL' | Where-Object {
            ![Environment]::GetEnvironmentVariable($_, 'Process') -and ![Environment]::GetEnvironmentVariable($_, 'User')
        })
        if ($missing.Count) { throw "Missing API environment variables: $($missing -join ', ')." }
        $configuredBase = $env:OPENAI_BASE_URL
        if (!$configuredBase) { $configuredBase = [Environment]::GetEnvironmentVariable('OPENAI_BASE_URL', 'User') }
        $apiBase = Get-ApiBaseUrl $configuredBase
        if ($apiBase -ne $configuredBase.Trim()) { Write-Host 'Using /v1 for the configured API host root.' }
        $cliReady = $true
    }
    $folder = Split-Path -Parent $job.Destination
    $stage = Join-Path $folder ('.' + [Guid]::NewGuid().ToString('N') + '.png')
    try {
        New-Item -ItemType Directory -Path $folder -Force | Out-Null
        $arguments = Get-ImagegenArguments $job $stage
        Write-Host "Generate: $($job.Relative)"
        $previousBase = [Environment]::GetEnvironmentVariable('OPENAI_BASE_URL', 'Process')
        $addedKey = !$env:OPENAI_API_KEY
        try {
            if ($addedKey) { $env:OPENAI_API_KEY = [Environment]::GetEnvironmentVariable('OPENAI_API_KEY', 'User') }
            $env:OPENAI_BASE_URL = $apiBase
            $PSNativeCommandUseErrorActionPreference = $false
            $diagnostic = (& $runner $cli @arguments 2>&1 | Out-String)
            $exitCode = $LASTEXITCODE
        } finally {
            [Environment]::SetEnvironmentVariable('OPENAI_BASE_URL', $previousBase, 'Process')
            if ($addedKey) { [Environment]::SetEnvironmentVariable('OPENAI_API_KEY', $null, 'Process') }
        }
        if ($exitCode -ne 0) {
            $hint = switch -Regex ($diagnostic) {
                '\b401\b|AuthenticationError' { 'API authentication failed (401).'; break }
                '\b403\b|PermissionDeniedError' { 'API permission denied (403).'; break }
                '\b404\b|NotFoundError' { 'Image edit route or model not found (404).'; break }
                '\b429\b|RateLimitError' { 'API rate or quota limit reached (429).'; break }
                '\b400\b|BadRequestError|\b422\b|UnprocessableEntityError' { 'API rejected the image edit parameters (400/422).'; break }
                'APITimeoutError|APIConnectionError' { 'Could not connect to the image API or it timed out.'; break }
                default { "Image CLI exited with code $exitCode." }
            }
            throw $hint
        }
        if (!(Test-PngHeader $stage)) { throw 'Image CLI did not write a valid PNG.' }
        Move-Item -LiteralPath $stage -Destination $job.Destination -Force
    } catch {
        $failed.Add($job.Relative)
        $hint = $_.Exception.Message
        if ($hint -notmatch '^(API authentication failed|API permission denied|Image edit route or model not found|API rate or quota limit reached|API rejected the image edit parameters|Could not connect to the image API|Image CLI exited with code|Image CLI did not write a valid PNG)') {
            $hint = 'Could not start the image CLI or save its output.'
        }
        Write-Warning "Failed: $($job.Relative) - $hint"
    } finally {
        if (Test-Path -LiteralPath $stage -PathType Leaf) { Remove-Item -LiteralPath $stage -Force }
    }
}
if ($failed.Count) { throw "Retry failed drafts by rerunning the same command: $($failed -join ', ')" }
