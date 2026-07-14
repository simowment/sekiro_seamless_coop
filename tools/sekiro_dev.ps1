param(
    [ValidateSet("status", "open", "crash-watch")]
    [string]$Action = "status",
    [ValidateSet("reclass", "witchybnd", "dsanimstudio", "darkscript3", "smithbox", "x64dbg", "me3", "windbg", "renderdoc", "wireshark", "cheatengine")]
    [string]$Tool,
    [string]$GameDirectory = "C:\Program Files\Sekiro",
    [string]$OutputDirectory
)

$ErrorActionPreference = "Stop"
$REPOSITORY_ROOT = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot "..")).Path
$TOOL_ROOT = Join-Path $REPOSITORY_ROOT ".cache\dev-tools"
$DUMP_ROOT = Join-Path $REPOSITORY_ROOT ".cache\dumps"
$WINDBG_APP_ID = "Microsoft.WinDbg_8wekyb3d8bbwe!Microsoft.WinDbg"
$EXPLORER = Join-Path $env:SystemRoot "explorer.exe"
$TOOLS = [ordered]@{
    reclass = Join-Path $TOOL_ROOT "reclass\x64\ReClass.NET.exe"
    procdump = Join-Path $TOOL_ROOT "procdump\procdump64.exe"
    witchybnd = Join-Path $TOOL_ROOT "witchybnd\WitchyBND.exe"
    dsanimstudio = Join-Path $TOOL_ROOT "dsanimstudio\DS ANIM STUDIO.exe"
    darkscript3 = Join-Path $TOOL_ROOT "darkscript3\DarkScript3.exe"
    smithbox = Join-Path $TOOL_ROOT "smithbox\Smithbox.exe"
    x64dbg = Join-Path $TOOL_ROOT "x64dbg\release\x64\x64dbg.exe"
    me3 = Join-Path $TOOL_ROOT "me3\bin\me3.exe"
    renderdoc = "C:\Program Files\RenderDoc\qrenderdoc.exe"
    wireshark = "C:\Program Files\Wireshark\Wireshark.exe"
    cheatengine = "C:\Program Files\Cheat Engine\Cheat Engine.exe"
}

function Get-ToolStatus {
    $result = foreach ($entry in $TOOLS.GetEnumerator()) {
        $path = $entry.Value
        $installed = Test-Path -LiteralPath $path -PathType Leaf
        [ordered]@{
            name = $entry.Key
            installed = $installed
            path = $path
            version = if ($installed) { (Get-Item -LiteralPath $path).VersionInfo.FileVersion } else { $null }
            sha256 = if ($installed) { (Get-FileHash -Algorithm SHA256 -LiteralPath $path).Hash.ToLowerInvariant() } else { $null }
        }
    }

    $windbg = Get-AppxPackage -Name "Microsoft.WinDbg" -ErrorAction SilentlyContinue
    $result += [ordered]@{
        name = "windbg"
        installed = [bool]$windbg
        path = if ($windbg) { $WINDBG_APP_ID } else { $null }
        version = if ($windbg) { $windbg.Version.ToString() } else { $null }
        sha256 = $null
    }
    $result
}

function Get-OutputDirectory {
    $directory = if ($OutputDirectory) {
        [IO.Path]::GetFullPath($OutputDirectory)
    } else {
        $DUMP_ROOT
    }
    if (-not (Test-Path -LiteralPath $directory -PathType Container)) {
        New-Item -ItemType Directory -Path $directory | Out-Null
    }
    $directory
}

switch ($Action) {
    "status" {
        $status = @(Get-ToolStatus)
        $status | ConvertTo-Json -Depth 3
        if ($status.installed -contains $false) { exit 1 }
    }
    "open" {
        if (-not $Tool) { throw "-Tool is required for the open action" }
        if ($Tool -eq "windbg") {
            if (-not (Get-AppxPackage -Name "Microsoft.WinDbg" -ErrorAction SilentlyContinue)) {
                throw "WinDbg is not installed"
            }
            Start-Process $EXPLORER "shell:AppsFolder\$WINDBG_APP_ID"
            break
        }
        $path = $TOOLS[$Tool]
        if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
            throw "$Tool is not installed at $path"
        }
        Start-Process -FilePath $path -WorkingDirectory (Split-Path -Parent $path)
    }
    "crash-watch" {
        $directory = Get-OutputDirectory
        $path = $TOOLS.procdump
        if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
            throw "ProcDump is not installed at $path"
        }
        $expectedExecutable = (Resolve-Path -LiteralPath (Join-Path $GameDirectory "sekiro.exe")).Path
        $game = @(Get-Process -Name "sekiro" -ErrorAction SilentlyContinue | Where-Object {
            [string]::Equals($_.Path, $expectedExecutable, [StringComparison]::OrdinalIgnoreCase)
        })
        if ($game.Count -ne 1) {
            throw "expected exactly one running process for $expectedExecutable; found $($game.Count)"
        }
        $quotedDirectory = '"' + $directory.Replace('"', '\"') + '"'
        $arguments = "-accepteula -ma -e -r 1 -a $($game[0].Id) $quotedDirectory"
        $process = Start-Process -FilePath $path -ArgumentList $arguments -PassThru
        Start-Sleep -Milliseconds 250
        if ($process.HasExited) {
            throw "ProcDump exited during startup with code $($process.ExitCode)"
        }
        "ProcDump PID $($process.Id) is watching Sekiro PID $($game[0].Id); dumps: $directory"
    }
}
