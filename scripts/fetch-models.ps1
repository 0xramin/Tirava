param(
    [string]$Model = "fa",
    [switch]$WithLid,
    [switch]$WithPara,
    [switch]$Force
)

$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
$ModelsDir = Join-Path $Root "models"
$BaseUrl = "https://raw.githubusercontent.com/dkaraush/tinyasr/main/models"

New-Item -ItemType Directory -Force -Path $ModelsDir | Out-Null

function Expand-GzipFile {
    param(
        [string]$GzPath,
        [string]$OutPath
    )
    $inStream = [System.IO.File]::OpenRead($GzPath)
    try {
        $gzStream = New-Object System.IO.Compression.GZipStream($inStream, [System.IO.Compression.CompressionMode]::Decompress)
        try {
            $outStream = [System.IO.File]::Create($OutPath)
            try {
                $gzStream.CopyTo($outStream)
            } finally {
                $outStream.Dispose()
            }
        } finally {
            $gzStream.Dispose()
        }
    } finally {
        $inStream.Dispose()
    }
}

function Get-ModelAsset {
    param(
        [string]$FileName
    )
    $outPath = Join-Path $ModelsDir $FileName
    if (-not $Force -and (Test-Path $outPath)) {
        Write-Host "$FileName already present" -ForegroundColor DarkGray
        return
    }
    $gzName = "$FileName.gz"
    $gzPath = Join-Path $ModelsDir $gzName
    $url = "$BaseUrl/$gzName"

    Write-Host "Downloading $gzName..." -ForegroundColor Cyan
    Invoke-WebRequest -Uri $url -OutFile $gzPath -UseBasicParsing

    Write-Host "Extracting $FileName..." -ForegroundColor Cyan
    $tmpPath = "$outPath.tmp"
    try {
        Expand-GzipFile -GzPath $gzPath -OutPath $tmpPath
        Move-Item -Force -Path $tmpPath -Destination $outPath
        Remove-Item -Force -Path $gzPath
    } catch {
        if (Test-Path $tmpPath) { Remove-Item -Force $tmpPath }
        throw
    }

    $sizeMb = [Math]::Round((Get-Item $outPath).Length / 1MB, 2)
    Write-Host "Ready: $outPath ($sizeMb MiB)" -ForegroundColor Green
}

Get-ModelAsset -FileName "$Model.tzf"
Get-ModelAsset -FileName "silero_vad.onnx"

if ($WithLid) {
    Get-ModelAsset -FileName "tinylid.bin"
}
if ($WithPara) {
    Get-ModelAsset -FileName "tinypar.tpar"
}

Write-Host "Models ready in $ModelsDir" -ForegroundColor Green
