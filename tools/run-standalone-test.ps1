param(
    [Parameter(Mandatory)][string[]]$Name,
    [string[]]$TestArguments = @()
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
if (Get-ChildItem (Join-Path $root 'src'), (Join-Path $root 'tests') -Recurse -Filter *.hpp) {
    throw 'Project-owned headers must use .h; external include names are unchanged.'
}
$vs = 'C:\Program Files\Microsoft Visual Studio\18\Community'
$output = Join-Path $root 'out\header-boundary-tests'
New-Item -ItemType Directory -Force $output | Out-Null
Push-Location $root
try {
    & "$vs\MSBuild\Current\Bin\MSBuild.exe" S2NE.vcxproj /p:Configuration=Release /p:Platform=x64 /m /nologo /v:quiet
    if ($LASTEXITCODE) { throw 'Windows build failed' }
    $manifest = Get-Content (Join-Path $root 'cmake\implementation-sources.cmake')
    $sources = @($manifest | Select-String '/src/([^"/]+)"' | ForEach-Object { $_.Matches[0].Groups[1].Value })
    $sources += 'ZipFile2.cpp', 'filefunc.cpp'
    $objects = $sources | ForEach-Object { '"' + (Join-Path $root ('out\obj\x64\Release\' + [IO.Path]::ChangeExtension($_, '.obj'))) + '"' }
    $library = Join-Path $output 's2ne-implementations.lib'
    $environment = 'call "' + $vs + '\Common7\Tools\VsDevCmd.bat" -arch=x64 -host_arch=x64 >nul && '
    & $env:ComSpec /c ($environment + 'lib /nologo /OUT:"' + $library + '" ' + ($objects -join ' '))
    if ($LASTEXITCODE) { throw 'Implementation library creation failed' }
    foreach ($test in $Name) {
        if ($test -notmatch '^[a-zA-Z0-9_]+$') { throw 'Invalid test name' }
        $test = $test -replace '^(original_|native_)', ''
        if (!(Test-Path -LiteralPath (Join-Path $root "tests\$test.cpp"))) { throw "Unknown test: $test" }
        $exe = Join-Path $output ($test + '.exe')
        $support = 'tests\battle_menu_render_test.cpp tests\exit_route.cpp tests\smoke_exit.cpp tests\evacuation_smoke.cpp tests\shop_smoke.cpp tests\teleport_smoke.cpp tests\texture_experiment.cpp'
        if ($test -in @('app_options_test', 'unicode_paths_test')) { $support += ' src\app_options.cpp' }
        if ($test -in @('content_binary_test', 'selection_occlusion_test')) { $support += ' src\app_campaign.cpp' }
        $command = 'cl /nologo /std:c++latest /EHsc /utf-8 /bigobj /MD /O2 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /I D:\project\vcpkg\installed\x64-windows\include /I src tests\' + $test + '.cpp ' + $support + ' /Fo"' + $output + '\\" /Fe"' + $exe + '" /link "' + $library + '" /LIBPATH:D:\project\vcpkg\installed\x64-windows\lib SDL3.lib SDL3_ttf.lib SDL3_mixer.lib'
        & $env:ComSpec /c ($environment + $command)
        if ($LASTEXITCODE) { throw "Compilation failed: $test" }
        $installation = Split-Path $root -Parent
        $content = Join-Path $installation 'ne'
        if (!(Test-Path -LiteralPath (Join-Path $content 'SUPERSP.PAL') -PathType Leaf)) { $content = $installation }
        Push-Location $content
        try {
            $env:SDL_VIDEODRIVER = 'dummy'
            $env:SDL_AUDIODRIVER = 'dummy'
            $env:PATH = $installation + ';' + $env:PATH
            & $exe @TestArguments
            if ($LASTEXITCODE) { throw "Test failed: $test ($LASTEXITCODE)" }
        } finally { Pop-Location }
    }
} finally { Pop-Location }
