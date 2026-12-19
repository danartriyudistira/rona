param(
    [Parameter(Mandatory=$true)][string]$File,
    [int]$Port = 18400
)
$root = Join-Path $env:LOCALAPPDATA 'Rona\svg-editor\svgedit\dist\editor'
if (-not (Test-Path (Join-Path $root 'Editor.js'))) { throw "SVG-Edit build not found. Run launch-svg-edit.ps1 setup first." }
$resolved = [System.IO.Path]::GetFullPath($File)
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$bridge = Join-Path $repo 'tools\svg_live_server.py'
$python = (Get-Command python.exe -ErrorAction Stop).Source
Start-Process -FilePath $python -ArgumentList @('"'+$bridge+'"','--root','"'+$root+'"','--port',$Port,'--file','"'+$resolved+'"') -WorkingDirectory $repo -WindowStyle Hidden -PassThru | Out-Null
Start-Sleep -Milliseconds 700
Start-Process ("http://127.0.0.1:{0}/rona-live.html?file={1}" -f $Port, [uri]::EscapeDataString($resolved))
