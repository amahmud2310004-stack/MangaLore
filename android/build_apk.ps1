# One-click MangaLore Android APK builder (PowerShell)
param(
    [ValidateSet("release", "debug")]
    [string]$Variant = "release",
    [switch]$IncludeX86
)

$ErrorActionPreference = "Stop"
$RepoRoot = Split-Path -Parent $PSScriptRoot
$AndroidBase = "$env:LOCALAPPDATA\Android"

if (-not $env:JAVA_HOME -and (Test-Path "$AndroidBase\jdk-17")) {
    $env:JAVA_HOME = "$AndroidBase\jdk-17"
}
if (-not $env:ANDROID_HOME -and (Test-Path "$AndroidBase\Sdk")) {
    $env:ANDROID_HOME = "$AndroidBase\Sdk"
}
if (-not $env:JAVA_HOME -or -not (Test-Path "$env:JAVA_HOME\bin\java.exe")) {
    throw "JDK 17 not found. Set JAVA_HOME or install JDK 17 to $AndroidBase\jdk-17"
}
if (-not $env:ANDROID_HOME -or -not (Test-Path "$env:ANDROID_HOME\platforms")) {
    throw "Android SDK not found. Set ANDROID_HOME or install SDK to $AndroidBase\Sdk"
}

$env:PATH = "$env:JAVA_HOME\bin;$env:ANDROID_HOME\platform-tools;$env:PATH"

# Sync latest shared C++ dictionaries & UI assets into Android bundle
$AssetDst = Join-Path $PSScriptRoot "app\src\main\assets"
Copy-Item (Join-Path $RepoRoot "cpp\assets\*") (Join-Path $AssetDst "assets\") -Force
Copy-Item (Join-Path $RepoRoot "cpp\ui\assets\*") (Join-Path $AssetDst "ui\assets\") -Recurse -Force

Push-Location $PSScriptRoot
try {
    $task = if ($Variant -eq "release") { "assembleRelease" } else { "assembleDebug" }
    $argsList = @($task, "--no-daemon")
    if ($IncludeX86) { $argsList += "-PincludeX86=true" }
    & .\gradlew.bat @argsList
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
} finally {
    Pop-Location
}

$apkSrc = if ($Variant -eq "release") {
    Join-Path $PSScriptRoot "app\build\outputs\apk\release\app-release.apk"
} else {
    Join-Path $PSScriptRoot "app\build\outputs\apk\debug\app-debug.apk"
}
$distDir = Join-Path $RepoRoot "dist"
New-Item -ItemType Directory -Force -Path $distDir | Out-Null
$apkDst = Join-Path $distDir "MangaLore-Android-v2.0.0.apk"
Copy-Item $apkSrc $apkDst -Force
$mb = [math]::Round((Get-Item $apkDst).Length / 1MB, 2)
Write-Host "`nBuilt installable Android APK: $apkDst ($mb MB)" -ForegroundColor Green
