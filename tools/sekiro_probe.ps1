param(
    [ValidateSet("fingerprint", "modules", "all")]
    [string]$Mode = "all",
    [Parameter(Mandatory = $true)]
    [string]$GameDirectory,
    [ValidateRange(0, 300)]
    [int]$WaitSeconds = 0,
    [switch]$IncludeAllModules,
    [string]$OutputPath
)

$ErrorActionPreference = "Stop"
$EXIT_INVALID_INPUT = 2
$EXIT_NOT_RUNNING = 3
$EXIT_MODULE_MISSING = 4
$INVENTORY_TOOL = Join-Path $PSScriptRoot "inventory_inputs.py"
$EXPECTED_MODULES = @("dinput8.dll", "sekiro_coop_prototype.dll")

function Get-SekiroFingerprint {
    param([string]$Directory)

    $resolvedDirectory = (Resolve-Path -LiteralPath $Directory).Path
    $executable = Join-Path $resolvedDirectory "sekiro.exe"
    if (-not (Test-Path -LiteralPath $executable -PathType Leaf)) {
        throw "sekiro.exe was not found in $resolvedDirectory"
    }

    $inventoryText = & python -B $INVENTORY_TOOL --base $resolvedDirectory $executable 2>&1
    if ($LASTEXITCODE -ne 0) {
        throw "inventory_inputs.py failed: $($inventoryText -join [Environment]::NewLine)"
    }
    $entry = (($inventoryText -join [Environment]::NewLine) | ConvertFrom-Json).files[0]
    $version = (Get-Item -LiteralPath $executable).VersionInfo

    [ordered]@{
        path = $executable
        sha256 = $entry.sha256
        size = $entry.size
        file_version = $version.FileVersion
        product_version = $version.ProductVersion
        machine = $entry.pe.machine.name
        coff_timestamp = $entry.pe.coff_timestamp
        image_size = $entry.pe.size_of_image
        entry_point_rva = $entry.pe.entry_point_rva
        sections = @($entry.pe.sections | ForEach-Object {
            [ordered]@{
                name = $_.name
                virtual_address = $_.virtual_address
                virtual_size = $_.virtual_size
                raw_sha256 = $_.raw_sha256
            }
        })
    }
}

function Find-SekiroProcess {
    param([int]$TimeoutSeconds)

    $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
    do {
        $process = Get-Process -Name "sekiro" -ErrorAction SilentlyContinue |
            Select-Object -First 1
        if ($process) { return $process }
        if ([DateTime]::UtcNow -ge $deadline) { return $null }
        Start-Sleep -Milliseconds 250
    } while ($true)
}

function Get-SekiroModules {
    param([string]$Directory, [int]$TimeoutSeconds, [bool]$IncludeInventory)

    $process = Find-SekiroProcess $TimeoutSeconds
    if (-not $process) {
        throw [System.InvalidOperationException]::new("sekiro.exe is not running")
    }

    $resolvedDirectory = (Resolve-Path -LiteralPath $Directory).Path
    $loadedPaths = @($process.Modules | ForEach-Object { $_.FileName })
    $modules = foreach ($name in $EXPECTED_MODULES) {
        $expectedPath = Join-Path $resolvedDirectory $name
        $loadedPath = $loadedPaths | Where-Object {
            [string]::Equals($_, $expectedPath, [StringComparison]::OrdinalIgnoreCase)
        } | Select-Object -First 1
        [ordered]@{
            name = $name
            expected_path = $expectedPath
            loaded = [bool]$loadedPath
            sha256 = if ($loadedPath) {
                (Get-FileHash -Algorithm SHA256 -LiteralPath $loadedPath).Hash.ToLowerInvariant()
            } else { $null }
        }
    }

    $result = [ordered]@{
        process_id = $process.Id
        process_path = $process.Path
        modules = @($modules)
        all_expected_loaded = -not ($modules.loaded -contains $false)
    }
    if ($IncludeInventory) {
        $result.module_inventory = @($loadedPaths | Sort-Object -Unique | ForEach-Object {
            $path = $_
            $item = Get-Item -LiteralPath $path
            [ordered]@{
                name = $item.Name
                path = $path
                size = $item.Length
                sha256 = (Get-FileHash -Algorithm SHA256 -LiteralPath $path).Hash.ToLowerInvariant()
            }
        })
    }
    $result
}

try {
    $result = [ordered]@{
        schema = "sekiro-coop-game-probe"
        schema_version = 1
    }
    if ($Mode -in @("fingerprint", "all")) {
        $result.fingerprint = Get-SekiroFingerprint $GameDirectory
    }
    if ($Mode -in @("modules", "all")) {
        $result.runtime = Get-SekiroModules $GameDirectory $WaitSeconds $IncludeAllModules.IsPresent
    }
    $json = $result | ConvertTo-Json -Depth 8
    if ($OutputPath) {
        $resolvedOutput = [System.IO.Path]::GetFullPath($OutputPath)
        $parent = [System.IO.Path]::GetDirectoryName($resolvedOutput)
        if (-not $parent -or -not (Test-Path -LiteralPath $parent -PathType Container)) {
            throw "output directory does not exist: $parent"
        }
        [System.IO.File]::WriteAllText($resolvedOutput, $json + [Environment]::NewLine,
                                      [System.Text.UTF8Encoding]::new($false))
    }
    $json

    if ($result.runtime -and -not $result.runtime.all_expected_loaded) {
        exit $EXIT_MODULE_MISSING
    }
} catch [System.InvalidOperationException] {
    [Console]::Error.WriteLine("sekiro_probe: $($_.Exception.Message)")
    exit $EXIT_NOT_RUNNING
} catch {
    [Console]::Error.WriteLine("sekiro_probe: $($_.Exception.Message)")
    exit $EXIT_INVALID_INPUT
}
