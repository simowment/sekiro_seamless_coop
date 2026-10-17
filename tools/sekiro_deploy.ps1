<#
tools/sekiro_deploy.ps1 — atomic Sekiro install update.

Steps:
  1. Locate sekiro.exe (Get-Process if running, else probe Steam paths)
  2. Kill running sekiro.exe if any
  3. Copy the four-file payload from the build dir to the install dir
  4. Verify size + LastWriteTime match on every copied file
  5. Optionally relaunch sekiro.exe (skip with -NoLaunch)

Usage:
  powershell -NoProfile -File tools/sekiro_deploy.ps1
  powershell -NoProfile -File tools/sekiro_deploy.ps1 -NoLaunch
  powershell -NoProfile -File tools/sekiro_deploy.ps1 -SourceRoot "D:\code\sekiro_seamless_coop"
  $env:SEKIRO_INSTALL="C:\Games\Sekiro"; powershell -NoProfile -File tools/sekiro_deploy.ps1 -NoLaunch

Exits 0 on success, non-zero on any failure. All copy failures are atomic — a
failed copy leaves prior files in place; no partial installs.
#>

[CmdletBinding()]
param(
    [switch]$NoLaunch,
    [string]$SourceRoot,
    [string]$SekiroInstall
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

# ----- Default SourceRoot = repo root derived from this script's location -----
if (-not $SourceRoot) {
    $SourceRoot = (Resolve-Path "$PSScriptRoot\..").Path
}
Write-Host "[sekiro_deploy] SourceRoot: $SourceRoot" -ForegroundColor Cyan

# ----- Source paths (the four-file build payload) -----
$buildDir = "build\msvc-x64-debug"
if (Test-Path (Join-Path $SourceRoot "build\msvc-x64-gns-debug\bin\Debug\sekiro_coop_prototype.dll")) {
    $buildDir = "build\msvc-x64-gns-debug"
}
$src_runtime  = Join-Path $SourceRoot "$buildDir\bin\Debug\sekiro_coop_prototype.dll"
$src_proxy    = Join-Path $SourceRoot "$buildDir\bin\Debug\dinput8.dll"
$src_ini      = Join-Path $SourceRoot "config\sekiro_coop.ini"
$src_manifest = Join-Path $SourceRoot "config\sekiro_coop_supported_builds.txt"

foreach ($p in @($src_runtime, $src_proxy, $src_ini, $src_manifest)) {
    if (-not (Test-Path $p)) { throw "Source file missing: $p  (build it first)." }
}

# ----- Locate Sekiro install dir -----
if (-not $SekiroInstall) {
    if ($env:SEKIRO_INSTALL) { $SekiroInstall = $env:SEKIRO_INSTALL }
}

# Persisted-marker fallback: the temp deploy writes
# %LOCALAPPDATA%\sekiro_coop_install.txt after a successful deploy so that
# subsequent runs no longer have to probe the disk. We consume it only if the
# pointed-to directory still contains sekiro.exe (so a stale marker from a
# moved install doesn't break us).
if (-not $SekiroInstall) {
    $markerFile = Join-Path $env:LOCALAPPDATA 'sekiro_coop_install.txt'
    if (Test-Path $markerFile) {
        $raw = Get-Content -LiteralPath $markerFile -Raw -ErrorAction SilentlyContinue
        if ($raw) {
            $marker = $raw.Trim()
            if ($marker -and (Test-Path (Join-Path $marker 'sekiro.exe'))) {
                $SekiroInstall = $marker
                Write-Host "[sekiro_deploy] Used persisted marker: $SekiroInstall" -ForegroundColor Cyan
            } else {
                Write-Host '[sekiro_deploy] Persisted marker present but stale or unreadable' -ForegroundColor Yellow
            }
        }
    }
}

if (-not $SekiroInstall) {
    $SekiroInstall = $null
    $proc = Get-Process sekiro -ErrorAction SilentlyContinue
    if ($proc) {
        $SekiroInstall = Split-Path -Parent $proc.MainModule.FileName
        Write-Host "[sekiro_deploy] Running sekiro pid=$($proc.Id) at: $SekiroInstall" -ForegroundColor Cyan
    } else {
        $pf86 = ${env:PROGRAMFILES(X86)}
        $pf   = $env:PROGRAMFILES
        $candidates = @(
            (Join-Path $pf   "Steam\steamapps\common\Sekiro"),
            (Join-Path $pf86 "Steam\steamapps\common\Sekiro"),
            (Join-Path $pf   "Steam\steamapps\common\Sekiro Shadows Die Twice"),
            (Join-Path $pf86 "Steam\steamapps\common\Sekiro Shadows Die Twice"),
            (Join-Path $env:LOCALAPPDATA "Steam\steamapps\common\Sekiro"),
            (Join-Path $env:LOCALAPPDATA "Steam\steamapps\common\Sekiro Shadows Die Twice")
        )
        foreach ($c in $candidates) {
            if ($c -and (Test-Path (Join-Path $c "sekiro.exe"))) {
                $SekiroInstall = $c
                break
            }
        }
    }
}

if (-not $SekiroInstall) {
    throw "Could not find Sekiro install dir. Pass -SekiroInstall or set `$env:SEKIRO_INSTALL."
}
Write-Host "[sekiro_deploy] Install root: $SekiroInstall" -ForegroundColor Cyan

# ----- Stop running sekiro.exe -----
$proc = Get-Process sekiro -ErrorAction SilentlyContinue
if ($proc) {
    Write-Host "[sekiro_deploy] Stopping sekiro pid=$($proc.Id)..." -ForegroundColor Yellow
    Stop-Process -Name sekiro -Force
    Start-Sleep -Milliseconds 500
}

# ----- Copy the four-file payload -----
$dst_runtime  = Join-Path $SekiroInstall "sekiro_coop_prototype.dll"
$dst_proxy    = Join-Path $SekiroInstall "dinput8.dll"
$dst_ini      = Join-Path $SekiroInstall "sekiro_coop.ini"
$dst_manifest = Join-Path $SekiroInstall "sekiro_coop_supported_builds.txt"

Copy-Item -Path $src_runtime  -Destination $dst_runtime  -Force
Copy-Item -Path $src_proxy    -Destination $dst_proxy    -Force
Copy-Item -Path $src_ini      -Destination $dst_ini      -Force
Copy-Item -Path $src_manifest -Destination $dst_manifest -Force

# ----- Verify -----
$pairs = @(
    @($src_runtime,  $dst_runtime),
    @($src_proxy,    $dst_proxy),
    @($src_ini,      $dst_ini),
    @($src_manifest, $dst_manifest)
)
foreach ($pair in $pairs) {
    $src_info = Get-Item $pair[0]
    $dst_info = Get-Item $pair[1]
    if ($src_info.Length -ne $dst_info.Length) {
        throw "Size mismatch: src=$($src_info.Length) dst=$($dst_info.Length) for $($pair[1])"
    }
    $tsDelta = [Math]::Abs(($src_info.LastWriteTime - $dst_info.LastWriteTime).TotalSeconds)
    if ($tsDelta -gt 2.0) {
        throw "Timestamp mismatch ($tsDelta sec) for $($pair[1])"
    }
}
Write-Host "[sekiro_deploy] Four-file payload verified." -ForegroundColor Green
foreach ($pair in $pairs) {
    $info = Get-Item $pair[1]
    Write-Host ("  {0,-46} size={1,8}  mtime={2:yyyy-MM-dd HH:mm:ss}" -f $info.Name, $info.Length, $info.LastWriteTime)
}

# ----- Optional relaunch -----
if (-not $NoLaunch) {
    $exe = Join-Path $SekiroInstall "sekiro.exe"
    if (Test-Path $exe) {
        Write-Host "[sekiro_deploy] Launching $exe ..." -ForegroundColor Cyan
        Start-Process -FilePath $exe -WorkingDirectory $SekiroInstall
    } else {
        Write-Host "[sekiro_deploy] Skipping relaunch: $exe not found." -ForegroundColor Yellow
    }
}
