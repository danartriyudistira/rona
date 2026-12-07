@echo off
setlocal

rem Dev launcher. Everything stays inside the project folder:
rem   build\   build output (scripts\build.ps1)
rem   cache\   runtime cache: proxies, decoded audio, logs
set "ROOT=%~dp0"
set "EXE=%ROOT%build\bin\64bit\rona.exe"
set "RONA_CACHE_DIR=%ROOT%cache"

if not exist "%EXE%" (
    echo.
    echo Rona belum dibuild.
    echo Jalankan dulu:  scripts\build.ps1
    echo.
    pause
    exit /b 1
)

start "" "%EXE%" %*
exit /b 0
