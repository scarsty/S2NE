param([Parameter(Mandatory=$true)][string[]]$Files)
$ErrorActionPreference = 'Stop'
$formatter = 'C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\Llvm\x64\bin\clang-format.exe'
if (!(Test-Path -LiteralPath $formatter)) { throw 'clang-format was not found. Add the installed LLVM bin directory to PATH.' }
foreach ($file in $Files) {
    $path = (Resolve-Path -LiteralPath $file).Path
    if ([IO.Path]::GetExtension($path) -notin @('.cpp','.h','.c','.cc')) { throw "Not a project C/C++ source file: $path" }
    & $formatter -i --style=file:C:\project\_clang-format $path
    if ($LASTEXITCODE -ne 0) { throw "clang-format failed: $path" }
    & $formatter --dry-run --Werror --style=file:C:\project\_clang-format $path
    if ($LASTEXITCODE -ne 0) { throw "clang-format validation failed: $path" }
}
