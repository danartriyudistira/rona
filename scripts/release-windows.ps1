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
# Builds rona.exe (OBS ON, Release), runs rona-tests + CTest, then packages the Inno Setup
# installer Rona-v<version>-win64-setup.exe + .sha256 (release smoke runs inside
# package-release.ps1), verifies the checksum, and optionally uploads the assets to the
# matching GitHub release. Inno Setup 6 is installed automatically via winget/choco if
# ISCC.exe is not found.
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
# Use a hashtable for named splatting; array splatting passes elements positionally.
$buildArgs = @{ Config = 'Release' }
if ($QtDir) { $buildArgs.QtDir = $QtDir }
& (Join-Path $repo 'scripts\build.ps1') @buildArgs
if ($LASTEXITCODE -ne 0) { throw "build.ps1 failed with exit code $LASTEXITCODE" }
$exe = Join-Path $BuildDir 'bin\64bit\rona.exe'
if (-not (Test-Path $exe)) { throw "Build output missing: $exe" }

if (-not $SkipTests) {
    Write-Host '-> test.ps1 -Config Release'
    $testArgs = @{ Config = 'Release' }
    if ($QtDir) { $testArgs.QtDir = $QtDir }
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

# Inno Setup 6 is required to compile the Windows installer.
function Find-Iscc {
    if ($env:RONA_ISCC -and (Test-Path $env:RONA_ISCC)) { return $env:RONA_ISCC }
    $cmd = Get-Command 'ISCC.exe' -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    $candidates = @(
        (Join-Path ${env:ProgramFiles(x86)} 'Inno Setup 6\ISCC.exe'),
        (Join-Path $env:ProgramFiles 'Inno Setup 6\ISCC.exe'),
        (Join-Path $env:LOCALAPPDATA 'Programs\Inno Setup 6\ISCC.exe')
    )
    foreach ($candidate in $candidates) {
        if ($candidate -and (Test-Path $candidate)) { return $candidate }
    }
    return $null
}
$iscc = Find-Iscc
if (-not $iscc) {
    Write-Host '-> Inno Setup 6 not found; installing...'
    $winget = Get-Command winget -ErrorAction SilentlyContinue
    if ($winget) {
        & winget install --id JRSoftware.InnoSetup -e --silent --accept-package-agreements --accept-source-agreements
    } else {
        $choco = Get-Command choco -ErrorAction SilentlyContinue
        if ($choco) {
            & choco install innosetup -y --no-progress
        } else {
            throw 'Inno Setup 6 is required. Install it from https://jrsoftware.org/isdl.php (or winget install JRSoftware.InnoSetup), then re-run this script.'
        }
    }
    $iscc = Find-Iscc
    if (-not $iscc) {
        throw 'Inno Setup 6 installation did not provide ISCC.exe; install it manually and re-run.'
    }
}
$env:RONA_ISCC = $iscc
Write-Host "Inno Setup compiler: $iscc"

Write-Host '-> package-release.ps1 (installer)'
$packageArgs = @{ Version = $Version; BuildDir = $BuildDir; OutDir = $OutDir }
if ($SkipSmoke) { $packageArgs.SkipSmoke = $true }
& (Join-Path $repo 'scripts\package-release.ps1') @packageArgs
if ($LASTEXITCODE -ne 0) { throw "package-release.ps1 failed with exit code $LASTEXITCODE" }

$setupPath = Join-Path $OutDir "Rona-v$Version-win64-setup.exe"
$shaPath = "$setupPath.sha256"
if (-not (Test-Path $setupPath)) { throw "Installer missing: $setupPath" }
if (-not (Test-Path $shaPath)) { throw "Checksum file missing: $shaPath" }
$hash = (Get-FileHash -Path $setupPath -Algorithm SHA256).Hash
$expected = (Get-Content $shaPath -Raw).Trim().Split(' ')[0]
if ($hash -ne $expected) {
    throw "SHA-256 mismatch: installer=$hash checksumFile=$expected"
}
$sizeMb = [Math]::Round((Get-Item $setupPath).Length / 1MB, 1)
Write-Host "Installer verified: $setupPath ($sizeMb MB)"
Write-Host "SHA-256: $hash"

$tag = "v$Version"
if ($Upload) {
    $gh = Get-Command gh -ErrorAction SilentlyContinue
    if (-not $gh) { throw 'gh CLI not found; upload the installer + .sha256 manually.' }
    # Native stderr from `gh` (e.g. "release not found") is turned into a terminating
    # error by Windows PowerShell when ErrorActionPreference is Stop; handle exit codes
    # explicitly instead so a missing release can be created.
    $previousErrorAction = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    & gh release view $tag *> $null
    $releaseExists = ($LASTEXITCODE -eq 0)
    if (-not $releaseExists) {
        Write-Host "-> gh release create $tag"
        & gh release create $tag $setupPath $shaPath --title "RONA $tag - Early Alpha" --prerelease
    } else {
        Write-Host "-> gh release upload $tag"
        & gh release upload $tag $setupPath $shaPath --clobber
    }
    $uploadExit = $LASTEXITCODE
    $ErrorActionPreference = $previousErrorAction
    if ($uploadExit -ne 0) { throw "GitHub release command failed with exit code $uploadExit" }
    Write-Host "Uploaded Windows assets to GitHub release $tag."
} else {
    Write-Host ''
    Write-Host 'Next step (upload to GitHub release):'
    Write-Host "  gh release upload $tag `"$setupPath`" `"$shaPath`" --clobber"
}
