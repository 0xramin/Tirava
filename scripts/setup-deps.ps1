param(
    [switch]$Force
)

$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
$ThirdParty = Join-Path $Root "third_party"

New-Item -ItemType Directory -Force -Path $ThirdParty | Out-Null

# 1. Sparse-clone dkaraush/tinyasr (skip ~1.4 GB models/ directory)
$TinyAsrDir = Join-Path $ThirdParty "tinyasr"
if ($Force -and (Test-Path $TinyAsrDir)) {
    Write-Host "Removing existing tinyasr checkout..." -ForegroundColor Yellow
    Remove-Item -Recurse -Force $TinyAsrDir
}
if (-not (Test-Path (Join-Path $TinyAsrDir "Cargo.toml"))) {
    Write-Host "Sparse-cloning dkaraush/tinyasr..." -ForegroundColor Cyan
    git clone --filter=blob:none --no-checkout --depth=1 https://github.com/dkaraush/tinyasr.git $TinyAsrDir
    if ($LASTEXITCODE -ne 0) { throw "git clone failed for dkaraush/tinyasr" }

    Push-Location $TinyAsrDir
    try {
        git sparse-checkout set Cargo.toml LICENSE README.md include src
        if ($LASTEXITCODE -ne 0) { throw "git sparse-checkout set failed" }
        git checkout
        if ($LASTEXITCODE -ne 0) { throw "git checkout failed" }
    } finally {
        Pop-Location
    }
} else {
    Write-Host "tinyasr already present at $TinyAsrDir (use -Force to re-clone)" -ForegroundColor DarkGray
}

# 2. Download miniaudio.h (single-header C audio library with WASAPI + WAV/MP3/FLAC decoding)
$MiniaudioDir = Join-Path $ThirdParty "miniaudio"
$MiniaudioHeader = Join-Path $MiniaudioDir "miniaudio.h"
New-Item -ItemType Directory -Force -Path $MiniaudioDir | Out-Null
if ($Force -or -not (Test-Path $MiniaudioHeader)) {
    Write-Host "Downloading miniaudio.h..." -ForegroundColor Cyan
    Invoke-WebRequest -Uri "https://raw.githubusercontent.com/mackron/miniaudio/master/miniaudio.h" -OutFile $MiniaudioHeader -UseBasicParsing
} else {
    Write-Host "miniaudio.h already present" -ForegroundColor DarkGray
}

# 3. Download yyjson (fast C99 JSON parser, zero dependencies)
$YyjsonDir = Join-Path $ThirdParty "yyjson"
$YyjsonHeader = Join-Path $YyjsonDir "yyjson.h"
$YyjsonSource = Join-Path $YyjsonDir "yyjson.c"
New-Item -ItemType Directory -Force -Path $YyjsonDir | Out-Null
if ($Force -or -not (Test-Path $YyjsonHeader)) {
    Write-Host "Downloading yyjson.h..." -ForegroundColor Cyan
    Invoke-WebRequest -Uri "https://raw.githubusercontent.com/ibireme/yyjson/master/src/yyjson.h" -OutFile $YyjsonHeader -UseBasicParsing
} else {
    Write-Host "yyjson.h already present" -ForegroundColor DarkGray
}
if ($Force -or -not (Test-Path $YyjsonSource)) {
    Write-Host "Downloading yyjson.c..." -ForegroundColor Cyan
    Invoke-WebRequest -Uri "https://raw.githubusercontent.com/ibireme/yyjson/master/src/yyjson.c" -OutFile $YyjsonSource -UseBasicParsing
} else {
    Write-Host "yyjson.c already present" -ForegroundColor DarkGray
}

# 4. Sparse-clone yappologistic/CUI (skip docs, examples, tests, web)
$CuiDir = Join-Path $ThirdParty "CUI"
if ($Force -and (Test-Path $CuiDir)) {
    Write-Host "Removing existing CUI checkout..." -ForegroundColor Yellow
    Remove-Item -Recurse -Force $CuiDir
}
if (-not (Test-Path (Join-Path $CuiDir "CMakeLists.txt"))) {
    Write-Host "Sparse-cloning yappologistic/CUI..." -ForegroundColor Cyan
    git clone --filter=blob:none --no-checkout --depth=1 https://github.com/yappologistic/CUI.git $CuiDir
    if ($LASTEXITCODE -ne 0) { throw "git clone failed for yappologistic/CUI" }

    Push-Location $CuiDir
    try {
        git sparse-checkout set cmake include src assets third_party
        if ($LASTEXITCODE -ne 0) { throw "git sparse-checkout set failed for CUI" }
        git checkout
        if ($LASTEXITCODE -ne 0) { throw "git checkout failed for CUI" }
    } finally {
        Pop-Location
    }
} else {
    Write-Host "CUI already present at $CuiDir (use -Force to re-clone)" -ForegroundColor DarkGray
}

Write-Host "All dependencies are ready in $ThirdParty" -ForegroundColor Green
