param(
    [string]$Version = 'n8.1',
    [switch]$Force
)

# Fetches the FFmpeg development files (headers + MSVC import libs) used by Rona's own
# media source. The DLLs are NOT copied: Rona links against the libav* DLLs that OBS
# already ships next to rona.exe (avcodec-62, avformat-62, avutil-60, swscale-9,
# swresample-6 = FFmpeg 8.1), so there is only one FFmpeg runtime in the process.
#
# vendor/ is ignored by git; run this once per machine (like bootstrap-obs.ps1).

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$vendor = Join-Path $repo 'vendor'
$dl = Join-Path $vendor 'download'
$devDir = Join-Path $vendor 'ffmpeg-dev'

New-Item -ItemType Directory -Force -Path $vendor, $dl | Out-Null

if ((Test-Path (Join-Path $devDir 'lib\avcodec.lib')) -and
    (Test-Path (Join-Path $devDir 'include\libavcodec\avcodec.h')) -and -not $Force) {
    Write-Host 'vendor/ffmpeg-dev already prepared (use -Force to refresh)'
    exit 0
}

$zip = Join-Path $dl "ffmpeg-$Version-win64-shared.zip"
if (-not (Test-Path $zip)) {
    $url = "https://github.com/BtbN/FFmpeg-Builds/releases/download/latest/ffmpeg-$Version-latest-win64-gpl-shared-$Version.zip"
    Write-Host "Downloading $url"
    Invoke-WebRequest -Uri $url -OutFile $zip -UseBasicParsing
}

$extract = Join-Path $dl "ffmpeg-$Version-extract"
if (Test-Path $extract) { Remove-Item $extract -Recurse -Force }
Expand-Archive -Path $zip -DestinationPath $extract -Force

$root = Get-ChildItem $extract -Directory | Select-Object -First 1
if (-not $root) { throw 'FFmpeg archive layout changed; check the URL' }

if (Test-Path $devDir) { Remove-Item $devDir -Recurse -Force }
New-Item -ItemType Directory -Force -Path $devDir | Out-Null
Copy-Item (Join-Path $root.FullName 'include') $devDir -Recurse
Copy-Item (Join-Path $root.FullName 'lib') $devDir -Recurse
Copy-Item (Join-Path $root.FullName 'LICENSE.txt') $devDir

Write-Host 'FFmpeg dev files staged in vendor/ffmpeg-dev'
Write-Host 'Note: include FFmpeg headers inside extern "C" { } from C++.'
