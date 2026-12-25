param(
    [string]$ResourceDirectory = (Join-Path $PSScriptRoot '..\..'),
    [switch]$RebuildTextureArchive
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path -LiteralPath $ResourceDirectory).Path
if ($RebuildTextureArchive) {
    $texture = Join-Path $root 'ne\texture1'
    if (!(Test-Path -LiteralPath $texture -PathType Container)) { throw "Missing texture source: $texture" }
    $textureArchive = Join-Path $root 'ne\texture.zip'
    if (Test-Path -LiteralPath $textureArchive) { Remove-Item -LiteralPath $textureArchive -Force }
    Push-Location $texture
    try {
        & (Join-Path $root '7z.exe') a -tzip $textureArchive '.\*'
        if ($LASTEXITCODE) { throw 'Texture archive creation failed.' }
    } finally { Pop-Location }
}
& (Join-Path $PSScriptRoot '..\script\publish-release.bat') $root
if ($LASTEXITCODE) { throw "7z package creation failed ($LASTEXITCODE)." }
