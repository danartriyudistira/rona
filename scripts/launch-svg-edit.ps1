param(
    [int]$Port = 18400
)

$dist = Join-Path $env:LOCALAPPDATA 'Rona\svg-editor\svgedit\dist\editor'
if (-not (Test-Path (Join-Path $dist 'index.html'))) {
    throw "SVG-Edit build not found at $dist. Build it outside RONA first with npm ci; npm run build."
}

$server = Start-Process -FilePath 'python' -ArgumentList @('-m', 'http.server', $Port, '--directory', $dist) -PassThru
Start-Sleep -Milliseconds 700
Start-Process "http://127.0.0.1:$Port/index.html"
Write-Output "SVG-Edit running at http://127.0.0.1:$Port/index.html (PID $($server.Id))"
