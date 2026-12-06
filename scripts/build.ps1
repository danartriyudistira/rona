param(
    [ValidateSet('Debug', 'Release')][string]$Config = 'Release',
    [string]$QtDir = '',
    [switch]$NoObs
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$build = if ($env:RONA_BUILD_DIR) { $env:RONA_BUILD_DIR } else { 'C:\Users\holut\.cache\rona-build' }
New-Item -ItemType Directory -Force -Path $build | Out-Null

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path $vswhere)) { throw "vswhere not found; install Visual Studio Build Tools" }
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
$vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
if (-not (Test-Path $vcvars)) { throw "vcvars64.bat not found at $vcvars" }

if (-not $QtDir) {
    $candidate = Join-Path $repo 'vendor\qt'
    $QtDir = Get-ChildItem $candidate -Directory -ErrorAction SilentlyContinue |
        ForEach-Object { Get-ChildItem $_.FullName -Directory -Filter 'msvc*' -ErrorAction SilentlyContinue } |
        Select-Object -First 1 -ExpandProperty FullName
}

$cmakeArgs = @(
    "-S `"$repo`"",
    "-B `"$build`"",
    '-G Ninja',
    "-DCMAKE_BUILD_TYPE=$Config"
)
if ($QtDir) { $cmakeArgs += "-DCMAKE_PREFIX_PATH=`"$QtDir`"" }
if ($NoObs) { $cmakeArgs += '-DRONA_WITH_OBS=OFF' }

$bat = Join-Path $build 'build.bat'
@(
    "call `"$vcvars`"",
    "cmake $($cmakeArgs -join ' ')",
    'if errorlevel 1 exit /b 1',
    "cmake --build `"$build`"",
    'if errorlevel 1 exit /b 1'
) | Set-Content $bat -Encoding ASCII

& cmd /c $bat
exit $LASTEXITCODE
