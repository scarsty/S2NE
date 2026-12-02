param([string]$ResourceRoot=(Split-Path (Split-Path $PSScriptRoot -Parent) -Parent))
$ErrorActionPreference='Stop'
$pal=[IO.File]::ReadAllBytes((Join-Path $ResourceRoot 'SUPERSP.PAL'))
$dat=[IO.File]::ReadAllBytes((Join-Path $ResourceRoot 'cd\windows-disc1\SUPERSP\SUPERSP.DAT'))
$dest=Join-Path $ResourceRoot 'cd\recovered-intro'
$null=New-Item -ItemType Directory -Force $dest
foreach($index in 20,21){
    $p=808+8*(5+18+$index)
    $offset=[BitConverter]::ToUInt32($pal,$p)-8-$index
    $size=[BitConverter]::ToUInt32($pal,$p+4)-8-$index
    $bytes=New-Object byte[] $size
    [Array]::Copy($dat,$offset,$bytes,0,$size)
    $a=[BitConverter]::ToUInt32($bytes,0);$b=[BitConverter]::ToUInt32($bytes,80)
    [BitConverter]::GetBytes($b).CopyTo($bytes,0);[BitConverter]::GetBytes($a).CopyTo($bytes,80)
    $a=[BitConverter]::ToUInt16($bytes,6);$b=[BitConverter]::ToUInt16($bytes,14)
    [BitConverter]::GetBytes($b).CopyTo($bytes,6);[BitConverter]::GetBytes($a).CopyTo($bytes,14)
    foreach($pair in @(@(4,0x923),@(8,56),@(10,11),@(12,8))){
        [BitConverter]::GetBytes([uint16]([BitConverter]::ToUInt16($bytes,$pair[0])-$pair[1])).CopyTo($bytes,$pair[0])
    }
    $path=Join-Path $dest ("intro-{0}.flc" -f ($index-19))
    [IO.File]::WriteAllBytes($path,$bytes)
    Write-Output "$path width=$([BitConverter]::ToUInt16($bytes,8)) height=$([BitConverter]::ToUInt16($bytes,10)) frames=$([BitConverter]::ToUInt16($bytes,6))"
}
