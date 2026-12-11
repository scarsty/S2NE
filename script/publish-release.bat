@echo off
setlocal DisableDelayedExpansion

set "ROOT=%~dp0..\..\"
if not "%~1"=="" set "ROOT=%~f1\"
set "TOOLS=%~dp0..\tools"
set "SEVENZIP=%ROOT%7z.exe"
set "BINARY=%~dp0..\out\x64\Release"
set "BUILD_DATE="
for /f %%D in ('powershell.exe -NoProfile -Command "Get-Date -Format yyyyMMdd"') do set "BUILD_DATE=%%D"
if not defined BUILD_DATE exit /b 8
set "ARCHIVE=%ROOT%S2NE-game-win64-%BUILD_DATE%.7z"

if not exist "%SEVENZIP%" exit /b 2
if not exist "%BINARY%\S2NE.exe" exit /b 3
for %%F in (SDL3.dll SDL3_mixer.dll SDL3_ttf.dll libfluidsynth-3.dll mpg123.dll freetype.dll z.dll bz2.dll libpng16.dll brotlicommon.dll brotlidec.dll) do if not exist "%BINARY%\%%F" exit /b 4
call "%~dp0copy-json.bat" "%ROOT%." || exit /b 1
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%TOOLS%\check-package-resources.ps1" -ResourceDirectory "%ROOT%." || exit /b 6

pushd "%ROOT%" || exit /b 1
set "ANDROID_FILES="
if exist "S2NE-android-release.apk" if exist "readme-apk.txt" set "ANDROID_FILES=S2NE-android-release.apk readme-apk.txt"
if exist "%ARCHIVE%" del /q "%ARCHIVE%"
if exist "%ARCHIVE%" (
    popd
    exit /b 8
)
"%SEVENZIP%" a -t7z "%ARCHIVE%" ^
 "%BINARY%\S2NE.exe" "%BINARY%\SDL3.dll" "%BINARY%\SDL3_mixer.dll" "%BINARY%\SDL3_ttf.dll" ^
 "%BINARY%\libfluidsynth-3.dll" "%BINARY%\mpg123.dll" "%BINARY%\freetype.dll" "%BINARY%\z.dll" ^
 "%BINARY%\bz2.dll" "%BINARY%\libpng16.dll" "%BINARY%\brotlicommon.dll" "%BINARY%\brotlidec.dll" ^
 ne\ dr\ s1\ chinese.ttf cc\TSCharacters.txt cc\TSPhrases.txt cc\STCharacters.txt cc\STPhrases.txt ^
 audio\GeneralUser-GS.sf2 audio\GeneralUser-GS-LICENSE.txt %ANDROID_FILES% ^
 -xr!SAVE -xr!*.s2ne-backup -x!ne\texture1
set "RESULT=%ERRORLEVEL%"
popd
if not "%RESULT%"=="0" exit /b %RESULT%
"%SEVENZIP%" t "%ARCHIVE%" || exit /b 8
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%TOOLS%\check-package-resources.ps1" -ResourceDirectory "%ROOT%." -Archive "%ARCHIVE%" || exit /b 8
exit /b 0
