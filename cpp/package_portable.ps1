$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
$Build = Join-Path $PSScriptRoot "build"
$Dist = Join-Path $Root "dist\MangaLore"
$Backend = Join-Path $Root "backend"
$RapidModels = Join-Path $Backend ".venv\Lib\site-packages\rapidocr\models"

Write-Host "[Package] Staging portable Windows PC app into $Dist ..."
if (Test-Path $Dist) { Remove-Item -Recurse -Force $Dist }
New-Item -ItemType Directory -Force -Path $Dist | Out-Null

# Core executable & runtime DLLs
foreach ($f in @(
    "MangaLore.exe",
    "WebView2Loader.dll",
    "MicrosoftEdgeWebview2Setup.exe",
    "onnxruntime.dll",
    "onnxruntime_providers_shared.dll",
    "pdfium.dll",
    "espeak-ng.dll"
)) {
    $src = Join-Path $Build $f
    if (Test-Path $src) { Copy-Item $src -Destination (Join-Path $Dist $f) -Force }
}

# Bundled offline UI, dictionaries, and eSpeak phoneme data
foreach ($d in @("ui", "assets", "espeak-ng-data")) {
    $src = Join-Path $Build $d
    if (Test-Path $src) { Copy-Item $src -Destination (Join-Path $Dist $d) -Recurse -Force }
}

# Bundled local ONNX models (100% self-contained, zero external dependencies)
$OcrDst = Join-Path $Dist "models\ocr"
$VisDst = Join-Path $Dist "models\wd_vit_v3"
$KokDst = Join-Path $Dist "models\kokoro"
New-Item -ItemType Directory -Force -Path $OcrDst, $VisDst, $KokDst | Out-Null

foreach ($m in @("ch_PP-OCRv5_det_mobile.onnx", "en_PP-OCRv5_rec_mobile.onnx", "ch_PP-OCRv5_rec_server.onnx")) {
    $p = Join-Path $RapidModels $m
    if (Test-Path $p) { Copy-Item $p -Destination (Join-Path $OcrDst $m) -Force }
}
foreach ($m in @("model.int8.onnx", "selected_tags.csv")) {
    $p = Join-Path $Backend "models\wd_vit_v3\$m"
    if (Test-Path $p) { Copy-Item $p -Destination (Join-Path $VisDst $m) -Force }
}
foreach ($m in @("kokoro-v1.0.int8.onnx", "voices-v1.0.bin")) {
    $p = Join-Path $Backend "models\kokoro\$m"
    if (Test-Path $p) { Copy-Item $p -Destination (Join-Path $KokDst $m) -Force }
}

@"
MangaLore — Standalone Windows PC Desktop App
=============================================

Double-click MangaLore.exe to launch.

- No web server, no browser tab, no Python, no Node.js, no internet required.
- Automatically tunes CPU threads, memory, OCR resolution, and background
  pre-parsing to match any 64-bit Windows 10 / 11 PC (low-end to high-end).
- Your collections, saved reading progress, and character voice casts are
  stored safely in %LOCALAPPDATA%\MangaLore (safe even in Program Files).
- Copy this entire MangaLore folder to any Windows 10/11 PC and run MangaLore.exe.
"@ | Set-Content -Path (Join-Path $Dist "README.txt") -Encoding UTF8

$totalMb = [math]::Round(((Get-ChildItem $Dist -Recurse -File | Measure-Object -Property Length -Sum).Sum / 1MB), 1)
Write-Host "[Package] Done! Portable app ready at $Dist ($totalMb MB total)."
