param(
    [string]$Exe = '',
    [string]$Project = '',
    [string]$MicroExe = '',
    [int]$DurationSec = 12,
    [string]$OutDir = '',
    [int]$TimeoutSec = 60,
    [switch]$SkipMicro,
    [switch]$SkipLive,
    [switch]$KeepCache
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
if (-not $OutDir) { $OutDir = Join-Path $repo 'artifacts\benchmarks' }
elseif (-not [System.IO.Path]::IsPathRooted($OutDir)) { $OutDir = Join-Path $repo $OutDir }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$resultPath = Join-Path $OutDir "benchmark-$stamp.json"
$microPath = Join-Path $OutDir "micro-$stamp.json"

function Find-DefaultExe([string]$name) {
    foreach ($dir in 'build-release\bin\64bit', 'build\bin\64bit') {
        $p = Join-Path $repo (Join-Path $dir $name)
        if (Test-Path $p) { return $p }
    }
    return ''
}
if (-not $Exe) {
    $Exe = Find-DefaultExe 'rona.exe'
} elseif (-not [System.IO.Path]::IsPathRooted($Exe)) { $Exe = Join-Path $repo $Exe }
if (-not $MicroExe) {
    $MicroExe = if ($Exe) { Join-Path (Split-Path -Parent $Exe) 'rona-bench.exe' } else { Find-DefaultExe 'rona-bench.exe' }
} elseif (-not [System.IO.Path]::IsPathRooted($MicroExe)) { $MicroExe = Join-Path $repo $MicroExe }

function Get-Median([double[]]$values) {
    if (-not $values -or $values.Count -eq 0) { return 0.0 }
    $a = $values | Sort-Object
    $n = $a.Count
    if ($n % 2 -eq 0) { return 0.5 * ($a[$n / 2 - 1] + $a[$n / 2]) }
    return $a[[math]::Floor($n / 2)]
}
function Get-P95([double[]]$values) {
    if (-not $values -or $values.Count -eq 0) { return 0.0 }
    $a = @($values | Sort-Object)
    $idx = [math]::Min($a.Count - 1, [math]::Floor(0.95 * ($a.Count - 1)))
    return [double]$a[$idx]
}

$gitCommit = ''
try { $gitCommit = (& git -C $repo rev-parse --short HEAD 2>$null).Trim() } catch { }
$cpuName = ''; $cpuCores = 0; $cpuThreads = 0; $gpuName = ''; $osName = ''; $ramGb = 0.0
try {
    $cpu = Get-CimInstance Win32_Processor | Select-Object -First 1
    $cpuName = $cpu.Name; $cpuCores = $cpu.NumberOfCores; $cpuThreads = $cpu.NumberOfLogicalProcessors
    $os = Get-CimInstance Win32_OperatingSystem | Select-Object -First 1
    $osName = $os.Caption; $ramGb = [math]::Round($os.TotalVisibleMemorySize / 1MB, 1)
    $gpu = Get-CimInstance Win32_VideoController | Select-Object -First 1
    if ($gpu) { $gpuName = $gpu.Name }
} catch { }
Write-Host "Benchmark host: $cpuName ($cpuCores cores / $cpuThreads threads), $ramGb GB RAM, $gpuName, $osName"

$micro = $null
if (-not $SkipMicro) {
    if (-not (Test-Path $MicroExe)) {
        Write-Host "Micro benchmark not found: $MicroExe (build target rona-bench; skipping micro)"
    } else {
        Write-Host "Running headless micro benchmark: $MicroExe"
        & $MicroExe --json $microPath | Tee-Object -Variable microLines | ForEach-Object { Write-Host $_ }
        if ($LASTEXITCODE -ne 0) { throw "rona-bench failed (exit $LASTEXITCODE)" }
        if (Test-Path $microPath) { $micro = Get-Content $microPath -Raw | ConvertFrom-Json }
    }
}

$live = $null
if (-not $SkipLive) {
    if (-not $Exe -or -not (Test-Path $Exe)) { throw "rona.exe not found: $Exe" }
    if (-not $Project) {
        $exeDir = Split-Path -Parent $Exe
        $candidates = @(
            (Join-Path $exeDir 'resources\projects\Rona Demo V020.rona'),
            (Join-Path $repo 'library\projects\Rona Demo V020.rona'),
            (Join-Path $repo 'Project\Rona Demo V020.rona'),
            (Join-Path $repo 'Project\Rona Demo.rona'),
            (Join-Path $repo 'library\projects\sparks-particles.rona')
        )
        foreach ($candidate in $candidates) {
            if (Test-Path $candidate) { $Project = $candidate; break }
        }
        if (-not $Project) { $Project = $candidates[0] }
    } elseif (-not [System.IO.Path]::IsPathRooted($Project)) { $Project = Join-Path $repo $Project }
    if (-not (Test-Path $Project)) { throw "Benchmark project not found: $Project" }

    $cache = Join-Path $env:TEMP ("rona-bench-cache-" + [guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Force -Path $cache | Out-Null
    $errPath = Join-Path $OutDir "live-$stamp.err.txt"
    $outPath = Join-Path $OutDir "live-$stamp.out.txt"
    $savedEnv = @{}
    foreach ($name in 'RONA_PERF','RONA_PERF_LOG','RONA_NO_SPLASH','RONA_MCP_PORT','RONA_CACHE_DIR','RONA_AUTOSAVE_DISABLE') {
        $savedEnv[$name] = [Environment]::GetEnvironmentVariable($name, 'Process')
    }
    $listener = New-Object System.Net.Sockets.TcpListener([System.Net.IPAddress]::Loopback, 0)
    $listener.Start()
    $port = $listener.LocalEndpoint.Port
    $listener.Stop()
    $env:RONA_PERF = '1'
    $env:RONA_PERF_LOG = '1'
    $env:RONA_NO_SPLASH = '1'
    $env:RONA_AUTOSAVE_DISABLE = '1'
    $env:RONA_MCP_PORT = "$port"
    $env:RONA_CACHE_DIR = $cache
    Remove-Item Env:RONA_SMOKE -ErrorAction SilentlyContinue

    function Send-Mcp([int]$p, [hashtable]$request) {
        $client = New-Object System.Net.Sockets.TcpClient
        try {
            $client.Connect('127.0.0.1', $p)
            $stream = $client.GetStream()
            $utf8 = New-Object System.Text.UTF8Encoding($false)
            $writer = New-Object System.IO.StreamWriter($stream, $utf8)
            $writer.AutoFlush = $true
            $reader = New-Object System.IO.StreamReader($stream, $utf8)
            $writer.WriteLine(($request | ConvertTo-Json -Compress -Depth 8))
            $line = $reader.ReadLine()
            if (-not $line) { throw 'empty MCP response' }
            return $line | ConvertFrom-Json
        } finally { $client.Close() }
    }
    function Wait-Port([int]$p, [int]$seconds) {
        $deadline = (Get-Date).AddSeconds($seconds)
        while ((Get-Date) -lt $deadline) {
            $client = New-Object System.Net.Sockets.TcpClient
            try {
                $task = $client.ConnectAsync('127.0.0.1', $p)
                if ($task.Wait(200) -and $client.Connected) { return $true }
            } catch { } finally { $client.Close() }
            Start-Sleep -Milliseconds 250
        }
        return $false
    }
    $app = $null; $framesBefore = 0; $framesAfter = 0; $elapsedSec = 0.0; $assets = @()
    $previousEnabled = $false
    $metricsRaw = @{}
    $nodeRaw = @{}
    try {
        Write-Host "Launching RONA live benchmark ($Project) for $DurationSec s..."
        $app = Start-Process -FilePath $Exe -ArgumentList ('"' + $Project + '"') -PassThru `
            -RedirectStandardOutput $outPath -RedirectStandardError $errPath
        if (-not (Wait-Port $port $TimeoutSec)) { throw "RONA did not expose MCP port $port within $TimeoutSec s" }
        $openDeadline = (Get-Date).AddSeconds($TimeoutSec)
        while ((Get-Date) -lt $openDeadline) {
            if (Test-Path $errPath) {
                $errText = Get-Content $errPath -Raw -ErrorAction SilentlyContinue
                if ($errText -match 'rona: open failed') { throw "RONA failed to open project" }
                if ($errText -match 'rona: opened ') { break }
            }
            Start-Sleep -Milliseconds 100
        }
        Start-Sleep -Milliseconds 500
        try {
            $prevStatus = Send-Mcp $port @{ method = 'video.status' }
            if ($null -ne $prevStatus.enabled) { $previousEnabled = [bool]$prevStatus.enabled }
        } catch { }
        $null = Send-Mcp $port @{ method = 'video.set_output'; enabled = $true }
        Start-Sleep -Milliseconds 600
        $before = Send-Mcp $port @{ method = 'video.status' }
        $framesBefore = [int]$before.frames
        foreach ($layer in 0, 1, 2, 3) {
            $tr = Send-Mcp $port @{ method = 'composition.trigger'; layer = $layer; column = 0 }
            if ($tr.triggered) { $assets += "layer$layer.col0" }
        }
        $sw = [System.Diagnostics.Stopwatch]::StartNew()
        Start-Sleep -Seconds $DurationSec
        $sw.Stop(); $elapsedSec = $sw.Elapsed.TotalSeconds
        $after = Send-Mcp $port @{ method = 'video.status' }
        $framesAfter = [int]$after.frames
    } finally {
        if ($app -and -not $app.HasExited) {
            try { $null = Send-Mcp $port @{ method = 'video.set_output'; enabled = $previousEnabled } } catch { }
        }
        if ($app) {
            try {
                if (-not $app.HasExited) {
                    $null = $app.CloseMainWindow()
                    if (-not $app.WaitForExit(4000)) {
                        Stop-Process -Id $app.Id -Force -ErrorAction SilentlyContinue
                    }
                }
            } catch { }
        }
        Start-Sleep -Milliseconds 300
        foreach ($name in $savedEnv.Keys) {
            if ($null -eq $savedEnv[$name]) { Remove-Item "Env:$name" -ErrorAction SilentlyContinue }
            else { [Environment]::SetEnvironmentVariable($name, $savedEnv[$name], 'Process') }
        }
        if (-not $KeepCache -and (Test-Path $cache)) { Remove-Item $cache -Recurse -Force -ErrorAction SilentlyContinue }
    }

    $perfSamples = 0
    if (Test-Path $errPath) {
        foreach ($line in Get-Content $errPath) {
            if ($line -match '^rona-perf\s+(.*)$') {
                $perfSamples++
                $tokens = $Matches[1] -split '\s+'
                foreach ($tok in $tokens) {
                    if ($tok -notmatch '^([A-Za-z0-9_]+)=(.+)$') { continue }
                    $key = $Matches[1]; $val = $Matches[2]
                    if (-not $metricsRaw.ContainsKey($key)) { $metricsRaw[$key] = New-Object System.Collections.ArrayList }
                    if ($val -match '^([-0-9.eE+]+)/([-0-9.eE+]+)/([-0-9.eE+]+)$') {
                        [void]$metricsRaw[$key].Add(@([double]$Matches[1], [double]$Matches[2], [double]$Matches[3]))
                    } else {
                        $num = 0.0
                        if ([double]::TryParse($val, [Globalization.NumberStyles]::Float, [Globalization.CultureInfo]::InvariantCulture, [ref]$num)) {
                            [void]$metricsRaw[$key].Add($num)
                        }
                    }
                }
            }
            if ($line -match '\[([A-Za-z0-9_]+)\s+p50=([0-9.]+)\s+p95=([0-9.]+)\s+max=([0-9.]+)\]') {
                $name = $Matches[1]
                if (-not $nodeRaw.ContainsKey($name)) { $nodeRaw[$name] = New-Object System.Collections.ArrayList }
                [void]$nodeRaw[$name].Add(@([double]$Matches[2], [double]$Matches[3], [double]$Matches[4]))
            }
        }
    }
    $metrics = @{}
    foreach ($key in $metricsRaw.Keys) {
        $items = @($metricsRaw[$key])
        if ($items.Count -eq 0) { continue }
        if ($items[0] -is [array]) {
            $p50s = [double[]]($items | ForEach-Object { $_[0] })
            $p95s = [double[]]($items | ForEach-Object { $_[1] })
            $maxs = [double[]]($items | ForEach-Object { $_[2] })
            $metrics[$key] = [pscustomobject]@{
                samples = $items.Count
                p50 = Get-Median $p50s
                p95 = Get-Median $p95s
                max = Get-Median $maxs
                worstP95 = ($p95s | Measure-Object -Maximum).Maximum
                worstMax = ($maxs | Measure-Object -Maximum).Maximum
            }
        } else {
            $vals = [double[]]$items
            $metrics[$key] = [pscustomobject]@{
                samples = $items.Count
                median = Get-Median $vals
                max = ($vals | Measure-Object -Maximum).Maximum
            }
        }
    }
    $nodes = @{}
    foreach ($name in $nodeRaw.Keys) {
        $items = @($nodeRaw[$name])
        $p50s = [double[]]($items | ForEach-Object { $_[0] })
        $p95s = [double[]]($items | ForEach-Object { $_[1] })
        $maxs = [double[]]($items | ForEach-Object { $_[2] })
        $nodes[$name] = [pscustomobject]@{
            samples = $items.Count
            p50 = Get-Median $p50s
            p95 = Get-Median $p95s
            max = Get-Median $maxs
            worstP95 = ($p95s | Measure-Object -Maximum).Maximum
        }
    }
    $framesDelta = [math]::Max(0, $framesAfter - $framesBefore)
    $live = [pscustomobject]@{
        project = (Split-Path -Leaf $Project)
        durationSec = $DurationSec
        elapsedSec = [math]::Round($elapsedSec, 2)
        framesBefore = $framesBefore
        framesAfter = $framesAfter
        framesDelta = $framesDelta
        measuredFps = if ($elapsedSec -gt 0) { [math]::Round($framesDelta / $elapsedSec, 1) } else { 0 }
        perfSamples = $perfSamples
        triggered = $assets
        metrics = $metrics
        nodes = $nodes
        stderrLog = $errPath
    }
    Write-Host ("Live benchmark: perfSamples={0} frames={1}->{2} ({3} fps) triggered={4}" -f $perfSamples, $framesBefore, $framesAfter, $live.measuredFps, ($assets -join ','))
    foreach ($key in 'ui','frame','comp','prev','node','upload','audio','nodeaudio','wake') {
        if ($metrics.ContainsKey($key)) {
            $m = $metrics[$key]
            Write-Host ("  {0,-10} p50={1,7:F2} ms  p95={2,7:F2} ms  max={3,8:F2} ms" -f $key, $m.p50, $m.p95, $m.max)
        }
    }
    if ($nodes.Count -gt 0) {
        Write-Host "  top nodes:"
        $nodes.GetEnumerator() | Sort-Object { $_.Value.p95 } -Descending | Select-Object -First 8 | ForEach-Object {
            Write-Host ("    {0,-28} p50={1,6:F2} p95={2,6:F2} max={3,7:F2} ms" -f $_.Key, $_.Value.p50, $_.Value.p95, $_.Value.max)
        }
    }
}

$evaluation = $null
if ($live) {
    $budgets = [ordered]@{ ui = 5.0; comp = 8.0; node = 8.0; upload = 4.0; audio = 3.2; nodeaudio = 3.2; wake = 3.0; frame = 20.0 }
    $checks = @()
    foreach ($key in $budgets.Keys) {
        if (-not $live.metrics.ContainsKey($key)) { continue }
        $p95 = [double]$live.metrics[$key].p95
        if ($p95 -le 0.0001) { continue }
        $budget = [double]$budgets[$key]
        $status = if ($p95 -le $budget) { 'PASS' } elseif ($p95 -le $budget * 1.5) { 'WARN' } else { 'FAIL' }
        $checks += [pscustomobject]@{ metric = $key; p95Ms = [math]::Round($p95, 2); budgetMs = $budget; status = $status }
    }
    if ($live.metrics.ContainsKey('xrun')) {
        $xr = [double]$live.metrics['xrun'].max
        $checks += [pscustomobject]@{ metric = 'xrun'; p95Ms = $xr; budgetMs = 0.0; status = if ($xr -le 0.0) { 'PASS' } else { 'FAIL' } }
    }
    $overall = 'PASS'
    if (@($checks | Where-Object { $_.status -eq 'FAIL' }).Count -gt 0) { $overall = 'FAIL' }
    elseif (@($checks | Where-Object { $_.status -eq 'WARN' }).Count -gt 0) { $overall = 'WARN' }
    $evaluation = [pscustomobject]@{ overall = $overall; checks = $checks }
    Write-Host "Evaluation: $overall"
    foreach ($c in $checks) { Write-Host ("  [{0}] {1,-10} p95={2,7:F2} / budget {3,5:F2}" -f $c.status, $c.metric, $c.p95Ms, $c.budgetMs) }
}
$report = [pscustomobject]@{
    schema = 'rona-benchmark/1'
    generatedAt = (Get-Date).ToString('o')
    gitCommit = $gitCommit
    host = [pscustomobject]@{
        cpu = $cpuName; cores = $cpuCores; threads = $cpuThreads; ramGb = $ramGb; gpu = $gpuName; os = $osName
    }
    micro = $micro
    live = $live
    evaluation = $evaluation
}
$report | ConvertTo-Json -Depth 12 | Set-Content -Path $resultPath -Encoding UTF8
Write-Host "Benchmark JSON: $resultPath"
if (Test-Path $microPath) { Remove-Item $microPath -Force -ErrorAction SilentlyContinue }
