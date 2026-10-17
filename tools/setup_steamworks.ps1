# setup_steamworks.ps1 — Setup script for local Steamworks SDK files.
#
# Usage:
#   powershell -NoProfile -File tools/setup_steamworks.ps1
#   powershell -NoProfile -File tools/setup_steamworks.ps1 -SdkPath "C:\path\to\steamworks_sdk_157.zip"

[CmdletBinding()]
param(
    [string]$SdkPath
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$SourceRoot = (Resolve-Path "$PSScriptRoot\..").Path
$DstRoot = Join-Path $SourceRoot "thirdparty\steamworks"
$DstHeaders = Join-Path $DstRoot "public\steam"
$DstBin = Join-Path $DstRoot "redistributable_bin"

# Create directories if they do not exist
if (-not (Test-Path $DstHeaders)) { New-Item -ItemType Directory -Path $DstHeaders | Out-Null }
if (-not (Test-Path $DstBin)) { New-Item -ItemType Directory -Path $DstBin | Out-Null }

$tempZip = Join-Path $env:TEMP "steamworks_sdk.zip"
$tempExtracted = Join-Path $env:TEMP "steamworks_sdk_extracted"

# 1. Acquire Steamworks SDK ZIP file
if ($SdkPath) {
    if (-not (Test-Path $SdkPath)) {
        throw "Specified SdkPath does not exist: $SdkPath"
    }
    if ((Get-Item $SdkPath).Extension -ne ".zip") {
        # Treat as an already extracted folder
        Write-Host "[setup_steamworks] Using local extracted SDK folder: $SdkPath" -ForegroundColor Cyan
        $srcHeaders = Join-Path $SdkPath "public\steam"
        $srcLib = Join-Path $SdkPath "redistributable_bin\win64\steam_api64.lib"
        $srcDll = Join-Path $SdkPath "redistributable_bin\win64\steam_api64.dll"
    } else {
        Write-Host "[setup_steamworks] Using local SDK zip: $SdkPath" -ForegroundColor Cyan
        $zipFile = $SdkPath
    }
} else {
    # Fallback to downloading a stable mirror release from GitHub
    $mirrorUrl = "https://github.com/rlabrecque/SteamworksSDK/archive/refs/heads/master.zip"
    Write-Host "[setup_steamworks] Downloading Steamworks SDK mirror from: $mirrorUrl" -ForegroundColor Yellow
    
    if (Test-Path $tempZip) { Remove-Item -LiteralPath $tempZip -Force }
    Invoke-WebRequest -Uri $mirrorUrl -OutFile $tempZip -UseBasicParsing
    $zipFile = $tempZip
}

# 2. Extract ZIP if we are using a ZIP archive
if ($zipFile) {
    Write-Host "[setup_steamworks] Extracting SDK archive..." -ForegroundColor Yellow
    if (Test-Path $tempExtracted) { Remove-Item -LiteralPath $tempExtracted -Recurse -Force }
    Expand-Archive -Path $zipFile -DestinationPath $tempExtracted

    # Locate files inside the extracted zip directory structure (might contain a subfolder)
    $subDirs = @(Get-ChildItem -Directory -Path $tempExtracted)
    if ($subDirs.Count -eq 1) {
        $sdkDir = $subDirs[0].FullName
    } else {
        $sdkDir = $tempExtracted
    }

    $srcHeaders = Join-Path $sdkDir "public\steam"
    $srcLib = Join-Path $sdkDir "redistributable_bin\win64\steam_api64.lib"
    $srcDll = Join-Path $sdkDir "redistributable_bin\win64\steam_api64.dll"
}

# 3. Copy files to thirdparty/steamworks/
Write-Host "[setup_steamworks] Copying files to $DstRoot..." -ForegroundColor Yellow

if (-not (Test-Path $srcHeaders)) { throw "Headers source not found: $srcHeaders" }
if (-not (Test-Path $srcLib)) { throw "Library source not found: $srcLib" }
if (-not (Test-Path $srcDll)) { throw "Runtime DLL source not found: $srcDll" }

# Copy headers
Get-ChildItem -Path $srcHeaders -Filter "*.h" | ForEach-Object {
    $dst = Join-Path $DstHeaders $_.Name
    Copy-Item -Path $_.FullName -Destination $dst -Force
}

# Copy library files
Copy-Item -Path $srcLib -Destination (Join-Path $DstBin "steam_api64.lib") -Force
Copy-Item -Path $srcDll -Destination (Join-Path $DstBin "steam_api64.dll") -Force

# 4. Clean up temp files
if (Test-Path $tempZip) { Remove-Item -LiteralPath $tempZip -Force }
if (Test-Path $tempExtracted) { Remove-Item -LiteralPath $tempExtracted -Recurse -Force }

Write-Host "[setup_steamworks] Verification of files:" -ForegroundColor Green
Write-Host "  Headers copied to: $DstHeaders"
Write-Host "  Lib copied to: $(Join-Path $DstBin 'steam_api64.lib')"
Write-Host "  Dll copied to: $(Join-Path $DstBin 'steam_api64.dll')"
Write-Host "[setup_steamworks] Steamworks SDK configuration complete!" -ForegroundColor Green
