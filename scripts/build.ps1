param(
    [switch]$Native,
    [ValidateSet("Release", "Debug", "RelWithDebInfo", "MinSizeRel")]
    [string]$Config = "Release",
    [switch]$Clean
)

$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
$BackendDir = Join-Path $Root "third_party\tinyasr"
$BuildDir = Join-Path $Root "build"

# 1. Ensure third-party deps are present
if (-not (Test-Path (Join-Path $BackendDir "Cargo.toml")) -or
    -not (Test-Path (Join-Path $Root "third_party\miniaudio\miniaudio.h")) -or
    -not (Test-Path (Join-Path $Root "third_party\yyjson\yyjson.c")) -or
    -not (Test-Path (Join-Path $Root "third_party\CUI\CMakeLists.txt"))) {
    & (Join-Path $PSScriptRoot "setup-deps.ps1")
}

# 2. Import MSVC x64 developer environment via vswhere + VsDevCmd.bat
if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path $vswhere)) {
        throw "vswhere.exe not found. Install Visual Studio 2022 with C++ Build Tools."
    }
    $vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vsPath) {
        throw "Visual Studio with VC x64 tools not found."
    }
    $vsDevCmd = Join-Path $vsPath "Common7\Tools\VsDevCmd.bat"
    if (-not (Test-Path $vsDevCmd)) {
        throw "VsDevCmd.bat not found at $vsDevCmd"
    }
    Write-Host "Importing MSVC environment from $vsPath..." -ForegroundColor Cyan
    $envDump = cmd.exe /c "`"$vsDevCmd`" -arch=amd64 -host_arch=amd64 -no_logo && set"
    if ($LASTEXITCODE -ne 0) { throw "VsDevCmd.bat failed" }
    foreach ($line in $envDump) {
        if ($line -match "^([^=]+)=(.*)$") {
            [System.Environment]::SetEnvironmentVariable($Matches[1], $Matches[2], "Process")
        }
    }
}

# 3. Clean build directory if requested
if ($Clean -and (Test-Path $BuildDir)) {
    Write-Host "Cleaning $BuildDir..." -ForegroundColor Yellow
    Remove-Item -Recurse -Force $BuildDir
}

# 4. Build speech backend static library (c-api)
Write-Host "Building speech backend staticlib (release, c-api)..." -ForegroundColor Cyan
Push-Location $BackendDir
try {
    $prevRustFlags = $env:RUSTFLAGS
    if ($Native) {
        $env:RUSTFLAGS = "-C target-cpu=native"
        Write-Host "Using RUSTFLAGS=$env:RUSTFLAGS" -ForegroundColor Yellow
    }
    cargo build --release --features c-api
    if ($LASTEXITCODE -ne 0) { throw "cargo build failed" }
    $env:RUSTFLAGS = $prevRustFlags
} finally {
    Pop-Location
}

$BackendLib = Join-Path $BackendDir "target\release\tinyasr.lib"
if (-not (Test-Path $BackendLib)) {
    throw "Expected backend library at $BackendLib was not generated."
}

# 5. Configure and build pure C99 Tirava project via CMake + Ninja
Write-Host "Configuring Tirava CMake ($Config)..." -ForegroundColor Cyan
cmake -S $Root -B $BuildDir -G Ninja "-DCMAKE_BUILD_TYPE=$Config"
if ($LASTEXITCODE -ne 0) { throw "cmake configure failed" }

Write-Host "Building Tirava targets..." -ForegroundColor Cyan
cmake --build $BuildDir
if ($LASTEXITCODE -ne 0) { throw "cmake build failed" }

$CliPath = Join-Path $BuildDir "tirava-cli.exe"
$GuiPath = Join-Path $BuildDir "Tirava.exe"
Write-Host "Tirava build succeeded:" -ForegroundColor Green
Write-Host "  GUI : $GuiPath" -ForegroundColor Green
Write-Host "  CLI : $CliPath" -ForegroundColor Green
