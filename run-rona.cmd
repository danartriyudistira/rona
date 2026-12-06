@echo off
setlocal

set "EXE=%USERPROFILE%\.cache\rona-build\bin\64bit\rona.exe"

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
