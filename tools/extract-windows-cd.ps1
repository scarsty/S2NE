param([Parameter(Mandatory)][string]$Image,[Parameter(Mandatory)][string]$Destination)
$ErrorActionPreference='Stop'
$stream=[IO.File]::OpenRead((Resolve-Path -LiteralPath $Image))
function Read-Logical([long]$offset,[int]$count) {
    $result=New-Object byte[] $count
    $done=0
    while($done -lt $count){
        $sector=[long][Math]::Floor($offset/2048)
        $within=[int]($offset%2048)
        $take=[Math]::Min(2048-$within,$count-$done)
        $null=$stream.Seek($sector*2352+16+$within,[IO.SeekOrigin]::Begin)
        $got=$stream.Read($result,$done,$take)
        if($got -ne $take){throw 'Truncated MDF sector'}
        $offset+=$take; $done+=$take
    }
    return ,$result
}
function Walk([uint32]$extent,[uint32]$size,[string]$relative) {
    if($size -gt 16777216){throw 'Invalid directory size'}
    $data=Read-Logical ([long]$extent*2048) $size
    $pos=0
    while($pos -lt $data.Length){
        $length=[int]$data[$pos]
        if(!$length){$pos=([int][Math]::Floor($pos/2048)+1)*2048;continue}
        if($length -lt 34 -or $pos+$length -gt $data.Length){throw 'Invalid directory record'}
        $nameLength=$data[$pos+32]
        if($nameLength+33 -gt $length){throw 'Invalid ISO filename'}
        $name=[Text.Encoding]::ASCII.GetString($data,$pos+33,$nameLength)
        $lba=[BitConverter]::ToUInt32($data,$pos+2)
        $bytes=[BitConverter]::ToUInt32($data,$pos+10)
        $flags=$data[$pos+25]
        $pos+=$length
        if($nameLength -eq 1 -and [int][char]$name[0] -le 1){continue}
        $name=$name -replace ';[0-9]+$',''
        if($name -match '[\\/:]' -or $name -eq '..'){throw 'Unsafe ISO path'}
        $path=if($relative){Join-Path $relative $name}else{$name}
        if($flags -band 2){Walk $lba $bytes $path}
        elseif($name -match '^SUPERSP\.(DAT|PRG)$' -or $name -eq 'DISK.ID'){
            $target=Join-Path $Destination $path
            $null=New-Item -ItemType Directory -Force (Split-Path $target -Parent)
            $out=[IO.File]::Create($target)
            try {
                [long]$offset=[long]$lba*2048
                [long]$remaining=$bytes
                while($remaining -gt 0){
                    $take=[int][Math]::Min(1048576,$remaining)
                    $block=Read-Logical $offset $take
                    $out.Write($block,0,$block.Length)
                    $offset+=$take;$remaining-=$take
                }
            } finally {$out.Dispose()}
            Write-Output "$path size=$bytes"
        }
    }
}
try {
    $pvd=Read-Logical 32768 2048
    if([Text.Encoding]::ASCII.GetString($pvd,1,5) -ne 'CD001'){throw 'Unsupported MDF layout'}
    Walk ([BitConverter]::ToUInt32($pvd,158)) ([BitConverter]::ToUInt32($pvd,166)) ''
} finally {$stream.Dispose()}
