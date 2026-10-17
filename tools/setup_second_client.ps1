# Setup lightweight second Sekiro client for LAN loopback testing
$ErrorActionPreference = "Stop"

$src = "C:\Program Files\Sekiro"
$dst = "C:\Users\got\Documents\code\sekiro_seamless_coop\Sekiro_Client"

if (-not (Test-Path -LiteralPath $dst)) {
    New-Item -ItemType Directory -Path $dst | Out-Null
    Write-Host "Created folder $dst"
}

# 1. Create Junctions/Hardlinks for folders and archive files to save disk space
$folders = @("sound", "movie", "Artwork_MiniSoundtrack")
foreach ($folder in $folders) {
    $targetPath = Join-Path $src $folder
    $linkPath = Join-Path $dst $folder
    if ((Test-Path -LiteralPath $targetPath) -and (-not (Test-Path -LiteralPath $linkPath))) {
        New-Item -ItemType Junction -Path $linkPath -Target $targetPath | Out-Null
        Write-Host "Created folder junction: $folder"
    }
}

$archives = Get-ChildItem -Path $src -Filter "*.bdt" -File
$archives += Get-ChildItem -Path $src -Filter "*.bhd" -File
foreach ($file in $archives) {
    $linkPath = Join-Path $dst $file.Name
    if (-not (Test-Path -LiteralPath $linkPath)) {
        New-Item -ItemType HardLink -Path $linkPath -Target $file.FullName | Out-Null
        Write-Host "Created file hardlink: $($file.Name)"
    }
}

# 2. Copy the actual binaries, emulator configs, and mod DLLs
$filesToCopy = @(
    "sekiro.exe",
    "steam_api64.dll",
    "steam_emu.ini",
    "cream_api.ini",
    "dinput8.dll",
    "sekiro_coop_prototype.dll",
    "sekiro_coop_supported_builds.txt",
    "GameNetworkingSockets.dll",
    "abseil_dll.dll",
    "libcrypto-3-x64.dll",
    "libprotobuf.dll",
    "amd_ags_x64.dll",
    "bink2w64.dll",
    "fmodex64.dll",
    "fmod_event64.dll",
    "fmod_event_net64.dll",
    "oo2core_6_win64.dll",
    "pack.dat",
    "sekiro.cdx",
    "SekiroOnlineFont.ttf",
    "steam_appid.txt",
    "steam_api64.cdx",
    "steam_api64.org"
)

foreach ($file in $filesToCopy) {
    $srcFile = Join-Path $src $file
    $dstFile = Join-Path $dst $file
    if (Test-Path -LiteralPath $srcFile) {
        Copy-Item -Path $srcFile -Destination $dstFile -Force
        Write-Host "Copied $file"
    }
}

# 2.5 Modify steam_emu.ini for the Guest Client to use a different username and account ID
$emuIniPath = Join-Path $dst "steam_emu.ini"
if (Test-Path -LiteralPath $emuIniPath) {
    $content = Get-Content -Path $emuIniPath
    $content = $content -replace "UserName=CODEX", "UserName=Guest"
    $content = $content -replace "#AccountId=0", "AccountId=12345679"
    $content = $content -replace "AccountId=0", "AccountId=12345679"
    Set-Content -Path $emuIniPath -Value $content -Force
    Write-Host "Configured client steam_emu.ini to user 'Guest' with ID 12345679"
}

# 3. Create a distinct sekiro_coop.ini for the Guest Client
$iniContent = @"
[network]
role=client
display_name=Guest
"@

Set-Content -Path (Join-Path $dst "sekiro_coop.ini") -Value $iniContent -Force
Write-Host "Configured client sekiro_coop.ini"

# 4. Launch the second instance of the game
Start-Process -FilePath (Join-Path $dst "sekiro.exe") -WorkingDirectory $dst
Write-Host "Launched second Sekiro instance successfully!"
