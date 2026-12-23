param(
    [string]$Version = '9.1',
    [string]$ExpectedSha256 = '3AB4A9C404504EBFF6662D6A48661DB952F88EE7FB7D5949A711CAD7A763B2CF',
    [switch]$Force
)

# Downloads the FFmpeg CLI used for keyframe-dense trim proxies, audio decoding and
# Convert to HAP. The binary lives outside the repo in vendor/ffmpeg (vendor is a
# junction). Version and SHA-256 are pinned so a release build always gets the same
# binary; bump both constants when upgrading.
#
# The "full" build is required because it is compiled with libsnappy, which provides the
# HAP encoder (`-c:v hap`). Essentials builds can only decode HAP.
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
$archive = Join-Path $temp "ffmpeg-$Version-full_build.7z"
if ($Force -or -not (Test-Path $archive)) {
    $url = "https://www.gyan.dev/ffmpeg/builds/packages/ffmpeg-$Version-full_build.7z"
    Write-Host "Downloading $url"
    Invoke-WebRequest -Uri $url -OutFile $archive -UseBasicParsing
}

# The full build is distributed as .7z. Fetch the tiny official 7-Zip standalone CLI.
$sevenZip = Join-Path $temp '7zr.exe'
if (-not (Test-Path $sevenZip)) {
    Write-Host 'Downloading 7zr.exe'
    Invoke-WebRequest -Uri 'https://www.7-zip.org/a/7zr.exe' -OutFile $sevenZip -UseBasicParsing
}
$extract = Join-Path $temp "extract-full-$Version"
if (Test-Path $extract) { Remove-Item $extract -Recurse -Force }
& $sevenZip x $archive "-o$extract" -y | Out-Null
if ($LASTEXITCODE -ne 0) { throw '7zr extraction failed' }
$exe = Get-ChildItem $extract -Recurse -Filter ffmpeg.exe | Select-Object -First 1
if (-not $exe) { throw 'ffmpeg.exe not found in archive' }
$actual = (Get-FileHash -Path $exe.FullName -Algorithm SHA256).Hash
if (-not $actual.Equals($ExpectedSha256, [System.StringComparison]::OrdinalIgnoreCase)) {
    throw "Downloaded ffmpeg.exe checksum mismatch. Expected $ExpectedSha256, got $actual. Update fetch-ffmpeg.ps1 pins deliberately."
}

New-Item -ItemType Directory -Force -Path (Split-Path -Parent $target) | Out-Null
Copy-Item $exe.FullName $target -Force
if (-not (Test-FfmpegHash $target)) { throw 'Installed ffmpeg.exe failed checksum verification.' }
Write-Host "Installed and verified: $target (ffmpeg $Version full, SHA-256 $ExpectedSha256)"
