param(
    [string]$ShaderDir = 'C:\Users\holut\Documents\SYNTETIKA\syntetika-visual\shaders',
    [int]$Limit = 0,
    [string]$Report = '',
    [string]$Only = '',
    [switch]$SaveFailures
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$tools = Join-Path $repo 'vendor\tools\bin'
$glslang = Join-Path $tools 'glslang.exe'
$spirvCross = Join-Path $tools 'spirv-cross.exe'
if (-not (Test-Path $glslang) -or -not (Test-Path $spirvCross)) {
    throw "shader tools missing; run scripts/bootstrap-shadertools.ps1"
}

$work = Join-Path $env:TEMP 'isf-probe'
New-Item -ItemType Directory -Force -Path $work | Out-Null

$files = Get-ChildItem $ShaderDir -Recurse -Filter *.fs -File | Sort-Object FullName
if ($Only) { $files = $files | Where-Object { $_.Name -like $Only } }
if ($Limit -gt 0) { $files = $files | Select-Object -First $Limit }

function Get-Prelude($json, $body) {
    $sb = New-Object System.Text.StringBuilder
    [void]$sb.AppendLine('#version 450')
    [void]$sb.AppendLine('layout(location = 0) out vec4 fragColor;')
    if ($body -notmatch 'uniform\s+vec2\s+RENDERSIZE') { [void]$sb.AppendLine('uniform vec2 RENDERSIZE;') }
    if ($body -notmatch 'uniform\s+float\s+TIME\b|#define\s+TIME\b') { [void]$sb.AppendLine('uniform float TIME;') }
    if ($body -notmatch 'uniform\s+float\s+TIMEDELTA') { [void]$sb.AppendLine('uniform float TIMEDELTA;') }
    if ($body -notmatch 'uniform\s+int\s+FRAMEINDEX') { [void]$sb.AppendLine('uniform int FRAMEINDEX;') }
    if ($body -notmatch 'uniform\s+int\s+PASSINDEX') { [void]$sb.AppendLine('uniform int PASSINDEX;') }
    [void]$sb.AppendLine('uniform float DATE; uniform float SECONDS;')

    # ISF audio built-ins some generators rely on.
    foreach ($n in 'audioBass', 'audioMid', 'audioHigh', 'audioLevel', 'audioBeat',
                   'audioBeatPhase', 'audioSpectralCentroid') {
        if ($body -notmatch "uniform\s+float\s+$n\b") { [void]$sb.AppendLine("uniform float $n;") }
    }
    if ($body -match 'sampleFFT|sampleWaveform') {
        [void]$sb.AppendLine('uniform sampler2D isf_audioFFT;')
        [void]$sb.AppendLine('float sampleFFT(float x) { return texture(isf_audioFFT, vec2(clamp(x, 0.0, 1.0), 0.3)).r; }')
        [void]$sb.AppendLine('float sampleWaveform(float x) { return texture(isf_audioFFT, vec2(clamp(x, 0.0, 1.0), 0.7)).r * 2.0 - 1.0; }')
    }

    [void]$sb.AppendLine('vec2 isf_FragNormCoord;')
    [void]$sb.AppendLine('#define vv_FragNormCoord isf_FragNormCoord')
    [void]$sb.AppendLine('#define IMG_THIS_PIXEL(t) texture(t, isf_FragNormCoord)')
    [void]$sb.AppendLine('#define IMG_NORM_PIXEL(t, uv) texture(t, uv)')
    [void]$sb.AppendLine('#define IMG_PIXEL(t, p) texture(t, p / RENDERSIZE)')
    [void]$sb.AppendLine('#define IMG_SIZE(t) RENDERSIZE')
    [void]$sb.AppendLine('#define IMG_THIS_NORM_PIXEL(t) texture(t, isf_FragNormCoord)')

    foreach ($i in $json.INPUTS) {
        $name = $i.NAME
        if (-not $name) { continue }
        switch ($i.TYPE) {
            'float'   { [void]$sb.AppendLine("uniform float $name;") }
            'bool'    { [void]$sb.AppendLine("uniform bool $name;") }
            'long'    { [void]$sb.AppendLine("uniform int $name;") }
            'color'   { [void]$sb.AppendLine("uniform vec4 $name;") }
            'point2D' { [void]$sb.AppendLine("uniform vec2 $name;") }
            'image'   { [void]$sb.AppendLine("uniform sampler2D $name;") }
            'audioFFT'{ [void]$sb.AppendLine("uniform sampler2D $name;") }
            'audio'   { [void]$sb.AppendLine("uniform float ${name}[512];") }
            default   { [void]$sb.AppendLine("uniform float $name;") }
        }
    }
    # Persistent buffers and pass targets are samplers the shader body expects.
    $declared = @{}
    foreach ($i in $json.INPUTS) { if ($i.NAME) { $declared[$i.NAME] = $true } }
    $buffers = @()
    if ($json.PERSISTENT_BUFFERS) { $buffers += $json.PERSISTENT_BUFFERS }
    if ($json.PASSES) {
        $buffers += @($json.PASSES | ForEach-Object { $_.TARGET } | Where-Object { $_ })
    }
    foreach ($b in ($buffers | Sort-Object -Unique)) {
        if (-not $declared.ContainsKey($b)) {
            [void]$sb.AppendLine("uniform sampler2D $b;")
            $declared[$b] = $true
        }
    }

    return $sb.ToString()
}

$total = 0; $ok = 0; $fail = 0; $noHeader = 0; $hlslOk = 0
$errors = @{}
$failed = @()
$frag = Join-Path $work 'probe.frag'
$spv = Join-Path $work 'probe.spv'
$stdout = Join-Path $work 'stdout.txt'
$stderr = Join-Path $work 'stderr.txt'

function Invoke-Tool([string]$exe, [string[]]$arguments) {
    $p = Start-Process -FilePath $exe -ArgumentList $arguments -NoNewWindow -Wait -PassThru `
        -RedirectStandardOutput $script:stdout -RedirectStandardError $script:stderr
    $text = ''
    if (Test-Path $script:stdout) { $text += (Get-Content $script:stdout -Raw) }
    if (Test-Path $script:stderr) { $text += (Get-Content $script:stderr -Raw) }
    return @{ Code = $p.ExitCode; Text = $text }
}

foreach ($f in $files) {
    $total++
    $text = Get-Content $f.FullName -Raw
    $m = [regex]::Match($text, '(?s)^\s*/\*\s*(\{.*?\})\s*\*/')
    if (-not $m.Success) { $noHeader++; $failed += "$($f.Name): no JSON header"; continue }

    try { $json = $m.Groups[1].Value | ConvertFrom-Json }
    catch { $fail++; $failed += "$($f.Name): bad JSON"; continue }

    $body = $text.Substring($m.Index + $m.Length)
    $body = $body -replace 'gl_FragColor', 'fragColor'
    $body = $body -replace '\btexture2D\b', 'texture'
    $body = $body -replace '\btextureCube\b', 'texture'
    $body = $body -replace '\bcentroid\b', 'isf_centroid'
    $body = $body -replace '\bpatch\b', 'isf_patch'

    $src = (Get-Prelude $json $body) + $body
    Set-Content -Path $frag -Value $src -Encoding ASCII
    if (Test-Path $spv) { Remove-Item $spv -Force }

    $out = Invoke-Tool $glslang @('-G', '--target-env', 'opengl', '--auto-map-locations', '--auto-map-bindings', $frag, '-o', $spv)
    if ($out.Code -ne 0 -or -not (Test-Path $spv)) {
        $fail++
        $lines = $out.Text -split "`r?`n" | Where-Object { $_ -match 'ERROR|error' }
        $first = ($lines | Select-Object -First 1)
        if (-not $first) { $first = ($out.Text -split "`r?`n" | Where-Object { $_ } | Select-Object -First 1) }
        $key = ($first -replace '^.*?:\d+:\s*', '') -replace 'probe\.frag', ''
        if ($key.Length -gt 90) { $key = $key.Substring(0, 90) }
        if (-not $errors.ContainsKey($key)) { $errors[$key] = 0 }
        $errors[$key]++
        $failed += "$($f.Name): $first"
        if ($SaveFailures) {
            Copy-Item $frag (Join-Path $work ("fail-" + $f.Name + ".frag")) -Force
        }
        continue
    }

    $ok++
    $h = Invoke-Tool $spirvCross @('--hlsl', '--shader-model', '50', $spv)
    if ($h.Code -eq 0) { $hlslOk++ }
}

Write-Host ("total={0} spv_ok={1} hlsl_ok={2} fail={3} no_header={4}" -f $total, $ok, $hlslOk, $fail, $noHeader)
Write-Host "--- top errors ---"
$errors.GetEnumerator() | Sort-Object Value -Descending | Select-Object -First 12 | ForEach-Object {
    "{0,4}  {1}" -f $_.Value, $_.Key
}
if ($Report) {
    $failed | Set-Content $Report -Encoding UTF8
    Write-Host "details: $Report"
}
