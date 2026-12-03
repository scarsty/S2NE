@echo off
setlocal

set "ROOT=%~dp0..\..\"
if not "%~1"=="" set "ROOT=%~f1\"
pushd "%ROOT%" || exit /b 1
call "%ROOT%copy-json.bat"
set "RESULT=%ERRORLEVEL%"
popd
if not "%RESULT%"=="0" exit /b %RESULT%
set "SEVENZIP=%ROOT%7z.exe"
set "BINARY=%ROOT%S2NE\out\x64\Release"
for %%D in (%DATE%) do set "BUILD_DATE=%%D"
set "BUILD_DATE=%BUILD_DATE:/=-%"
set "BUILD_DATE=%BUILD_DATE: =_%"
set "BUILD_DATE=%BUILD_DATE::=-%"
if not defined BUILD_DATE exit /b 8
set "ARCHIVE=%ROOT%S2NE-game-win64-%BUILD_DATE%.7z"

if not exist "%SEVENZIP%" exit /b 2
if not exist "%BINARY%\S2NE.exe" exit /b 3
for %%F in (SDL3.dll SDL3_mixer.dll SDL3_ttf.dll libfluidsynth-3.dll mpg123.dll freetype.dll z.dll bz2.dll libpng16.dll brotlicommon.dll brotlidec.dll) do if not exist "%BINARY%\%%F" exit /b 4
set "TEXTURES=texture\"
if not exist "%ROOT%texture" set "TEXTURES=texture.zip"
if not exist "%ROOT%%TEXTURES%" exit /b 6
if not exist "%ROOT%cc\TSCharacters.txt" exit /b 7
if not exist "%ROOT%cc\TSPhrases.txt" exit /b 7
if not exist "%ROOT%cc\STCharacters.txt" exit /b 7
if not exist "%ROOT%cc\STPhrases.txt" exit /b 7

if exist "%ARCHIVE%" del /q "%ARCHIVE%"
pushd "%ROOT%"
"%SEVENZIP%" a -t7z "%ARCHIVE%" ^
 "%BINARY%\S2NE.exe" "%BINARY%\SDL3.dll" "%BINARY%\SDL3_mixer.dll" "%BINARY%\SDL3_ttf.dll" ^
 "%BINARY%\libfluidsynth-3.dll" "%BINARY%\mpg123.dll" "%BINARY%\freetype.dll" "%BINARY%\z.dll" ^
 "%BINARY%\bz2.dll" "%BINARY%\libpng16.dll" "%BINARY%\brotlicommon.dll" "%BINARY%\brotlidec.dll" ^
 @"%ROOT%S2NE\tools\runtime-resources.txt" ^
 cc\ %TEXTURES% json\ MP3\ dr\ -xr!SAVE -xr!conversion-report.json -xr!growth-source.json
set "RESULT=%ERRORLEVEL%"
popd
if not "%RESULT%"=="0" exit /b %RESULT%
"%SEVENZIP%" t "%ARCHIVE%"
if errorlevel 1 exit /b 8
exit /b %RESULT%
