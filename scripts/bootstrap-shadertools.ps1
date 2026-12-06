param(
    [string]$GlslangVersion = '16.7.0',
    [switch]$Force
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$tools = Join-Path $repo 'vendor\tools'
$dl = Join-Path $repo 'vendor\download'
$binDir = Join-Path $tools 'bin'
New-Item -ItemType Directory -Force -Path $tools, $dl, $binDir | Out-Null

# glslang 16.x ships a single CLI called glslang.exe (formerly glslangValidator.exe).
$glslang = Join-Path $binDir 'glslang.exe'
$spirvCross = Join-Path $binDir 'spirv-cross.exe'

if ((Test-Path $glslang) -and (Test-Path $spirvCross) -and -not $Force) {
    Write-Host "shader tools already prepared (use -Force to refresh)"
    exit 0
}

# --- glslang: official Windows x64 release ---------------------------------
if (-not (Test-Path $glslang)) {
    $zip = Join-Path $dl "glslang-$GlslangVersion-windows-x86_64-release.zip"
    if (-not (Test-Path $zip)) {
        $url = "https://github.com/KhronosGroup/glslang/releases/download/$GlslangVersion/glslang-$GlslangVersion-windows-x86_64-release.zip"
        Write-Host "Downloading $url"
        Invoke-WebRequest -Uri $url -OutFile $zip
    }
    $glslangDir = Join-Path $tools 'glslang'
    if (Test-Path $glslangDir) { Remove-Item $glslangDir -Recurse -Force }
    Expand-Archive -Path $zip -DestinationPath $glslangDir -Force

    $exe = Get-ChildItem $glslangDir -Recurse -Filter 'glslang*.exe' |
        Where-Object { $_.Name -ne 'glslangValidator.exe' } | Select-Object -First 1
    if (-not $exe) { $exe = Get-ChildItem $glslangDir -Recurse -Filter 'glslangValidator.exe' | Select-Object -First 1 }
    if (-not $exe) { throw "glslang CLI not found in the release zip" }
    Copy-Item $exe.FullName $glslang -Force
    Get-ChildItem $exe.Directory -Filter '*.dll' -ErrorAction SilentlyContinue |
        Copy-Item -Destination $binDir -Force
}

# --- SPIRV-Cross: build the CLI from source --------------------------------
if (-not (Test-Path $spirvCross)) {
    $src = Join-Path $tools 'spirv-cross-src'
    if (-not (Test-Path $src)) {
        git clone --depth 1 https://github.com/KhronosGroup/SPIRV-Cross.git $src
        if ($LASTEXITCODE -ne 0) { throw "git clone SPIRV-Cross failed" }
    }

    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    $vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'

    $build = Join-Path $tools 'spirv-cross-build'
    $bat = Join-Path $tools 'build-spirv-cross.bat'
    @(
        "call `"$vcvars`"",
        "cmake -S `"$src`" -B `"$build`" -G Ninja -DCMAKE_BUILD_TYPE=Release -DSPIRV_CROSS_ENABLE_TESTS=OFF -DSPIRV_CROSS_CLI=ON",
        'if errorlevel 1 exit /b 1',
        "cmake --build `"$build`" --target spirv-cross",
        'if errorlevel 1 exit /b 1'
    ) | Set-Content $bat -Encoding ASCII
    & cmd /c $bat
    if ($LASTEXITCODE -ne 0) { throw "SPIRV-Cross build failed" }

    $exe = Get-ChildItem $build -Recurse -Filter 'spirv-cross.exe' | Select-Object -First 1
    if (-not $exe) { throw "spirv-cross.exe was not produced" }
    Copy-Item $exe.FullName $spirvCross -Force
}

& $glslang --version 2>&1 | Select-Object -First 2
& $spirvCross --help 2>&1 | Select-Object -First 1
Write-Host "Shader tools ready: $binDir"
