@echo off
setlocal

rem Launcher for Rona Stage Mapping (Standalone Mode).
rem   run-stagemapping.cmd                 -> launch the standalone app
rem   run-stagemapping.cmd show.rsm        -> open a project file
rem   run-stagemapping.cmd test            -> run the test suite (rona-tests)
rem   run-stagemapping.cmd test "*rsm*"    -> run a filtered test

set "ROOT=%~dp0"
set "DEV_EXE=%ROOT%build\bin\64bit\rona-stage-mapping.exe"
set "REL_EXE=%ROOT%build-release\bin\64bit\rona-stage-mapping.exe"
set "DEV_TESTS=%ROOT%build\bin\64bit\rona-tests.exe"
set "REL_TESTS=%ROOT%build-release\bin\64bit\rona-tests.exe"

if /I "%~1"=="test" goto :tests

set "EXE=%DEV_EXE%"
if not exist "%DEV_EXE%" if exist "%REL_EXE%" set "EXE=%REL_EXE%"

if not exist "%EXE%" (
    echo.
    echo Rona Stage Mapping belum dibuild.
    echo Jalankan salah satu:
    echo   cmake --build build-release --target rona-stage-mapping
    echo   scripts\build.ps1
    echo.
    pause
    exit /b 1
)

if /I "%EXE%"=="%DEV_EXE%" set "RONA_CACHE_DIR=%ROOT%cache"

start "" "%EXE%" %*
exit /b 0

:tests
set "TESTS=%DEV_TESTS%"
if not exist "%DEV_TESTS%" if exist "%REL_TESTS%" set "TESTS=%REL_TESTS%"

if not exist "%TESTS%" (
    echo.
    echo rona-tests belum dibuild.
    echo Jalankan: scripts\test.ps1
    echo.
    exit /b 1
)

set "FILTER=%~2"
if "%FILTER%"=="" (
    "%TESTS%"
) else (
    "%TESTS%" "%FILTER%"
)
exit /b %ERRORLEVEL%
