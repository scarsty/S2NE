param([string]$ResourceDirectory = (Join-Path $PSScriptRoot '..\..'))
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path -LiteralPath $ResourceDirectory).Path
& python (Join-Path $PSScriptRoot 'pack_resources.py') $root
if ($LASTEXITCODE -ne 0) { Write-Error 'Merged DAT/PRG generation failed.' }
