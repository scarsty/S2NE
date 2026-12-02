param(
    [string]$ResourceDirectory = (Join-Path $PSScriptRoot '..\..'),
    [switch]$RebuildTextureArchive
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
$root = (Resolve-Path -LiteralPath $ResourceDirectory).Path
& (Join-Path $PSScriptRoot 'check-package-resources.ps1') -ResourceDirectory $root
$binary = Join-Path $root 'S2NE\out\x64\Release'
$archive = Join-Path $root 'S2NE-game-win64.zip'
$exe = Join-Path $binary 'S2NE.exe'
if (!(Test-Path -LiteralPath $exe)) { throw 'Build Release x64 before packaging.' }
& (Join-Path $PSScriptRoot 'publish-runtime.ps1') -BinaryDirectory $binary -ResourceDirectory $root
$entries = [ordered]@{}
foreach ($name in @(
    'S2NE.exe','SDL3.dll','SDL3_mixer.dll','SDL3_ttf.dll','libfluidsynth-3.dll','mpg123.dll',
    'freetype.dll','z.dll','bz2.dll','libpng16.dll','brotlidec.dll','brotlicommon.dll'
)) {
    $entries[$name] = Join-Path $binary $name
}
foreach ($name in Get-Content -LiteralPath (Join-Path $PSScriptRoot 'runtime-resources.txt')) {
    $entries[$name] = Join-Path $root $name
}
$entries['MP3/SUPERSP_A02.mp3'] = Join-Path $root 'MP3\SUPERSP_A02.mp3'
$entries['chinese.ttf'] = Join-Path $root 'chinese.ttf'
foreach ($file in Get-ChildItem -LiteralPath (Join-Path $root 'json') -File -Filter '*.json') {
    $entries["json/$($file.Name)"] = $file.FullName
}
foreach ($file in Get-ChildItem -LiteralPath (Join-Path $root 'cc') -File -Filter '*.txt') {
    $entries["cc/$($file.Name)"] = $file.FullName
}
$textureDirectory = Join-Path $root 'texture1'
$textureArchive = Join-Path $root 'texture.zip'
if ($RebuildTextureArchive -and (Test-Path -LiteralPath $textureDirectory -PathType Container))
{
    if (Test-Path -LiteralPath $textureArchive) { Remove-Item -LiteralPath $textureArchive -Force }
    $textureStream = [IO.File]::Open($textureArchive, [IO.FileMode]::CreateNew)
    $textureZip = [IO.Compression.ZipArchive]::new($textureStream, [IO.Compression.ZipArchiveMode]::Create)
    try {
        foreach ($file in Get-ChildItem -LiteralPath $textureDirectory -File -Recurse) {
            $relative = [IO.Path]::GetRelativePath($textureDirectory, $file.FullName).Replace('\', '/')
            $entry = $textureZip.CreateEntry($relative, [IO.Compression.CompressionLevel]::Optimal)
            $inputStream = [IO.File]::OpenRead($file.FullName)
            $outputStream = $entry.Open()
            try { $inputStream.CopyTo($outputStream) } finally { $inputStream.Dispose(); $outputStream.Dispose() }
        }
    } finally { $textureZip.Dispose(); $textureStream.Dispose() }
}
elseif (!(Test-Path -LiteralPath $textureArchive -PathType Leaf))
{
    throw "Missing texture archive: $textureArchive. Use -RebuildTextureArchive to create it from $textureDirectory."
}
$entries['texture.zip'] = $textureArchive
foreach ($group in @('opening', 'interbattle', 'worldmap', 'ending', 'ui', 'portraits', 'ground', 'objects', 'scenery', 'battle-backdrops', 'spells', 'units')) {
    if ((Test-Path -LiteralPath $textureDirectory -PathType Container) -and @(Get-ChildItem -LiteralPath (Join-Path $textureDirectory $group) -File -Recurse -ErrorAction SilentlyContinue).Count -eq 0) { throw "Texture group is empty: $group" }
}
$entries['SUPERSP.DAT'] = Join-Path $root 'SUPERSP.DAT'
$entries['SUPERSP.PRG'] = Join-Path $root 'SUPERSP.PRG'
foreach ($file in $entries.Values) { if (!(Test-Path -LiteralPath $file -PathType Leaf)) { throw "Missing package input: $file" } }
$temp = Join-Path ([IO.Path]::GetTempPath()) ("S2NE-game-win64-{0}.building" -f [guid]::NewGuid())
if (Test-Path -LiteralPath $temp) { Remove-Item -LiteralPath $temp -Force }
$stream = [IO.File]::Open($temp, [IO.FileMode]::CreateNew)
$zip = [IO.Compression.ZipArchive]::new($stream,[IO.Compression.ZipArchiveMode]::Create)
try {
    foreach ($name in $entries.Keys) {
        $file = $entries[$name]
        $entry = $zip.CreateEntry($name,[IO.Compression.CompressionLevel]::Optimal)
        $inputStream = [IO.File]::OpenRead($file)
        $outputStream = $entry.Open()
        try { $inputStream.CopyTo($outputStream) } finally { $inputStream.Dispose(); $outputStream.Dispose() }
    }
    $textFiles = [ordered]@{
        'run-game.cmd' = "@echo off`r`npushd `"%~dp0`"`r`nS2NE.exe %*`r`nset result=%errorlevel%`r`npopd`r`nexit /b %result%`r`n";
    }
    foreach ($name in $textFiles.Keys) {
        $writer = [IO.StreamWriter]::new($zip.CreateEntry($name).Open(),[Text.UTF8Encoding]::new($false))
        try { $writer.Write($textFiles[$name]) } finally { $writer.Dispose() }
    }
} catch { $zip.Dispose(); $stream.Dispose(); Remove-Item -LiteralPath $temp -Force -ErrorAction SilentlyContinue; throw }
finally { $zip.Dispose(); $stream.Dispose() }
$inspection = $null
try {
    $inspection = [IO.Compression.ZipFile]::OpenRead($temp)
    $datCount = @($inspection.Entries | Where-Object { $_.FullName -match '(?i)\.dat$' }).Count
    $prgCount = @($inspection.Entries | Where-Object { $_.FullName -match '(?i)\.prg$' }).Count
    $obsoleteCount = @($inspection.Entries | Where-Object { $_.FullName -match '(?i)\.cds$' }).Count
    $textureArchiveCount = @($inspection.Entries | Where-Object { $_.FullName -eq 'texture.zip' }).Count
    $dictionaryTextCount = @($inspection.Entries | Where-Object { $_.FullName -match '(?i)^cc/.+\.txt$' }).Count
}
catch {
    Remove-Item -LiteralPath $temp -Force -ErrorAction SilentlyContinue
    throw
}
finally {
    if ($inspection) { $inspection.Dispose() }
}
if ($datCount -ne 1 -or $prgCount -ne 1 -or $obsoleteCount -ne 0 -or $textureArchiveCount -ne 1 -or $dictionaryTextCount -ne 4) {
    Remove-Item -LiteralPath $temp -Force -ErrorAction SilentlyContinue
    throw 'Package must contain exactly one DAT and one PRG, no obsolete containers, texture metadata, and four cc dictionaries.'
}
try { & (Join-Path $PSScriptRoot 'check-package-resources.ps1') -ResourceDirectory $root -Archive $temp }
catch { Remove-Item -LiteralPath $temp -Force; throw }
Move-Item -LiteralPath $temp -Destination $archive -Force
Write-Host "Created $archive with $($entries.Count) runtime/resource files plus launcher."
