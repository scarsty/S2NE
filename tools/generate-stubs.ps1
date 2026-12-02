param([string]$Root = (Split-Path $PSScriptRoot -Parent))
$ErrorActionPreference = 'Stop'
$rows = @(Import-Csv (Join-Path $Root 'analysis\wsupersp-functions.tsv') -Delimiter "`t")
$seen = @{}
$header = [Text.StringBuilder]::new()
$source = [Text.StringBuilder]::new()
$null = $header.AppendLine('#pragma once')
$null = $header.AppendLine('#include "../stub_runtime.h"')
$null = $header.AppendLine('namespace s2ne {')
$null = $source.AppendLine('#include "functions.h"')
$null = $source.AppendLine('namespace s2ne {')
foreach ($row in $rows) {
    $addr = $row.address
    if ($addr -notmatch '^[0-9A-F]{8}$' -or $seen.ContainsKey($addr)) { throw "Invalid or duplicate address: $addr" }
    $seen[$addr] = $true
    $symbol = "fn_$addr"
    $null = $header.AppendLine("void $symbol(X86Context& context);")
    $null = $source.AppendLine("void $symbol(X86Context&) { unimplemented_function(0x${addr}u); }")
}
$null = $header.AppendLine('}')
$null = $source.AppendLine('const FunctionRecord functions[] = {')
foreach ($row in $rows) {
    $name = $row.original_name.Replace('\','\\').Replace('"','\"')
    $null = $source.AppendLine(('    {{0x{0}u, 0x{1}u, 0x{2}u, "{3}", &s2ne::fn_{0}}},' -f $row.address,$row.end_address,$row.flags,$name))
}
$null = $source.AppendLine('};')
$null = $source.AppendLine('const std::size_t function_count = sizeof(functions) / sizeof(functions[0]);')
$null = $source.AppendLine('}')
$encoding = [Text.UTF8Encoding]::new($false)
[IO.File]::WriteAllText((Join-Path $Root 'src\generated\functions.h'), $header.ToString(), $encoding)
[IO.File]::WriteAllText((Join-Path $Root 'src\generated\functions.cpp'), $source.ToString(), $encoding)
Write-Output "Generated $($rows.Count) stubs."
