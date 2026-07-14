param(
    [Parameter(Mandatory = $true)]
    [string]$GameDirectory,
    [ValidateRange(1, 50)]
    [int]$Cycles = 50,
    [ValidateRange(1, 120)]
    [int]$StartupTimeoutSeconds = 30,
    [ValidateRange(0, 30)]
    [int]$StabilizationSeconds = 3,
    [ValidateRange(1, 60)]
    [int]$ExitTimeoutSeconds = 30,
    [string]$SavePath,
    [string]$OutputPath
)

$ErrorActionPreference = "Stop"
$EXPECTED_EXE_SHA256 = "23E174F006A79B56BC993F177109F75695BE73832694465C04FEFE94ECECDF90"
$ARTIFACT_NAMES = @(
    "sekiro.exe",
    "dinput8.dll",
    "sekiro_coop_prototype.dll",
    "sekiro_coop.ini",
    "sekiro_coop_supported_builds.txt"
)
$EXPECTED_MODULE_NAMES = @("dinput8.dll", "sekiro_coop_prototype.dll")
$COOP_PORT = 27050

function Get-ArtifactSnapshot {
    param([string]$Directory)

    $snapshot = [ordered]@{}
    foreach ($name in $ARTIFACT_NAMES) {
        $path = Join-Path $Directory $name
        if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
            throw "required artifact is missing: $path"
        }
        $item = Get-Item -LiteralPath $path
        $snapshot[$name] = [ordered]@{
            size = $item.Length
            sha256 = (Get-FileHash -Algorithm SHA256 -LiteralPath $path).Hash
        }
    }
    $snapshot
}

function Assert-SnapshotUnchanged {
    param($Expected, $Actual)

    foreach ($name in $ARTIFACT_NAMES) {
        if ($Expected[$name].size -ne $Actual[$name].size -or
            $Expected[$name].sha256 -ne $Actual[$name].sha256) {
            throw "artifact changed during lifecycle probe: $name"
        }
    }
}

function Get-OptionalFileSnapshot {
    param([string]$Path)

    if (-not $Path) { return $null }
    $resolved = (Resolve-Path -LiteralPath $Path).Path
    $item = Get-Item -LiteralPath $resolved
    [ordered]@{
        path = $resolved
        size = $item.Length
        sha256 = (Get-FileHash -Algorithm SHA256 -LiteralPath $resolved).Hash
    }
}

function Find-ExactSekiroProcess {
    param([string]$Executable)

    @(Get-Process -Name "sekiro" -ErrorAction SilentlyContinue | Where-Object {
        [string]::Equals($_.Path, $Executable, [StringComparison]::OrdinalIgnoreCase)
    })
}

function Get-LoadedModuleEvidence {
    param([System.Diagnostics.Process]$Process, [string]$Directory)

    $loadedPaths = @($Process.Modules | ForEach-Object { $_.FileName })
    $evidence = @()
    foreach ($name in $EXPECTED_MODULE_NAMES) {
        $expectedPath = Join-Path $Directory $name
        $loadedPath = $loadedPaths | Where-Object {
            [string]::Equals($_, $expectedPath, [StringComparison]::OrdinalIgnoreCase)
        } | Select-Object -First 1
        if (-not $loadedPath) { return $null }
        $evidence += [ordered]@{
            name = $name
            path = $loadedPath
            sha256 = (Get-FileHash -Algorithm SHA256 -LiteralPath $loadedPath).Hash
        }
    }
    @($evidence)
}

function Write-EvidenceRecord {
    param([string]$Path, $Record)

    $json = $Record | ConvertTo-Json -Depth 8 -Compress
    [IO.File]::AppendAllText($Path, $json + [Environment]::NewLine,
                             [Text.UTF8Encoding]::new($false))
}

$resolvedGameDirectory = (Resolve-Path -LiteralPath $GameDirectory).Path
$executable = Join-Path $resolvedGameDirectory "sekiro.exe"
$configPath = Join-Path $resolvedGameDirectory "sekiro_coop.ini"
$config = [IO.File]::ReadAllText($configPath)
if ($config -notmatch "(?m)^\s*role\s*=\s*disabled\s*$") {
    throw "lifecycle probe requires role=disabled"
}

$baseline = Get-ArtifactSnapshot $resolvedGameDirectory
if ($baseline["sekiro.exe"].sha256 -ne $EXPECTED_EXE_SHA256) {
    throw "sekiro.exe is not the supported build"
}
$saveBaseline = Get-OptionalFileSnapshot $SavePath

