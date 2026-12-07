param(
    [string]$ResourceDirectory = (Join-Path $PSScriptRoot '..\..'),
    [string]$Archive
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path -LiteralPath $ResourceDirectory).Path
$required = @(Get-Content -LiteralPath (Join-Path $PSScriptRoot 'runtime-resources.txt') | Where-Object { $_.Trim() })
foreach ($file in Get-ChildItem -LiteralPath (Join-Path $PSScriptRoot '..\src') -File | Where-Object { $_.Extension -in '.cpp', '.h' }) {
    $source = [IO.File]::ReadAllText($file.FullName)
    foreach ($match in [regex]::Matches($source, '"([A-Z][A-Z0-9_]*\.(?:BIN|PAL|CEL|PRG|CFG|DAT)|chinese\.ttf)"')) {
        if ($match.Groups[1].Value -in @('SUPER2.PAL', 'SUPER2.BIN', 'SUPER2.CEL', 'SUPER2.PRG', 'SUPER2.DAT')) { continue }
        if ($match.Groups[1].Value -eq 'SCRIPT_EFFECTS.BIN') { continue }
        if ($match.Groups[1].Value -notin $required) { throw "Resource used by $($file.Name) is missing from runtime-resources.txt: $($match.Groups[1].Value)" }
    }
}
foreach ($name in $required) {
    $path = Join-Path $root $name
    if (!(Test-Path -LiteralPath $path -PathType Leaf) -or (Get-Item -LiteralPath $path).Length -eq 0) { throw "Missing or empty package resource: $path" }
}
$contentRoot = Join-Path $root 'dr'
$contentFiles = @()
if (Test-Path -LiteralPath $contentRoot -PathType Container) {
    foreach ($name in @('content.json', 'SUPERSP.PAL', 'SUPERSP.BIN', 'SUPERSP.CEL', 'SUPERSP.DAT', 'SUPERSP.PRG', 'ITEMSP.BIN', 'KINDSP.BIN', 'SCRIPT_EFFECTS.BIN')) {
        $path = Join-Path $contentRoot $name
        if (!(Test-Path -LiteralPath $path -PathType Leaf) -or (Get-Item -LiteralPath $path).Length -eq 0) { throw "Missing or empty DR resource: $path" }
    }
    $endingFiles = @('roles.json', 'story.bin', '121.png') + @(11..15 | ForEach-Object { "movie-$_.flc" })
    foreach ($name in $endingFiles) {
        $path = Join-Path $contentRoot "texture\ending\$name"
        if (!(Test-Path -LiteralPath $path -PathType Leaf) -or (Get-Item -LiteralPath $path).Length -eq 0) { throw "Missing or empty DR ending resource: $path" }
    }
    $manifest = Get-Content -LiteralPath (Join-Path $contentRoot 'content.json') -Raw | ConvertFrom-Json
    foreach ($id in $manifest.available_stages) {
        $path = Join-Path $contentRoot "stages\stage-$id.json"
        if (!(Test-Path -LiteralPath $path -PathType Leaf) -or (Get-Item -LiteralPath $path).Length -eq 0) { throw "Missing or empty DR stage JSON: $path" }
    }
    $contentFiles = @(Get-ChildItem -LiteralPath $contentRoot -File -Recurse | Where-Object {
        $relative = $_.FullName.Substring($contentRoot.Length + 1).Replace('\', '/')
        $relative -notmatch '^(?i:SAVE)/' -and $relative -notin @('conversion-report.json', 'growth-source.json', 'SUPERSP.CFG')
    })
}
if ($Archive) {
    if ([IO.Path]::GetExtension($Archive) -ieq '.7z') {
        $sevenZip = Join-Path $root '7z.exe'
        $listing = & $sevenZip l -slt -ba -- $Archive
        if ($LASTEXITCODE) { throw 'Cannot inspect 7z archive.' }
        $archiveEntries = @{}
        $entryPath = $null
        foreach ($line in $listing) {
            if ($line.StartsWith('Path = ')) { $entryPath = $line.Substring(7).Replace('\', '/') }
            elseif ($line.StartsWith('Size = ') -and $null -ne $entryPath) {
                if ($archiveEntries.ContainsKey($entryPath)) { throw "Duplicate archive path: $entryPath" }
                $archiveEntries[$entryPath] = [long]$line.Substring(7)
            }
        }
        foreach ($name in $required) {
            if (!$archiveEntries.ContainsKey($name) -or $archiveEntries[$name] -ne (Get-Item -LiteralPath (Join-Path $root $name)).Length) { throw "Missing or mismatched root resource: $name" }
        }
        foreach ($file in $contentFiles) {
            $name = 'dr/' + $file.FullName.Substring($contentRoot.Length + 1).Replace('\', '/')
            if (!$archiveEntries.ContainsKey($name) -or $archiveEntries[$name] -ne $file.Length) { throw "Missing or mismatched DR resource: $name" }
        }
        if (@($archiveEntries.Keys | Where-Object { $_ -match '^(?i:dr/SAVE)/' }).Count) { throw 'Package must not contain DR user saves.' }
        Write-Host "Verified 7z archive root and DR resources."
        return
    }
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zip = [IO.Compression.ZipFile]::OpenRead($Archive)
    try {
        foreach ($name in $required) {
            $entries = @($zip.Entries | Where-Object { $_.FullName -ieq $name })
            if ($entries.Count -ne 1) { throw "Package must contain exactly one root resource: $name" }
            if ($entries[0].Length -ne (Get-Item -LiteralPath (Join-Path $root $name)).Length) { throw "Packaged resource size mismatch: $name" }
        }
        foreach ($file in $contentFiles) {
            $name = 'dr/' + $file.FullName.Substring($contentRoot.Length + 1).Replace('\', '/')
            $entries = @($zip.Entries | Where-Object { $_.FullName.Replace('\', '/') -ieq $name })
            if ($entries.Count -ne 1 -or $entries[0].Length -ne $file.Length) { throw "Missing or mismatched DR package resource: $name" }
        }
        if (@($zip.Entries | Where-Object { $_.FullName.Replace('\', '/') -match '^(?i:dr/SAVE)/' }).Count) { throw 'Package must not contain DR user saves.' }
    } finally { $zip.Dispose() }
}
Write-Host "Verified $($required.Count) required resources against source usage, inputs and requested archive."
