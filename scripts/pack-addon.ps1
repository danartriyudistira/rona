param(
  [Parameter(Mandatory = $true)][string]$AddonDir,
  [string]$OutDir = ""
)

$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
if (-not [System.IO.Path]::IsPathRooted($AddonDir)) {
  $AddonDir = Join-Path $repo $AddonDir
}
$AddonDir = (Resolve-Path $AddonDir).Path
$manifestPath = Join-Path $AddonDir "rona-addon.json"
if (-not (Test-Path $manifestPath)) {
  throw "rona-addon.json not found in $AddonDir"
}
$manifest = Get-Content -Raw -Encoding UTF8 $manifestPath | ConvertFrom-Json
$id = [string]$manifest.id
$version = [string]$manifest.version
if ([string]::IsNullOrWhiteSpace($id) -or [string]::IsNullOrWhiteSpace($version)) {
  throw "manifest requires id and version"
}
if ([string]::IsNullOrWhiteSpace($OutDir)) {
  # Packaged add-ons live in the repository `addons/` folder; the bundled catalog
  # references them by their raw GitHub URL on main.
  $OutDir = Join-Path $repo "addons"
}
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$zipPath = Join-Path $OutDir ("{0}-{1}.zip" -f $id, $version)
if (Test-Path $zipPath) { Remove-Item -Force $zipPath }
# Compress the contents of the addon folder so rona-addon.json sits at the ZIP root.
$items = Get-ChildItem -Path $AddonDir -Force | ForEach-Object { $_.FullName }
Compress-Archive -Path $items -DestinationPath $zipPath -CompressionLevel Optimal
$hash = (Get-FileHash -Algorithm SHA256 $zipPath).Hash.ToLowerInvariant()
Write-Host "Add-on ZIP: $zipPath"
Write-Host "SHA-256:    $hash"
