param(
    [Parameter(Mandatory=$true)][string]$BinaryDirectory,
    [Parameter(Mandatory=$true)][string]$ResourceDirectory
)
$ErrorActionPreference = 'Stop'
$source = (Resolve-Path -LiteralPath $BinaryDirectory).Path
$destination = (Resolve-Path -LiteralPath $ResourceDirectory).Path
$files = @(
    'S2NE.exe',
    'SDL3.dll',
    'SDL3_mixer.dll',
    'SDL3_ttf.dll',
    'libfluidsynth-3.dll',
    'mpg123.dll',
    'freetype.dll',
    'z.dll',
    'bz2.dll',
    'libpng16.dll',
    'brotlidec.dll',
    'brotlicommon.dll'
)
foreach ($name in $files) {
    $file = Join-Path $source $name
    if (!(Test-Path -LiteralPath $file -PathType Leaf)) { throw "Missing runtime dependency: $file" }
    Copy-Item -LiteralPath $file -Destination (Join-Path $destination $name) -Force
}
$audioSource = Join-Path $PSScriptRoot '..\assets\audio'
$textureRoot = Join-Path $destination 'texture'
$textureArchive = Join-Path $destination 'texture.zip'
if (!(Test-Path -LiteralPath $textureRoot -PathType Container) -and !(Test-Path -LiteralPath $textureArchive -PathType Leaf)) { throw "Missing texture directory or archive: $textureRoot / $textureArchive" }
if (Test-Path -LiteralPath $textureRoot -PathType Container) { Write-Host "Using texture directory: $textureRoot" }
elseif (Test-Path -LiteralPath $textureArchive -PathType Leaf) { Write-Host "Using texture archive: $textureArchive" }
foreach ($group in @('opening', 'interbattle', 'worldmap', 'ending', 'ui', 'portraits', 'ground', 'objects', 'scenery', 'battle-backdrops', 'spells', 'units')) {
    $groupPath = Join-Path $textureRoot $group
    if (Test-Path -LiteralPath $textureArchive -PathType Leaf) { continue }
    if (!(Test-Path -LiteralPath $groupPath -PathType Container)) { throw "Missing texture group: $groupPath" }
}
$audioDestination = Join-Path $destination 'audio'
New-Item -ItemType Directory -Force -Path $audioDestination | Out-Null
foreach ($name in @('GeneralUser-GS.sf2', 'GeneralUser-GS-LICENSE.txt')) {
    Copy-Item -LiteralPath (Join-Path $audioSource $name) -Destination (Join-Path $audioDestination $name) -Force
}
Write-Host "Published game executable and runtime dependencies to $destination"
