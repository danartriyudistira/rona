param(
    [string]$Version = '6.8.3',
    [string]$OutDir = ''
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
if (-not $OutDir) { $OutDir = Join-Path $repo 'vendor\qt' }

python -m pip install --quiet aqtinstall
if ($LASTEXITCODE -ne 0) { throw "pip install aqtinstall failed" }

# Widgets + base only; the MSVC 2022 x64 desktop kit.
python -m aqt install-qt windows desktop $Version win64_msvc2022_64 --outputdir $OutDir --modules
if ($LASTEXITCODE -ne 0) { throw "aqt install-qt failed" }

$prefix = Join-Path $OutDir "$Version\msvc2022_64"
if (-not (Test-Path $prefix)) { throw "Qt prefix not found at $prefix" }
Write-Host "Qt ready: $prefix"
Write-Host "Build with: .\scripts\build.ps1 -QtDir `"$prefix`""
