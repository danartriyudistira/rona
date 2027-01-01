@echo off
setlocal

rem Launcher for Rona Display (Standalone Mode).
rem   run-stagemapping.cmd                 -> launch the standalone app
rem   run-stagemapping.cmd show.rsm        -> open a project file
rem   run-stagemapping.cmd test            -> run the test suite (rona-tests)
rem   run-stagemapping.cmd test "*rsm*"    -> run a filtered test
rem
rem The standalone binary is rona-display.exe (rebranded from
rem rona-stage-mapping.exe). Both file names are accepted so older build trees
rem still launch. The CMake target remains "rona-stage-mapping".

set "ROOT=%~dp0"
set "DEV_DIR=%ROOT%build\bin\64bit"
set "REL_DIR=%ROOT%build-release\bin\64bit"
set "DEV_TESTS=%ROOT%build\bin\64bit\rona-tests.exe"
set "REL_TESTS=%ROOT%build-release\bin\64bit\rona-tests.exe"

if /I "%~1"=="test" goto :tests

set "EXE="
set "IS_DEV="
if exist "%DEV_DIR%\rona-display.exe" (
    set "EXE=%DEV_DIR%\rona-display.exe"
    set "IS_DEV=1"
)
if not defined EXE if exist "%REL_DIR%\rona-display.exe" set "EXE=%REL_DIR%\rona-display.exe"
if not defined EXE if exist "%DEV_DIR%\rona-stage-mapping.exe" (
    set "EXE=%DEV_DIR%\rona-stage-mapping.exe"
    set "IS_DEV=1"
)
if not defined EXE if exist "%REL_DIR%\rona-stage-mapping.exe" set "EXE=%REL_DIR%\rona-stage-mapping.exe"

if not defined EXE (
    echo.
    echo Rona Display belum dibuild.
    echo Jalankan salah satu:
    echo   cmake --build build-release --target rona-stage-mapping
    echo   scripts\build.ps1
    echo.
    pause
    exit /b 1
)

if defined IS_DEV set "RONA_CACHE_DIR=%ROOT%cache"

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
