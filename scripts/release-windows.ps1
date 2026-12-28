param(
    [string]$Version = '',
    [string]$BuildDir = '',
    [string]$OutDir = '',
    [string]$QtDir = '',
    [switch]$SkipBootstrap,
    [switch]$SkipTests,
    [switch]$SkipSmoke,
    [switch]$Upload
)

# One-shot Windows release pipeline for RONA.
#   .\scripts\release-windows.ps1 -Upload
# Builds rona.exe (OBS ON, Release), runs rona-tests + CTest, packages
# Rona-v<version>-win64.zip + .sha256 (release smoke runs inside package-release.ps1),
# verifies the checksum, and optionally uploads the assets to the matching GitHub release.
# Run from a Windows 10/11 x64 machine with Visual Studio 2022 Build Tools, CMake, Ninja,
# Python and git installed. Version defaults to the version in CMakeLists.txt.

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
Set-Location $repo
if (-not $BuildDir) { $BuildDir = Join-Path $repo 'build' }
if (-not $OutDir) { $OutDir = Join-Path $repo 'dist' }
if (-not $Version) {
    $cmakeText = Get-Content (Join-Path $repo 'CMakeLists.txt') -Raw
    if ($cmakeText -match 'project\(rona VERSION ([0-9]+\.[0-9]+\.[0-9]+)') {
        $Version = $Matches[1]
    } else {
        throw 'Could not read project version from CMakeLists.txt; pass -Version explicitly.'
    }
}
Write-Host "== RONA Windows release $Version =="

$git = Get-Command git -ErrorAction SilentlyContinue
if ($git) {
    $commit = (& git rev-parse --short HEAD 2>$null).Trim()
    if ($commit) { Write-Host "Commit: $commit" }
    $dirty = & git status --porcelain 2>$null
    if ($dirty) { Write-Warning 'Working tree is dirty; the package will include uncommitted files.' }
}

$env:RONA_BUILD_DIR = $BuildDir

if (-not $SkipBootstrap) {
    foreach ($script in 'bootstrap-audio.ps1', 'fetch-ffmpeg.ps1', 'bootstrap-ffmpeg-dev.ps1',
                        'bootstrap-obs.ps1') {
        Write-Host "-> $script"
        & (Join-Path $repo "scripts\$script")
        if ($LASTEXITCODE -ne 0) { throw "$script failed with exit code $LASTEXITCODE" }
    }
    if (-not $QtDir) {
        $vendorQt = Join-Path $repo 'vendor\qt'
        $hasQt = (Test-Path $vendorQt) -and
            [bool](Get-ChildItem $vendorQt -Directory -ErrorAction SilentlyContinue |
                   ForEach-Object { Get-ChildItem $_.FullName -Directory -Filter 'msvc*' -ErrorAction SilentlyContinue } |
                   Select-Object -First 1)
        if ($hasQt) {
            Write-Host '-> vendor\qt already present; skipping bootstrap-qt.ps1'
        } else {
            Write-Host '-> bootstrap-qt.ps1'
            & (Join-Path $repo 'scripts\bootstrap-qt.ps1')
            if ($LASTEXITCODE -ne 0) { throw "bootstrap-qt.ps1 failed with exit code $LASTEXITCODE" }
        }
    }
}

Write-Host '-> build.ps1 -Config Release'
$buildArgs = @('-Config', 'Release')
if ($QtDir) { $buildArgs += @('-QtDir', $QtDir) }
& (Join-Path $repo 'scripts\build.ps1') @buildArgs
if ($LASTEXITCODE -ne 0) { throw "build.ps1 failed with exit code $LASTEXITCODE" }
$exe = Join-Path $BuildDir 'bin\64bit\rona.exe'
if (-not (Test-Path $exe)) { throw "Build output missing: $exe" }

if (-not $SkipTests) {
    Write-Host '-> test.ps1 -Config Release'
    $testArgs = @('-Config', 'Release')
    if ($QtDir) { $testArgs += @('-QtDir', $QtDir) }
    & (Join-Path $repo 'scripts\test.ps1') @testArgs
    if ($LASTEXITCODE -ne 0) { throw "test.ps1 failed with exit code $LASTEXITCODE" }
    $ctest = Get-Command ctest -ErrorAction SilentlyContinue
    if ($ctest) {
        Write-Host '-> ctest'
        & ctest --test-dir $BuildDir --output-on-failure
        if ($LASTEXITCODE -ne 0) { throw "ctest failed with exit code $LASTEXITCODE" }
    } else {
        Write-Warning 'ctest not found in PATH; skipped CTest.'
    }
}

Write-Host '-> package-release.ps1'
$packageArgs = @('-Version', $Version, '-BuildDir', $BuildDir, '-OutDir', $OutDir)
if ($SkipSmoke) { $packageArgs += '-SkipSmoke' }
& (Join-Path $repo 'scripts\package-release.ps1') @packageArgs
if ($LASTEXITCODE -ne 0) { throw "package-release.ps1 failed with exit code $LASTEXITCODE" }

$zipPath = Join-Path $OutDir "Rona-v$Version-win64.zip"
$shaPath = "$zipPath.sha256"
if (-not (Test-Path $zipPath)) { throw "Package missing: $zipPath" }
if (-not (Test-Path $shaPath)) { throw "Checksum file missing: $shaPath" }
$hash = (Get-FileHash -Path $zipPath -Algorithm SHA256).Hash
$expected = (Get-Content $shaPath -Raw).Trim().Split(' ')[0]
if ($hash -ne $expected) {
    throw "SHA-256 mismatch: zip=$hash checksumFile=$expected"
}
$sizeMb = [Math]::Round((Get-Item $zipPath).Length / 1MB, 1)
Write-Host "Package verified: $zipPath ($sizeMb MB)"
Write-Host "SHA-256: $hash"

$tag = "v$Version"
if ($Upload) {
    $gh = Get-Command gh -ErrorAction SilentlyContinue
    if (-not $gh) { throw 'gh CLI not found; upload the ZIP + .sha256 manually.' }
    & gh release view $tag *> $null
    if ($LASTEXITCODE -ne 0) {
        Write-Host "-> gh release create $tag"
        & gh release create $tag $zipPath $shaPath --title "RONA $tag - Early Alpha" --prerelease
    } else {
        Write-Host "-> gh release upload $tag"
        & gh release upload $tag $zipPath $shaPath --clobber
    }
    if ($LASTEXITCODE -ne 0) { throw "gh release upload failed with exit code $LASTEXITCODE" }
    Write-Host "Uploaded Windows assets to GitHub release $tag."
} else {
    Write-Host ''
    Write-Host 'Next step (upload to GitHub release):'
    Write-Host "  gh release upload $tag `"$zipPath`" `"$shaPath`" --clobber"
}
