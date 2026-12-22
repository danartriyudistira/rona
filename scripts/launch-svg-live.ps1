param(
    [Parameter(Mandatory=$true)][string]$File,
    [int]$Port = 18400,
    [string]$Background = '',
    [switch]$NoBrowser
)
$root = Join-Path $env:LOCALAPPDATA 'Rona\svg-editor\svgedit\dist\editor'
if (-not (Test-Path (Join-Path $root 'Editor.js'))) { throw "SVG-Edit build not found. Run launch-svg-edit.ps1 setup first." }
$resolved = [System.IO.Path]::GetFullPath($File)
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$bridge = Join-Path $repo 'tools\svg_live_server.py'
$python = (Get-Command python.exe -ErrorAction Stop).Source

# Stop stale live SVG bridges from earlier RONA sessions so the fresh host page is served.
Get-CimInstance Win32_Process -Filter "Name='python.exe'" -ErrorAction SilentlyContinue |
    Where-Object { $_.CommandLine -match 'svg_live_server\.py' } |
    ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
Start-Sleep -Milliseconds 250

$server = Start-Process -FilePath $python -ArgumentList @('"'+$bridge+'"','--root','"'+$root+'"','--port',$Port,'--file','"'+$resolved+'"') -WorkingDirectory $repo -WindowStyle Hidden -PassThru

$ready = $false
for ($i = 0; $i -lt 40; $i++) {
    if ($server.HasExited) { throw "RONA live SVG bridge exited before opening port $Port." }
    try {
        $client = New-Object System.Net.Sockets.TcpClient
        $async = $client.BeginConnect('127.0.0.1', $Port, $null, $null)
        if ($async.AsyncWaitHandle.WaitOne(150) -and $client.Connected) {
            $client.EndConnect($async)
            $client.Close()
            $ready = $true
            break
        }
        $client.Close()
    } catch {}
    Start-Sleep -Milliseconds 150
}
if (-not $ready) { throw "RONA live SVG bridge did not listen on port $Port." }

if (-not $NoBrowser) {
    $url = "http://127.0.0.1:{0}/rona-live.html?file={1}" -f $Port, [uri]::EscapeDataString($resolved)
    if ($Background) {
        $url += "&bkgd=" + [uri]::EscapeDataString($Background)
    }
    Start-Process $url
}
