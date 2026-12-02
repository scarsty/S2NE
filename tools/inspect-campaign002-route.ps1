param([Parameter(Mandatory=$true)][string]$Save)
$ErrorActionPreference='Stop'
$root=(Resolve-Path "$PSScriptRoot\..\..").Path
$run=Join-Path $root ('S2NE\out\campaign002-route-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $run|Out-Null
$i=[Diagnostics.ProcessStartInfo]::new()
$i.FileName=(Resolve-Path "$PSScriptRoot\..\out\verify-run002-graph\S2NE.exe").Path
$i.Arguments="--stdio `"$root`" --save-root `"$run\session`" --load `"$((Resolve-Path $Save).Path)`" --headless-speed"
$i.UseShellExecute=$false;$i.RedirectStandardInput=$true;$i.RedirectStandardOutput=$true;$i.RedirectStandardError=$true
$i.Environment['SDL_VIDEODRIVER']='dummy';$i.Environment['SDL_AUDIODRIVER']='dummy'
$p=[Diagnostics.Process]::Start($i);$errors=$p.StandardError.ReadToEndAsync();$seq=0
function Send($q){
    $script:seq++;$q.id=$script:seq;$p.StandardInput.WriteLine(($q|ConvertTo-Json -Compress));$p.StandardInput.Flush()
    $t=$p.StandardOutput.ReadLineAsync();if(!$t.Wait(180000)){throw 'Timeout; no replay'}
    $a=$t.Result|ConvertFrom-Json;if(!$a.ok){throw $a.error};return $a.state
}
try{
    foreach($occupied in @($false,$true)){
        $s=Send @{cmd='observe_movement_graph';index=0;occupied=$occupied}
        $name=if($occupied){'occupied'}else{'static'}
        $s|ConvertTo-Json -Depth 100 -Compress|Set-Content "$run\$name.json"
        $adj=@{};foreach($edge in $s.movement_graph){$k="$($edge[0]),$($edge[1])";if(!$adj.ContainsKey($k)){$adj[$k]=[Collections.Generic.List[object]]::new()};$adj[$k].Add($edge)}
        $start="$($s.units[0].x),$($s.units[0].y)";$dist=@{};$prev=@{};$dist[$start]=0
        $q=[Collections.Generic.PriorityQueue[string,int]]::new();$q.Enqueue($start,0)
        while($q.Count){$v=$q.Dequeue();foreach($edge in $adj[$v]){if(!$edge){continue};$to="$($edge[2]),$($edge[3])";$cost=$dist[$v]+$edge[4];if(!$dist.ContainsKey($to)-or$cost-lt$dist[$to]){$dist[$to]=$cost;$prev[$to]=$v;$q.Enqueue($to,$cost)}}}
        $end=$s.exit_cells|ForEach-Object{"$($_.x),$($_.y)"}|Where-Object{$dist.ContainsKey($_)}|Sort-Object{$dist[$_]}|Select-Object -First 1
        $route=@();if($end){$v=$end;while($v-ne$start){$route=@($v)+$route;$v=$prev[$v]};$route=@($start)+$route}
        $blockers=@($route|ForEach-Object{$cell=$_;$s.units|Where-Object{$_.hostile-and$_.present-and$_.hp-gt0-and"$($_.x),$($_.y)"-eq$cell}|Select-Object index,hp,x,y})
        $total=$null;if($end){$total=$dist[$end]}
        @{stage=$s.stage;turn=$s.turn;occupied=$occupied;cost=$total;route=$route;blockers=$blockers}|ConvertTo-Json -Depth 8|Set-Content "$run\$name-route.json"
        Write-Host "$name cost=$total route=$($route-join' -> ')"
        $blockers|Format-Table
    }
}finally{if(!$p.HasExited){$null=Send @{cmd='quit'};$p.WaitForExit(10000)|Out-Null};Write-Host "EVIDENCE=$run"}