if (-not $OutputPath) {
    $cacheRoot = Join-Path (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot "..")).Path ".cache"
    if (-not (Test-Path -LiteralPath $cacheRoot -PathType Container)) {
        throw "repository cache directory does not exist: $cacheRoot"
    }
    $evidenceDirectory = Join-Path $cacheRoot "lifecycle"
    if (-not (Test-Path -LiteralPath $evidenceDirectory -PathType Container)) {
        New-Item -ItemType Directory -Path $evidenceDirectory | Out-Null
    }
    $OutputPath = Join-Path $evidenceDirectory (
        "title-cycles-" + [DateTime]::UtcNow.ToString("yyyyMMddTHHmmssZ") + ".jsonl")
}
$resolvedOutput = [IO.Path]::GetFullPath($OutputPath)
$outputParent = [IO.Path]::GetDirectoryName($resolvedOutput)
if (-not $outputParent -or -not (Test-Path -LiteralPath $outputParent -PathType Container)) {
    throw "output directory does not exist: $outputParent"
}
if (Test-Path -LiteralPath $resolvedOutput) {
    throw "output file already exists: $resolvedOutput"
}
[IO.File]::WriteAllText($resolvedOutput, "", [Text.UTF8Encoding]::new($false))

if ((Find-ExactSekiroProcess $executable).Count -ne 0) {
    throw "Sekiro is already running"
}

for ($cycle = 1; $cycle -le $Cycles; ++$cycle) {
    $timer = [Diagnostics.Stopwatch]::StartNew()
    $record = [ordered]@{
        schema = "sekiro-coop-lifecycle-cycle"
        schema_version = 1
        cycle = $cycle
        started_utc = [DateTime]::UtcNow.ToString("o")
        status = "running"
    }
    try {
        $launched = Start-Process -FilePath $executable -WorkingDirectory $resolvedGameDirectory -PassThru
        $deadline = [DateTime]::UtcNow.AddSeconds($StartupTimeoutSeconds)
        $game = $null
        $modules = $null
        $requiredResponsiveSamples = [Math]::Max(1, $StabilizationSeconds * 4)
        $responsiveSamples = 0
        do {
            $matches = Find-ExactSekiroProcess $executable
            if ($matches.Count -gt 1) { throw "multiple Sekiro processes are running" }
            if ($matches.Count -eq 1) {
                $game = $matches[0]
                $game.Refresh()
                if (-not $game.HasExited) {
                    $modules = Get-LoadedModuleEvidence $game $resolvedGameDirectory
                    if ($modules -and $game.MainWindowHandle -ne 0 -and $game.Responding) {
                        ++$responsiveSamples
                        if ($responsiveSamples -ge $requiredResponsiveSamples) { break }
                    } else {
                        $responsiveSamples = 0
                    }
                }
            }
            Start-Sleep -Milliseconds 250
        } while ([DateTime]::UtcNow -lt $deadline)
        if (-not $game -or -not $modules -or
            $responsiveSamples -lt $requiredResponsiveSamples) {
            throw "Sekiro did not reach the responsive module-loaded state"
        }

        $game.Refresh()
        if ($game.HasExited) { throw "Sekiro exited after reaching the ready state" }
        $udpEndpoints = @(Get-NetUDPEndpoint -OwningProcess $game.Id -ErrorAction SilentlyContinue |
            Where-Object { $_.LocalPort -eq $COOP_PORT })
        if ($udpEndpoints.Count -ne 0) {
            throw "disabled runtime unexpectedly bound UDP port $COOP_PORT"
        }

        $record.process_id = $game.Id
        $record.launcher_process_id = $launched.Id
        $record.startup_ms = $timer.ElapsedMilliseconds
        $record.modules = $modules
        $record.window_responding = $game.Responding
        $record.consecutive_responsive_samples = $responsiveSamples
        $record.coop_udp_endpoints = $udpEndpoints.Count

        if (-not $game.CloseMainWindow()) {
            throw "Sekiro rejected the close request"
        }
        if (-not $game.WaitForExit($ExitTimeoutSeconds * 1000)) {
            throw "Sekiro did not exit before the timeout"
        }
        Start-Sleep -Milliseconds 250
        if ((Find-ExactSekiroProcess $executable).Count -ne 0) {
            throw "Sekiro process remained after exit"
        }

        Assert-SnapshotUnchanged $baseline (Get-ArtifactSnapshot $resolvedGameDirectory)
        $saveAfter = Get-OptionalFileSnapshot $SavePath
        if ($saveBaseline -and ($saveBaseline.size -ne $saveAfter.size -or
            $saveBaseline.sha256 -ne $saveAfter.sha256)) {
            throw "save changed during title-only lifecycle probe"
        }
        $record.exit_ms = $timer.ElapsedMilliseconds
        $record.artifacts_unchanged = $true
        $record.save_checked = [bool]$saveBaseline
        $record.save_unchanged = if ($saveBaseline) { $true } else { $null }
        $record.status = "passed"
        Write-EvidenceRecord $resolvedOutput $record
        "cycle $cycle/$Cycles passed"
    }
    catch {
        $record.status = "failed"
        $record.elapsed_ms = $timer.ElapsedMilliseconds
        $record.error = $_.Exception.Message
        Write-EvidenceRecord $resolvedOutput $record
        throw
    }
}

"Lifecycle evidence: $resolvedOutput"
