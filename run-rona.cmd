@echo off
setlocal

rem Launcher: prefer the dev build when present, otherwise use the release build.
rem   build\          dev build output (scripts\build.ps1)
rem   build-release\  release build used for testing/packaging
rem   cache\          runtime cache for the dev build (proxies, decoded audio, logs)
set "ROOT=%~dp0"
set "DEV_EXE=%ROOT%build\bin\64bit\rona.exe"
set "REL_EXE=%ROOT%build-release\bin\64bit\rona.exe"
set "EXE=%DEV_EXE%"

if not exist "%DEV_EXE%" if exist "%REL_EXE%" set "EXE=%REL_EXE%"

if not exist "%EXE%" (
    echo.
    echo Rona belum dibuild.
    echo Jalankan scripts\build.ps1, atau build target release.
    echo.
    pause
    exit /b 1
)

if /I "%EXE%"=="%DEV_EXE%" set "RONA_CACHE_DIR=%ROOT%cache"

start "" "%EXE%" %*
exit /b 0
