# ghidra_export.ps1 — Headless Ghidra queries against the private Sekiro 1.06 project.
#
# Usage:
#   powershell -NoProfile -File tools/ghidra_export.ps1 -Mode Export `
#       -OutputName net-module-binding -Functions '141072030,141073050' -DataAddresses '143d948e8'
#   powershell -NoProfile -File tools/ghidra_export.ps1 -Mode Range `
#       -OutputFile .cache\range.c -Start 141be0a00 -End 141be1800
#
# Export  writes <project>\<OutputName>\{decompiled.c,data_xrefs.tsv} via
#         GhidraHeadlessExport.java (decompile functions; list references to
#         data globals or function entries).
# Range   writes one file with every function whose entry lies in [Start, End),
#         decompiled, with each function's callers, via GhidraDecompileRange.java.
#
# Force   like Export for functions only, but first creates functions Ghidra left
#         undefined (GhidraForceDecompile.java); writes <OutputName>\decompiled.c.
#
# Vtable  prints 32 function-pointer slots starting at -Start (PrintVtable.java).
# Listing prints disassembly (address, bytes, text) of [Start, End) (GhidraListing.java).
# FieldStores  prints stores to [register + -Offset] (hex) within [Start, End)
#         (GhidraFindFieldStores.java): who writes a known struct field.
#
# Read-only against the project (-readOnly -noanalysis). Output stays under the
# gitignored analysis/ghidra/ workspace or .cache/.
#
# Quote every address list: PowerShell parses an unquoted token such as 141074e80
# as a number in scientific notation and passes Ghidra a garbage address. The
# wrapper rejects anything that is not plain hex.
#
# Pitfalls this wrapper handles:
#   * analyzeHeadless.bat is a batch file, so cmd.exe splits unquoted commas;
#     address lists are quoted explicitly.
#   * Ghidra caches compiled scripts. Do NOT set JAVA_HOME to a JDK older than
#     the one that first compiled them (class-file version errors). The system
#     default JDK is used.

[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateSet('Export', 'Force', 'Range', 'Vtable', 'FieldStores', 'Listing')][string]$Mode,
    [string]$OutputName,
    [string]$Offset,
    [string[]]$Functions = @(),
    [string[]]$DataAddresses = @(),
    [string]$OutputFile,
    [string]$Start,
    [string]$End,
    [string]$GhidraHome = 'C:\Tools\ghidra_12.1.2_PUBLIC',
    [ValidateSet('Sekiro', 'Reference')][string]$Target = 'Sekiro',
    # A copy of the hash-named project directory, so several headless runs can work in parallel
    # (Ghidra locks a project while it is open).
    [string]$ProjectRoot
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$hexAddress = '^[0-9a-fA-F]{1,16}$'
$Functions = @($Functions | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
$DataAddresses = @($DataAddresses | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
foreach ($address in @($Functions) + @($DataAddresses) + @($Start, $End, $Offset)) {
    if ($address -and $address -notmatch $hexAddress) {
        throw "Not a plain hex address: '$address'. Quote address lists; PowerShell reads an " +
            "unquoted token like 141074e80 as a number in scientific notation."
    }
}

$SourceRoot = (Resolve-Path "$PSScriptRoot\..").Path
# -Target Reference selects the Sekiro Online v2.05 reference DLL project instead of sekiro.exe.
if ($Target -eq 'Reference') {
    $ProjectDir = Join-Path $SourceRoot 'analysis\ghidra\B40DD9C34B4192F546E65B2306959FFE276AF2991D551B2FABC46CC0BDA7DAD1'
    $ProjectName = 'sekiro_online_v205'
    $ProgramName = 'dinput8.dll'
} else {
    $ProjectDir = Join-Path $SourceRoot 'analysis\ghidra\23E174F006A79B56BC993F177109F75695BE73832694465C04FEFE94ECECDF90'
    $ProjectName = 'sekiro_1_06'
    $ProgramName = 'sekiro.exe'
}
if ($ProjectRoot) { $ProjectDir = (Resolve-Path $ProjectRoot).Path }
$Analyzer = Join-Path $GhidraHome 'support\analyzeHeadless.bat'

if ($Mode -eq 'Export') {
    if (-not $OutputName) { throw '-OutputName is required for -Mode Export' }
    # The exporter ignores empty tokens, but an empty argument is dropped by the
    # shell, so an unused list is passed as the harmless address 0.
    $functionList = if ($Functions.Count) { $Functions -join ',' } else { '0' }
    $dataList = if ($DataAddresses.Count) { $DataAddresses -join ',' } else { '0' }
    $outputDir = Join-Path $ProjectDir $OutputName
    $scriptName = 'GhidraHeadlessExport.java'
    $scriptArgs = "`"$outputDir`" `"$functionList`" `"$dataList`""
} elseif ($Mode -eq 'Force') {
    if (-not ($OutputName -and $Functions.Count)) { throw '-OutputName and -Functions are required for -Mode Force' }
    $outputDir = Join-Path $ProjectDir $OutputName
    $scriptName = 'GhidraForceDecompile.java'
    $scriptArgs = "`"$outputDir`" `"$($Functions -join ',')`""
} elseif ($Mode -eq 'Vtable') {
    if (-not $Start) { throw '-Start is required for -Mode Vtable' }
    $scriptName = 'PrintVtable.java'
    $scriptArgs = $Start
} elseif ($Mode -eq 'Listing') {
    if (-not ($Start -and $End)) { throw '-Start and -End are required for -Mode Listing' }
    $scriptName = 'GhidraListing.java'
    $scriptArgs = "$Start $End"
} elseif ($Mode -eq 'FieldStores') {
    if (-not ($Offset -and $Start -and $End)) {
        throw '-Offset, -Start and -End are required for -Mode FieldStores'
    }
    $scriptName = 'GhidraFindFieldStores.java'
    $scriptArgs = "$Offset $Start $End"
} else {
    if (-not ($OutputFile -and $Start -and $End)) {
        throw '-OutputFile, -Start and -End are required for -Mode Range'
    }
    $scriptName = 'GhidraDecompileRange.java'
    $scriptArgs = "`"$OutputFile`" $Start $End"
}

$command = "`"$Analyzer`" `"$ProjectDir`" $ProjectName -process $ProgramName -noanalysis -readOnly " +
    "-scriptPath `"$PSScriptRoot`" -postScript $scriptName $scriptArgs"
# The JDK prints a deprecation warning on stderr; PowerShell 5.1 would turn it
# into a terminating error under 'Stop', so stderr is merged and stringified.
& {
    $ErrorActionPreference = 'Continue'
    cmd /c $command 2>&1 | ForEach-Object { "$_" } |
        Select-String 'DONE|ERROR|Exception|Slot \d\d|Dumping|PrintVtable: done|FIELD_STORE|LISTING' |
        Select-Object -First 80
}
