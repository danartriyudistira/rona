param(
    [Parameter(Mandatory = $true)][string]$Shader,
    [Parameter(Mandatory = $true)][string]$Out
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$tools = Join-Path $repo 'vendor\tools\bin'
$glslang = Join-Path $tools 'glslang.exe'
$spirvCross = Join-Path $tools 'spirv-cross.exe'
$work = Join-Path $env:TEMP 'isf-to-effect'
New-Item -ItemType Directory -Force -Path $work | Out-Null

# --- ISF -> GLSL ----------------------------------------------------------
$text = Get-Content $Shader -Raw
$m = [regex]::Match($text, '(?s)^\s*/\*\s*(\{.*?\})\s*\*/')
if (-not $m.Success) { throw "no ISF JSON header in $Shader" }
$json = $m.Groups[1].Value | ConvertFrom-Json
$body = $text.Substring($m.Index + $m.Length)
$body = $body -replace 'gl_FragColor', 'fragColor'
$body = $body -replace '\btexture2D\b', 'texture'
$body = $body -replace '\btextureCube\b', 'texture'
$body = $body -replace '\bcentroid\b', 'isf_centroid'
$body = $body -replace '\bpatch\b', 'isf_patch'

$sb = New-Object System.Text.StringBuilder
[void]$sb.AppendLine('#version 450')
[void]$sb.AppendLine('layout(location = 0) out vec4 fragColor;')
if ($body -notmatch 'uniform\s+vec2\s+RENDERSIZE') { [void]$sb.AppendLine('uniform vec2 RENDERSIZE;') }
if ($body -notmatch 'uniform\s+float\s+TIME\b|#define\s+TIME\b') { [void]$sb.AppendLine('uniform float TIME;') }
if ($body -notmatch 'uniform\s+float\s+TIMEDELTA') { [void]$sb.AppendLine('uniform float TIMEDELTA;') }
if ($body -notmatch 'uniform\s+int\s+FRAMEINDEX') { [void]$sb.AppendLine('uniform int FRAMEINDEX;') }
if ($body -notmatch 'uniform\s+int\s+PASSINDEX') { [void]$sb.AppendLine('uniform int PASSINDEX;') }
[void]$sb.AppendLine('uniform float DATE; uniform float SECONDS;')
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
$declared = @{}
foreach ($i in $json.INPUTS) { if ($i.NAME) { $declared[$i.NAME] = $true } }
$buffers = @()
if ($json.PERSISTENT_BUFFERS) { $buffers += $json.PERSISTENT_BUFFERS }
if ($json.PASSES) { $buffers += @($json.PASSES | ForEach-Object { $_.TARGET } | Where-Object { $_ }) }
foreach ($b in ($buffers | Sort-Object -Unique)) {
    if (-not $declared.ContainsKey($b)) { [void]$sb.AppendLine("uniform sampler2D $b;") }
}

$frag = Join-Path $work 'shader.frag'
$spv = Join-Path $work 'shader.spv'
Set-Content -Path $frag -Value (($sb.ToString()) + $body) -Encoding ASCII

function Invoke-Tool([string]$exe, [string[]]$arguments) {
    $o = Join-Path $work 'stdout.txt'; $e = Join-Path $work 'stderr.txt'
    $p = Start-Process -FilePath $exe -ArgumentList $arguments -NoNewWindow -Wait -PassThru `
        -RedirectStandardOutput $o -RedirectStandardError $e
    $text = (Get-Content $o -Raw -ErrorAction SilentlyContinue) + (Get-Content $e -Raw -ErrorAction SilentlyContinue)
    return @{ Code = $p.ExitCode; Text = $text }
}

$r = Invoke-Tool $glslang @('-G', '--target-env', 'opengl', '--auto-map-locations', '--auto-map-bindings', $frag, '-o', $spv)
if ($r.Code -ne 0) { throw "glslang failed:`n$($r.Text)" }

$r = Invoke-Tool $spirvCross @('--hlsl', '--shader-model', '50', $spv)
if ($r.Code -ne 0) { throw "spirv-cross failed:`n$($r.Text)" }
$hlsl = $r.Text

# Carry ISF DEFAULT values into the HLSL declarations so parameters start sane.
foreach ($i in $json.INPUTS) {
    $n = $i.NAME
    if (-not $n -or $null -eq $i.DEFAULT) { continue }
    $d = $i.DEFAULT
    switch ($i.TYPE) {
        'float'   { $hlsl = $hlsl -replace "(?m)^uniform float $n;", "uniform float $n = $d;" }
        'long'    { $hlsl = $hlsl -replace "(?m)^uniform int $n;", "uniform int $n = $d;" }
        'bool'    { $b = if ($d) { 'true' } else { 'false' }; $hlsl = $hlsl -replace "(?m)^uniform bool $n;", "uniform bool $n = $b;" }
        'color'   { $c = "$($d[0]), $($d[1]), $($d[2]), $($d[3])"; $hlsl = $hlsl -replace "(?m)^uniform float4 $n;", "uniform float4 $n = float4($c);" }
        'point2D' { $c = "$($d[0]), $($d[1])"; $hlsl = $hlsl -replace "(?m)^uniform float2 $n;", "uniform float2 $n = float2($c);" }
    }
}

# --- HLSL -> OBS effect ---------------------------------------------------
# OBS's effect parser does not accept `static` globals.
$hlsl = $hlsl -replace '(?m)^static\s+', ''
# Drop the SPIR-V entry point; the OBS wrapper provides its own.
$hlsl = [regex]::Replace($hlsl, '(?s)\r?\nSPIRV_Cross_Output main\(.*\}\s*$', "`n")

# D3D rejects globals that are written (X3025). Inline frag_main into the pixel
# shader so gl_FragCoord/fragColor become locals.
$fm = [regex]::Match($hlsl, 'void frag_main\(\)\s*\{')
if ($fm.Success) {
    $start = $fm.Index + $fm.Length
    $depth = 1; $i = $start
    while ($i -lt $hlsl.Length -and $depth -gt 0) {
        $c = $hlsl[$i]
        if ($c -eq '{') { $depth++ } elseif ($c -eq '}') { $depth-- }
        $i++
    }
    if ($depth -eq 0) {
        $fnBody = $hlsl.Substring($start, ($i - 1) - $start)
        # Keep helpers declared before frag_main; drop the rest of the entry area.
        $head = $hlsl.Substring(0, $fm.Index)
        $tail = $hlsl.Substring($i)
        $hlsl = $head
        $hlsl = $hlsl -replace '(?m)^float4 gl_FragCoord;\s*$', ''
        $hlsl = $hlsl -replace '(?m)^float4 fragColor;\s*$', ''
        $fnBody = $fnBody -replace '(?m)^(\s*)return\s*;', '$1return fragColor;'
        $hlsl = $hlsl + "`n" + $tail
        $script:isfBody = $fnBody
    } else {
        throw "unbalanced braces in frag_main"
    }
} else {
    throw "frag_main not found in HLSL"
}

if (-not $script:isfBody) { throw "empty frag_main" }
if ($hlsl -notmatch 'uniform\s+float4x4\s+ViewProj') { $hlsl = "uniform float4x4 ViewProj;`n" + $hlsl }
if ($hlsl -notmatch 'uniform\s+float2\s+RENDERSIZE') { $hlsl = "uniform float2 RENDERSIZE;`n" + $hlsl }

$wrapper = @"

struct RonaVertInOut {
    float4 pos : POSITION;
    float2 uv  : TEXCOORD0;
};

RonaVertInOut VSRona(RonaVertInOut vert_in)
{
    RonaVertInOut vert_out;
    vert_out.pos = mul(float4(vert_in.pos.xyz, 1.0), ViewProj);
    vert_out.uv  = vert_in.uv;
    return vert_out;
}

float4 PSRona(RonaVertInOut vert_in) : TARGET
{
    float4 gl_FragCoord = float4(vert_in.uv * RENDERSIZE, 0.0, 1.0);
    float4 fragColor = float4(0.0, 0.0, 0.0, 1.0);
$($script:isfBody)
    return fragColor;
}

technique Draw
{
    pass
    {
        vertex_shader = VSRona(vert_in);
        pixel_shader  = PSRona(vert_in);
    }
}
"@

$dir = Split-Path -Parent $Out
if ($dir) { New-Item -ItemType Directory -Force -Path $dir | Out-Null }
Set-Content -Path $Out -Value ($hlsl + $wrapper) -Encoding ASCII
Write-Host "wrote $Out"
