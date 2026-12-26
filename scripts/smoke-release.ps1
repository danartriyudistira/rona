param(
    [string]$Exe = '',
    [string]$Project = '',
    [int]$TimeoutSec = 45,
    [switch]$SkipApp,
    [switch]$KeepCache
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
if (-not $Exe) { $Exe = Join-Path $repo 'build\bin\64bit\rona.exe' }
elseif (-not [System.IO.Path]::IsPathRooted($Exe)) { $Exe = Join-Path $repo $Exe }
if (-not (Test-Path $Exe)) { throw "rona.exe not found: $Exe" }
$exeDir = Split-Path -Parent $Exe

$required = @($Exe,
              (Join-Path $exeDir 'obs.dll'),
              (Join-Path $exeDir 'ffmpeg.exe'),
              (Join-Path $exeDir 'Qt6Core.dll'),
              (Join-Path $exeDir 'resources\branding\icon.ico'))
foreach ($file in $required) {
    if (-not (Test-Path $file)) { throw "Missing release file: $file" }
}

$cache = Join-Path $env:TEMP ("rona-smoke-" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force -Path $cache | Out-Null
$oldEnv = @{}
foreach ($name in 'RONA_SMOKE','RONA_NO_SPLASH','RONA_MCP_PORT','RONA_CACHE_DIR','RONA_AUTOSAVE_DISABLE') {
    $oldEnv[$name] = [Environment]::GetEnvironmentVariable($name, 'Process')
}

function Send-Mcp([int]$Port, [hashtable]$Request) {
    $client = New-Object System.Net.Sockets.TcpClient
    try {
        $client.Connect('127.0.0.1', $Port)
        $stream = $client.GetStream()
        $utf8 = New-Object System.Text.UTF8Encoding($false)
        $writer = New-Object System.IO.StreamWriter($stream, $utf8)
        $writer.AutoFlush = $true
        $reader = New-Object System.IO.StreamReader($stream, $utf8)
        $writer.WriteLine(($Request | ConvertTo-Json -Compress -Depth 8))
        $line = $reader.ReadLine()
        if (-not $line) { throw 'empty MCP response' }
        return $line | ConvertFrom-Json
    } finally {
        $client.Close()
    }
}

function Wait-Port([int]$Port, [int]$Seconds) {
    $deadline = (Get-Date).AddSeconds($Seconds)
    while ((Get-Date) -lt $deadline) {
        $client = New-Object System.Net.Sockets.TcpClient
        try {
            $task = $client.ConnectAsync('127.0.0.1', $Port)
            if ($task.Wait(200) -and $client.Connected) { return $true }
        } catch { } finally { $client.Close() }
        Start-Sleep -Milliseconds 250
    }
    return $false
}

$failed = $false
try {
    # 1) Headless OBS/source boot check.
    $env:RONA_SMOKE = '1'
    $env:RONA_CACHE_DIR = $cache
    Remove-Item Env:RONA_NO_SPLASH -ErrorAction SilentlyContinue
    $out = Join-Path $cache 'smoke.out.txt'
    $err = Join-Path $cache 'smoke.err.txt'
    $p = Start-Process -FilePath $Exe -PassThru -Wait -NoNewWindow `
        -RedirectStandardOutput $out -RedirectStandardError $err
    $outText = if (Test-Path $out) { Get-Content $out -Raw } else { '' }
    $errText = if (Test-Path $err) { Get-Content $err -Raw } else { '' }
    if ($p.ExitCode -ne 0 -or $outText -notmatch 'obs=1' -or $outText -notmatch 'composition=1') {
        throw "Headless smoke failed (exit=$($p.ExitCode)).`nstdout: $outText`nstderr: $errText"
    }
    $summary = ($outText -split "`r?`n" | Where-Object { $_ -match '^rona:' } | Select-Object -Last 1)
    if (-not $summary) { $summary = 'rona: obs=1 composition=1' }
    Write-Host "OK  headless smoke: $summary"

    if (-not $SkipApp) {
        if (-not $Project) {
            $candidates = @(
                (Join-Path $exeDir 'resources\projects\Rona Demo V020.rona'),
                (Join-Path $exeDir 'resources\projects\rona-complete-av-demo.rona'),
                (Join-Path $repo 'library\projects\Rona Demo V020.rona'),
                (Join-Path $repo 'library\projects\rona-complete-av-demo.rona'),
                (Join-Path $repo 'Project\Rona Demo V020.rona')
            )
            foreach ($candidate in $candidates) {
                if (Test-Path $candidate) { $Project = $candidate; break }
            }
            if (-not $Project) { $Project = $candidates[0] }
        } elseif (-not [System.IO.Path]::IsPathRooted($Project)) {
            $Project = Join-Path $repo $Project
        }
        if (-not (Test-Path $Project)) {
            throw "Smoke project not found: $Project (pass -Project or -SkipApp)"
        }

        # 2) GUI startup + open project + trigger + render frame advance via MCP.
        $listener = New-Object System.Net.Sockets.TcpListener([System.Net.IPAddress]::Loopback, 0)
        $listener.Start()
        $port = $listener.LocalEndpoint.Port
        $listener.Stop()

        Remove-Item Env:RONA_SMOKE -ErrorAction SilentlyContinue
        $env:RONA_NO_SPLASH = '1'
        $env:RONA_MCP_PORT = "$port"
        $env:RONA_AUTOSAVE_DISABLE = '1'
        $appOut = Join-Path $cache 'app.out.txt'
        $appErr = Join-Path $cache 'app.err.txt'
        $app = Start-Process -FilePath $Exe -ArgumentList ('"' + $Project + '"') -PassThru `
            -RedirectStandardOutput $appOut -RedirectStandardError $appErr
        try {
            if (-not (Wait-Port $port $TimeoutSec)) {
                throw "RONA did not expose MCP port $port within $TimeoutSec s"
            }
            Start-Sleep -Milliseconds 1200
            # Enable Spout output explicitly: a clean profile defaults it to off, but frame
            # count through the video-sharing sender is our render-advance probe.
            $null = Send-Mcp $port @{ method = 'video.set_output'; enabled = $true }
            Start-Sleep -Milliseconds 800
            $before = Send-Mcp $port @{ method = 'video.status' }
            $trigger = Send-Mcp $port @{ method = 'composition.trigger'; layer = 0; column = 0 }
            if (-not $trigger.triggered) { throw 'composition.trigger was not accepted' }
            Start-Sleep -Milliseconds 2500
            if ($app.HasExited) { throw "RONA exited during playback (code=$($app.ExitCode))" }
            $after = Send-Mcp $port @{ method = 'video.status' }
            if ([int]$after.frames -le [int]$before.frames) {
                throw "Output frames did not advance ($($before.frames) -> $($after.frames))"
            }
            Write-Host "OK  app smoke: project=$(Split-Path -Leaf $Project) frames=$($before.frames)->$($after.frames) output=$($after.width)x$($after.height)"
        } finally {
            if ($app -and -not $app.HasExited) {
                $app.CloseMainWindow() | Out-Null
                if (-not $app.WaitForExit(4000)) { $app.Kill() }
            }
        }
    }
    Write-Host "SMOKE PASSED"
} catch {
    $failed = $true
    Write-Host "SMOKE FAILED: $($_.Exception.Message)"
    if (Test-Path (Join-Path $cache 'app.err.txt')) {
        Write-Host '--- stderr ---'
        Get-Content (Join-Path $cache 'app.err.txt') -Tail 40
    }
    if (Test-Path (Join-Path $cache 'smoke.err.txt')) {
        Write-Host '--- smoke stderr ---'
        Get-Content (Join-Path $cache 'smoke.err.txt') -Tail 40
    }
    throw
} finally {
    foreach ($name in $oldEnv.Keys) {
        if ($null -eq $oldEnv[$name]) { Remove-Item "Env:$name" -ErrorAction SilentlyContinue }
        else { [Environment]::SetEnvironmentVariable($name, $oldEnv[$name], 'Process') }
    }
    if (-not $failed -and -not $KeepCache) {
        Remove-Item $cache -Recurse -Force -ErrorAction SilentlyContinue
    }
}
