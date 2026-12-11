@echo off
setlocal DisableDelayedExpansion
set "SOURCE=%~dp0..\json"
set "ROOT=%~dp0..\.."
if not "%~1"=="" set "ROOT=%~f1"

if not exist "%SOURCE%\stage-*.json" exit /b 1
if not exist "%SOURCE%\towns.json" exit /b 1
if not exist "%ROOT%\ne\stage\." mkdir "%ROOT%\ne\stage" || exit /b 1
copy /y "%SOURCE%\stage-*.json" "%ROOT%\ne\stage\" >nul || exit /b 1
copy /y "%SOURCE%\towns.json" "%ROOT%\ne\towns.json" >nul || exit /b 1
