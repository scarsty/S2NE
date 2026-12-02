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
        if ($match.Groups[1].Value -notin $required) { throw "Resource used by $($file.Name) is missing from runtime-resources.txt: $($match.Groups[1].Value)" }
    }
}
foreach ($name in $required) {
    $path = Join-Path $root $name
    if (!(Test-Path -LiteralPath $path -PathType Leaf) -or (Get-Item -LiteralPath $path).Length -eq 0) { throw "Missing or empty package resource: $path" }
}
if ($Archive) {
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zip = [IO.Compression.ZipFile]::OpenRead($Archive)
    try {
        foreach ($name in $required) {
            $entries = @($zip.Entries | Where-Object { $_.FullName -ieq $name })
            if ($entries.Count -ne 1) { throw "Package must contain exactly one root resource: $name" }
            if ($entries[0].Length -ne (Get-Item -LiteralPath (Join-Path $root $name)).Length) { throw "Packaged resource size mismatch: $name" }
        }
    } finally { $zip.Dispose() }
}
Write-Host "Verified $($required.Count) required resources against source usage, inputs and requested archive."
