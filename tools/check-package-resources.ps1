param(
    [string]$ResourceDirectory = (Join-Path $PSScriptRoot '..\..'),
    [string]$Archive
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path -LiteralPath $ResourceDirectory).Path
$required = @(Get-Content -LiteralPath (Join-Path $PSScriptRoot 'runtime-resources.txt') | Where-Object { $_.Trim() })
$drRequired = @('content.json', 'SUPERSP.PAL', 'SUPERSP.BIN', 'SUPERSP.CEL', 'SUPERSP.DAT', 'SUPERSP.PRG', 'ITEMSP.BIN', 'KINDSP.BIN', 'SCRIPT_EFFECTS.BIN')
$knownNames = @($required | ForEach-Object { Split-Path -Leaf $_ }) + $drRequired
foreach ($file in Get-ChildItem -LiteralPath (Join-Path $PSScriptRoot '..\src') -File | Where-Object { $_.Extension -in '.cpp', '.h' }) {
    $source = [IO.File]::ReadAllText($file.FullName)
    foreach ($match in [regex]::Matches($source, '"([A-Z][A-Z0-9_]*\.(?:BIN|PAL|CEL|PRG|CFG|DAT)|chinese\.ttf)"')) {
        $name = $match.Groups[1].Value
        if ($name -in @('SUPER2.PAL', 'SUPER2.BIN', 'SUPER2.CEL', 'SUPER2.PRG', 'SUPER2.DAT')) { continue }
        if ($name -notin $knownNames) { throw "Resource used by $($file.Name) is missing from package requirements: $name" }
    }
}

function Test-Excluded([string]$Name) {
    return $Name -match '(?i)(^|/)SAVE(/|$)|(^|/)[^/]+\.s2ne-backup$|^ne/texture1(/|$)'
}

$endingFiles = @('roles.json', 'story.bin', '121.png') + @(11..15 | ForEach-Object { "movie-$_.flc" })
$drRequired += @($endingFiles | ForEach-Object { "texture/ending/$_" })
$required += @($drRequired | ForEach-Object { "dr/$_" })
$authoredStages = @(Get-ChildItem -LiteralPath (Join-Path $PSScriptRoot '..\json') -Filter 'stage-*.json' -File)
$required += @($authoredStages | ForEach-Object { "ne/stage/$($_.Name)" })
if (!(Test-Path -LiteralPath (Join-Path $root 'ne\texture') -PathType Container)) {
    $required += 'ne/texture.zip'
}

$manifest = Get-Content -LiteralPath (Join-Path $root 'dr\content.json') -Raw | ConvertFrom-Json
if (!$manifest.available_stages) { throw 'DR content.json must list available_stages.' }
foreach ($id in $manifest.available_stages) {
    if ("$id" -notmatch '^[1-9][0-9]*$') { throw "Invalid DR stage ID: $id" }
    $required += "dr/stage/stage-$id.json"
}

$s1Required = @('content.json', 'SUPERSP.PAL', 'SUPERSP.BIN', 'SUPERSP.CEL', 'SUPERSP.DAT', 'SUPERSP.PRG', 'SUPERSP.CFG',
    'ITEMHLSP.BIN', 'ITEMSP.BIN', 'KINDSP.BIN', 'portraits.bin', 'portraits.pal', 'texture/opening/19.png',
    'texture/ending/story.bin', 'texture/ending/movie-1.flc')
$s1 = Get-Content -LiteralPath (Join-Path $root 's1\content.json') -Raw | ConvertFrom-Json
if ($s1.name -ne 'S1' -or !$s1.available_stages -or $s1.entry_stage -notin $s1.available_stages) {
    throw 'S1 content.json must identify S1 and list its entry in available_stages.'
}
foreach ($id in $s1.available_stages) {
    if ("$id" -notmatch '^(?:[1-9]|[1-4][0-9]|5[0-2])$') { throw "Invalid S1 stage ID: $id" }
    $s1Required += "stage/stage-$id.json"
}
$s1Required += @(1..24 | ForEach-Object { "music/$_.mid" })
$s1Required += @(2..24 | ForEach-Object { 'MP3/SUPERSP_A{0:D2}.mp3' -f $_ })
$s1Required += @(0..101 | ForEach-Object { "texture/portraits/$($_ * 2).png" })
$s1Required += @(26..35 | ForEach-Object { "texture/ending/$_.png" })
if (52 -in $s1.available_stages) {
    $s1Required += @(1..10 | ForEach-Object { "texture/ending/cast-$_.png" })
}
$s1Required += @(1..2 | ForEach-Object { "texture/cutscene/movie-$_.flc" })
$required += @($s1Required | ForEach-Object { "s1/$_" })

function Assert-PackageFile([string]$Name) {
    $path = Join-Path $root $Name
    if (!(Test-Path -LiteralPath $path -PathType Leaf) -or (Get-Item -LiteralPath $path).Length -eq 0) {
        throw "Missing or empty package resource: $path"
    }
}
foreach ($name in $required) { Assert-PackageFile $name }

if ($Archive) {
    $expected = @{}
    foreach ($name in $required) { $expected[$name] = (Get-Item -LiteralPath (Join-Path $root $name)).Length }
    foreach ($game in @('ne', 'dr', 's1')) {
        foreach ($file in Get-ChildItem -LiteralPath (Join-Path $root $game) -File -Recurse -Force) {
            $name = $file.FullName.Substring($root.TrimEnd('\', '/').Length + 1).Replace('\', '/')
            if (!(Test-Excluded $name)) { $expected[$name] = $file.Length }
        }
    }

    $archiveEntries = @{}
    function Add-ArchiveEntry([string]$Name, [long]$Length) {
        $name = $Name.Replace('\', '/').TrimEnd('/')
        if ($archiveEntries.ContainsKey($name)) { throw "Duplicate archive path: $name" }
        if ((Test-Excluded $name) -or $name -match '^(?i:json|stages|stage|texture|MP3)(/|$)' -or
                ('ne/' + $name) -in $required -or $name -match '^(?i:ne|dr|s1)/stage/.*[/\\]') {
            throw "Unexpected package path: $name"
        }
        $archiveEntries[$name] = $Length
    }
    if ([IO.Path]::GetExtension($Archive) -ieq '.7z') {
        $listing = & (Join-Path $root '7z.exe') l -slt -ba -- $Archive
        if ($LASTEXITCODE) { throw 'Cannot inspect 7z archive.' }
        $entryPath = $null
        foreach ($line in $listing) {
            if ($line.StartsWith('Path = ')) { $entryPath = $line.Substring(7) }
            elseif ($line.StartsWith('Size = ') -and $null -ne $entryPath) {
                Add-ArchiveEntry $entryPath ([long]$line.Substring(7))
                $entryPath = $null
            }
        }
    } else {
        Add-Type -AssemblyName System.IO.Compression.FileSystem
        $zip = [IO.Compression.ZipFile]::OpenRead($Archive)
        try {
            foreach ($entry in $zip.Entries) { Add-ArchiveEntry $entry.FullName $entry.Length }
        } finally { $zip.Dispose() }
    }
    foreach ($name in $expected.Keys) {
        if (!$archiveEntries.ContainsKey($name) -or $archiveEntries[$name] -ne $expected[$name]) {
            throw "Missing or mismatched package resource: $name"
        }
    }
}
Write-Host "Verified $($required.Count) required canonical resources against source usage, inputs and requested archive."
