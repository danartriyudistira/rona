param(
    [string]$Version = '9.1',
    [string]$ExpectedSha256 = 'ED8F66CB877087A96F5BBB40A2944F0E764F2AD8870D5CB647360D912E62BC07',
    [switch]$Force
)

# Downloads the FFmpeg CLI used for keyframe-dense trim proxies. The binary lives outside
# the repo in vendor/ffmpeg (vendor is a junction). Version and SHA-256 are pinned so a
# release build always gets the same binary; bump both constants when upgrading.
$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$target = Join-Path $root 'vendor\ffmpeg\ffmpeg.exe'

function Test-FfmpegHash([string]$File) {
    if (-not (Test-Path $File)) { return $false }
    $hash = (Get-FileHash -Path $File -Algorithm SHA256).Hash
    return $hash.Equals($ExpectedSha256, [System.StringComparison]::OrdinalIgnoreCase)
}

if ((Test-FfmpegHash $target) -and -not $Force) {
    Write-Host "ffmpeg $Version already present and checksum verified: $target"
    exit 0
}
if ((Test-Path $target) -and -not $Force) {
    throw "vendor/ffmpeg/ffmpeg.exe checksum mismatch. Expected $ExpectedSha256. Re-run with -Force to replace it or update the pinned version/checksum."
}

$temp = Join-Path $env:TEMP 'rona-ffmpeg'
New-Item -ItemType Directory -Force -Path $temp | Out-Null
$zip = Join-Path $temp "ffmpeg-$Version-essentials_build.zip"
if ($Force -or -not (Test-Path $zip)) {
    $url = "https://www.gyan.dev/ffmpeg/builds/packages/ffmpeg-$Version-essentials_build.zip"
    Write-Host "Downloading $url"
    Invoke-WebRequest -Uri $url -OutFile $zip -UseBasicParsing
}
$extract = Join-Path $temp "extract-$Version"
if (Test-Path (Join-Path $extract 'ffmpeg.exe')) {
    Remove-Item $extract -Recurse -Force
}
Expand-Archive -Path $zip -DestinationPath $extract -Force
$exe = Get-ChildItem $extract -Recurse -Filter ffmpeg.exe | Select-Object -First 1
if (-not $exe) { throw 'ffmpeg.exe not found in archive' }
$actual = (Get-FileHash -Path $exe.FullName -Algorithm SHA256).Hash
if (-not $actual.Equals($ExpectedSha256, [System.StringComparison]::OrdinalIgnoreCase)) {
    throw "Downloaded ffmpeg.exe checksum mismatch. Expected $ExpectedSha256, got $actual. Update fetch-ffmpeg.ps1 pins deliberately."
}

New-Item -ItemType Directory -Force -Path (Split-Path -Parent $target) | Out-Null
Copy-Item $exe.FullName $target -Force
if (-not (Test-FfmpegHash $target)) { throw 'Installed ffmpeg.exe failed checksum verification.' }
Write-Host "Installed and verified: $target (ffmpeg $Version, SHA-256 $ExpectedSha256)"
