# Downloads ffmpeg.exe used for keyframe-dense trim proxies.
# The binary lives outside the repo in vendor/ffmpeg (vendor is a junction).
$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$target = Join-Path $root 'vendor\ffmpeg\ffmpeg.exe'
if (Test-Path $target) {
    Write-Host "ffmpeg already present: $target"
    exit 0
}

$temp = Join-Path $env:TEMP 'rona-ffmpeg'
New-Item -ItemType Directory -Force -Path $temp | Out-Null
$zip = Join-Path $temp 'ffmpeg.zip'
if (-not (Test-Path $zip)) {
    Write-Host 'Downloading ffmpeg essentials...'
    Invoke-WebRequest -Uri 'https://www.gyan.dev/ffmpeg/builds/ffmpeg-release-essentials.zip' -OutFile $zip
}
$extract = Join-Path $temp 'extract'
if (-not (Test-Path (Join-Path $extract 'ffmpeg.exe'))) {
    Expand-Archive -Path $zip -DestinationPath $extract -Force
}
$exe = Get-ChildItem $extract -Recurse -Filter ffmpeg.exe | Select-Object -First 1
if (-not $exe) { throw 'ffmpeg.exe not found in archive' }

New-Item -ItemType Directory -Force -Path (Split-Path -Parent $target) | Out-Null
Copy-Item $exe.FullName $target -Force
Write-Host "Installed: $target"
