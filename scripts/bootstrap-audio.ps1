param(
    [switch]$Force
)

# Fetches the third-party DSP sources Rona links for pitch-preserving time-stretching.
# vendor/ is ignored by git (see .gitignore), so run this once per machine, like
# bootstrap-obs.ps1.
#
#   vendor/bungee   Bungee granular stretcher (MPL-2.0)   github bungee-audio-stretch/bungee
#   vendor/eigen    Eigen 3.4 headers (MPL2/BSD)          gitlab libeigen/eigen
#   vendor/pffft    PFFFT FFT (BSD-like)                  bitbucket jpommier/pffft
#
# Bungee needs Eigen for its linear algebra and PFFFT for its transforms.

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$vendor = Join-Path $repo 'vendor'
$dl = Join-Path $vendor 'download'
$bungeeDir = Join-Path $vendor 'bungee'
$eigenDir = Join-Path $vendor 'eigen'
$pffftDir = Join-Path $vendor 'pffft'

New-Item -ItemType Directory -Force -Path $vendor, $dl | Out-Null

$ready = (Test-Path (Join-Path $bungeeDir 'src\Stretcher.cpp')) -and
         (Test-Path (Join-Path $eigenDir 'Eigen\Core')) -and
         (Test-Path (Join-Path $pffftDir 'pffft.c'))
if ($ready -and -not $Force) {
    Write-Host 'vendor audio dependencies already prepared (use -Force to refresh)'
    exit 0
}

function Get-Archive([string]$Url, [string]$File) {
    if (Test-Path $File) { return }
    Write-Host "Downloading $Url"
    Invoke-WebRequest -Uri $Url -OutFile $File -UseBasicParsing
}

# --- Bungee (MPL-2.0) ------------------------------------------------------
$bungeeTar = Join-Path $dl 'bungee-main.tar.gz'
Get-Archive 'https://codeload.github.com/bungee-audio-stretch/bungee/tar.gz/refs/heads/main' $bungeeTar
$work = Join-Path $dl 'bungee-extract'
if (Test-Path $work) { Remove-Item $work -Recurse -Force }
New-Item -ItemType Directory -Force -Path $work | Out-Null
tar -xzf $bungeeTar -C $work
$src = Join-Path $work 'bungee-main'
if (-not (Test-Path $src)) { throw 'Bungee archive layout changed; check the URL' }

if (Test-Path $bungeeDir) { Remove-Item $bungeeDir -Recurse -Force }
New-Item -ItemType Directory -Force -Path $bungeeDir | Out-Null
Copy-Item (Join-Path $src 'bungee') $bungeeDir -Recurse
Copy-Item (Join-Path $src 'src') $bungeeDir -Recurse
Copy-Item (Join-Path $src 'LICENSE') $bungeeDir
Copy-Item (Join-Path $src 'README.md') $bungeeDir
Write-Host 'Bungee staged in vendor/bungee'

# --- Eigen (header-only) ---------------------------------------------------
$eigenTar = Join-Path $dl 'eigen-3.4.0.tar.gz'
Get-Archive 'https://gitlab.com/libeigen/eigen/-/archive/3.4.0/eigen-3.4.0.tar.gz' $eigenTar
$work = Join-Path $dl 'eigen-extract'
if (Test-Path $work) { Remove-Item $work -Recurse -Force }
New-Item -ItemType Directory -Force -Path $work | Out-Null
tar -xzf $eigenTar -C $work
$src = Join-Path $work 'eigen-3.4.0'
if (-not (Test-Path $src)) { throw 'Eigen archive layout changed; check the URL' }

if (Test-Path $eigenDir) { Remove-Item $eigenDir -Recurse -Force }
New-Item -ItemType Directory -Force -Path $eigenDir | Out-Null
Copy-Item (Join-Path $src 'Eigen') $eigenDir -Recurse
foreach ($name in 'COPYING.MPL2', 'COPYING.BSD', 'README.md') {
    $file = Join-Path $src $name
    if (Test-Path $file) { Copy-Item $file $eigenDir }
}
Write-Host 'Eigen staged in vendor/eigen'

# --- PFFFT (BSD-like) ------------------------------------------------------
$pffftTar = Join-Path $dl 'pffft.tar.gz'
Get-Archive 'https://bitbucket.org/jpommier/pffft/get/master.tar.gz' $pffftTar
$work = Join-Path $dl 'pffft-extract'
if (Test-Path $work) { Remove-Item $work -Recurse -Force }
New-Item -ItemType Directory -Force -Path $work | Out-Null
tar -xzf $pffftTar -C $work
$src = Get-ChildItem $work -Directory | Select-Object -First 1
if (-not $src) { throw 'PFFFT archive layout changed; check the URL' }

if (Test-Path $pffftDir) { Remove-Item $pffftDir -Recurse -Force }
New-Item -ItemType Directory -Force -Path $pffftDir | Out-Null
foreach ($name in 'pffft.c', 'pffft.h', 'fftpack.c', 'fftpack.h', 'README.md') {
    Copy-Item (Join-Path $src.FullName $name) $pffftDir
}
Write-Host 'PFFFT staged in vendor/pffft'
Write-Host 'Audio stretch dependencies ready.'
