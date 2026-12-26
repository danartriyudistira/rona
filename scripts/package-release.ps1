param(
    [string]$Version = '0.2.0',
    [string]$BuildDir = '',
    [string]$OutDir = '',
    [switch]$SkipSmoke,
    [switch]$KeepStage,
    [switch]$AllowAsio,
    [string]$SignPfx = '',
    [string]$SignPassword = '',
    [string]$SignThumbprint = '',
    [string]$TimestampUrl = 'http://timestamp.digicert.com'
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
if (-not $BuildDir) { $BuildDir = Join-Path $repo 'build' }
if (-not $OutDir) { $OutDir = Join-Path $repo 'dist' }
if (-not [System.IO.Path]::IsPathRooted($BuildDir)) { $BuildDir = Join-Path $repo $BuildDir }
if (-not [System.IO.Path]::IsPathRooted($OutDir)) { $OutDir = Join-Path $repo $OutDir }

$binDir = Join-Path $BuildDir 'bin\64bit'
$exe = Join-Path $binDir 'rona.exe'
if (-not (Test-Path $exe)) { throw "Build not found: $exe (build the rona target first)" }

# A release build must embed the current release commit (splash update check compares it).
$headCommit = ''
try { $headCommit = (& git -C $repo rev-parse --short HEAD 2>$null).Trim() } catch { }
$ninja = Join-Path $BuildDir 'build.ninja'
if ($headCommit -and (Test-Path $ninja)) {
    $defineLine = Select-String -Path $ninja -Pattern 'RONA_GIT_COMMIT=\\?"([0-9a-f]+)\\?"' |
        Select-Object -First 1
    if ($defineLine) {
        $baked = $defineLine.Matches[0].Groups[1].Value
        if ($baked -and $baked -ne 'unknown' -and $baked -ne $headCommit) {
            throw "Release build embeds commit $baked but HEAD is $headCommit. Re-run cmake configure and rebuild the release build before packaging."
        }
    }
}

# Public builds must not statically include the proprietary Steinberg ASIO SDK unless the
# distributor explicitly accepts that they hold a Steinberg license.
$cache = Join-Path $BuildDir 'CMakeCache.txt'
if ((Test-Path $cache) -and -not $AllowAsio) {
    $asioLine = Select-String -Path $cache -Pattern '^RONA_ASIO_SDK:PATH=(.+)$' |
        Select-Object -First 1
    if ($asioLine -and $asioLine.Matches[0].Groups[1].Value.Trim()) {
        throw "This build has RONA_ASIO_SDK enabled. Public release packages must exclude proprietary ASIO. Reconfigure a release build without -DRONA_ASIO_SDK, or pass -AllowAsio only if you hold a valid Steinberg license."
    }
}

$stageName = "Rona-v$Version-win64"
$stageDir = Join-Path $OutDir $stageName
$zipPath = Join-Path $OutDir "$stageName.zip"
$shaPath = "$zipPath.sha256"
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
if (Test-Path $stageDir) { Remove-Item $stageDir -Recurse -Force }
if (Test-Path $zipPath) { Remove-Item $zipPath -Force }
if (Test-Path $shaPath) { Remove-Item $shaPath -Force }

Write-Host "Staging runtime from $binDir"
New-Item -ItemType Directory -Force -Path $stageDir | Out-Null
Copy-Item (Join-Path $binDir '*') $stageDir -Recurse -Force

# OBS runtime layout: flat package root needs core modules and data next to rona.exe.
$coreDir = Join-Path $BuildDir 'core'
$dataDir = Join-Path $BuildDir 'data'
if (-not (Test-Path $coreDir)) { throw "OBS runtime directory not found: $coreDir" }
$requiredCoreModules = @(
    'win-dshow','win-wasapi','obs-ffmpeg','obs-x264','obs-nvenc','obs-qsv11',
    'obs-outputs','obs-filters','obs-text','obs-transitions','image-source',
    'text-freetype2','rtmp-services','win-capture','obs-browser'
)
New-Item -ItemType Directory -Force -Path (Join-Path $stageDir 'core') | Out-Null
foreach ($module in $requiredCoreModules) {
    $source = Join-Path $coreDir $module
    if (Test-Path $source) {
        $moduleDest = Join-Path (Join-Path $stageDir 'core') $module
        Copy-Item $source $moduleDest -Recurse -Force
    }
}
if (Test-Path $dataDir) {
    Copy-Item $dataDir (Join-Path $stageDir 'data') -Recurse -Force
} else {
    throw "OBS data directory not found: $dataDir"
}

# Remove development/test artifacts that should never ship.
Get-ChildItem $stageDir -Recurse -File | Where-Object {
    $_.Name -match '^rona-tests\.exe$' -or
    $_.Name -match '^rona[._-]?running-old.*\.exe$' -or
    $_.Extension -in '.pdb', '.ilk', '.exp', '.lib', '.obj' -or
    $_.Name -in 'crash.log', 'audio.log'
} | Remove-Item -Force -ErrorAction SilentlyContinue
Get-ChildItem $stageDir -Directory | Where-Object {
    $_.Name -in 'cache', 'logs', 'autosave'
} | Remove-Item -Recurse -Force -ErrorAction SilentlyContinue

# Documentation, licenses, demo project and library examples.
foreach ($file in 'LICENSE', 'THIRD_PARTY_NOTICES.md', 'README.md') {
    $source = Join-Path $repo $file
    if (-not (Test-Path $source)) { throw "Missing release file: $source" }
    Copy-Item $source (Join-Path $stageDir $file) -Force
}
New-Item -ItemType Directory -Force -Path (Join-Path $stageDir 'licenses') | Out-Null
Copy-Item (Join-Path $repo 'licenses\*') (Join-Path $stageDir 'licenses') -Recurse -Force
New-Item -ItemType Directory -Force -Path (Join-Path $stageDir 'docs') | Out-Null
Copy-Item (Join-Path $repo 'docs\user-guide.md') (Join-Path $stageDir 'docs\user-guide.md') -Force
if (Test-Path (Join-Path $repo 'docs\release-checklist.md')) {
    Copy-Item (Join-Path $repo 'docs\release-checklist.md') (Join-Path $stageDir 'docs\release-checklist.md') -Force
}
$demoSource = Join-Path $repo 'library\projects\Rona Demo V020.rona'
if (Test-Path $demoSource) {
    New-Item -ItemType Directory -Force -Path (Join-Path $stageDir 'Project') | Out-Null
    $demoDest = Join-Path $stageDir 'Project\Rona Demo V020.rona'
    $demoStaged = $false
    # Prefer the committed demo project so local edits / converted media in the working
    # tree never leak into a release archive; fall back to the working tree outside git.
    $gitCmd = Get-Command git -ErrorAction SilentlyContinue
    if ($gitCmd) {
        $tempDemo = Join-Path $env:TEMP ("rona-release-demo-" + [guid]::NewGuid().ToString('N') + ".rona")
        try {
            $psi = New-Object System.Diagnostics.ProcessStartInfo
            $psi.FileName = $gitCmd.Source
            $psi.Arguments = 'show "HEAD:library/projects/Rona Demo V020.rona"'
            $psi.WorkingDirectory = $repo
            $psi.UseShellExecute = $false
            $psi.RedirectStandardOutput = $true
            $psi.RedirectStandardError = $true
            $proc = [System.Diagnostics.Process]::Start($psi)
            try {
                $outStream = [System.IO.File]::Open($tempDemo, [System.IO.FileMode]::Create)
                try { $proc.StandardOutput.BaseStream.CopyTo($outStream) } finally { $outStream.Close() }
                $proc.WaitForExit()
                if ($proc.ExitCode -eq 0 -and (Test-Path $tempDemo) -and (Get-Item $tempDemo).Length -gt 0) {
                    Copy-Item $tempDemo $demoDest -Force
                    $demoStaged = $true
                    Write-Host 'Staged demo project from tracked HEAD (library/projects/Rona Demo V020.rona)'
                }
            } finally {
                if (-not $proc.HasExited) { try { $proc.Kill() } catch { } }
                $proc.Dispose()
            }
        } catch { }
        finally {
            if (Test-Path $tempDemo) { Remove-Item $tempDemo -Force -ErrorAction SilentlyContinue }
        }
    }
    if (-not $demoStaged) {
        Copy-Item $demoSource $demoDest -Force
        Write-Host 'Staged demo project from working tree (library/projects/Rona Demo V020.rona)'
    }
}
foreach ($dir in 'library', 'media') {
    $source = Join-Path $repo $dir
    if (Test-Path $source) {
        Copy-Item $source (Join-Path $stageDir $dir) -Recurse -Force
    }
}
# Ensure the demo drum asset license-adjacent README does not reference machine paths.
$env:RONA_AUTOSAVE_DISABLE = '1'

if ($SignPfx -or $SignThumbprint) {
    $signtool = Get-Command 'signtool.exe' -ErrorAction SilentlyContinue
    if (-not $signtool) {
        $kits = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin" -Recurse -Filter signtool.exe -ErrorAction SilentlyContinue |
            Where-Object { $_.FullName -match '\\x64\\' } | Sort-Object FullName -Descending | Select-Object -First 1
        if ($kits) { $signtool = $kits.FullName }
    } else { $signtool = $signtool.Source }
    if (-not $signtool) { throw 'signtool.exe not found; install Windows SDK or omit signing parameters.' }
    $target = Join-Path $stageDir 'rona.exe'
    $args = @('sign', '/fd', 'SHA256', '/tr', $TimestampUrl, '/td', 'SHA256')
    if ($SignThumbprint) { $args += @('/sha1', $SignThumbprint) }
    else {
        $args += @('/f', $SignPfx)
        if ($SignPassword) { $args += @('/p', $SignPassword) }
    }
    $args += $target
    Write-Host "Signing rona.exe..."
    & $signtool @args
    if ($LASTEXITCODE -ne 0) { throw "signtool failed with exit code $LASTEXITCODE" }
} else {
    Write-Host 'NOTE: rona.exe is unsigned (pass -SignPfx/-SignThumbprint for signed releases).'
}

if (-not $SkipSmoke) {
    Write-Host 'Running release smoke test against staged package...'
    & (Join-Path $repo 'scripts\smoke-release.ps1') -Exe (Join-Path $stageDir 'rona.exe') -Project (Join-Path $stageDir 'Project\Rona Demo V020.rona')
}

Write-Host "Creating $zipPath"
Add-Type -AssemblyName System.IO.Compression.FileSystem
[System.IO.Compression.ZipFile]::CreateFromDirectory(
    $stageDir, $zipPath, [System.IO.Compression.CompressionLevel]::Optimal, $true)
$hash = (Get-FileHash -Path $zipPath -Algorithm SHA256).Hash
"$hash *$(Split-Path -Leaf $zipPath)" | Set-Content -Path $shaPath -Encoding ASCII
if (-not $KeepStage) { Remove-Item $stageDir -Recurse -Force }
Write-Host "Release package: $zipPath"
Write-Host "SHA-256: $hash"
Write-Host "Checksum file: $shaPath"
