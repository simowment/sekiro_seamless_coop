#Requires -Version 7.2
<#
.SYNOPSIS
Extracts native Sekiro animation bundles, HKX clips and TAE timelines without modifying the game.
.EXAMPLE
pwsh -File tools/sekiro_extract_animations.ps1 -Character c0000
.EXAMPLE
pwsh -File tools/sekiro_extract_animations.ps1 -Character all -List
.EXAMPLE
pwsh -File tools/sekiro_extract_animations.ps1 -Bundle C:\assets\c0000.anibnd.dcx -Output C:\assets\wolf
#>
[CmdletBinding()]
param(
    [string]$GameDir = $(if ($env:SEKIRO_GAME_DIR) { $env:SEKIRO_GAME_DIR } else { 'C:\Program Files\Sekiro' }),
    [ValidatePattern('^(c[0-9]{4}|all)$')][string]$Character = 'c0000',
    [string[]]$Bundle,
    [string]$Output,
    [string]$SoulsFormats = "$PSScriptRoot\..\.cache\dev-tools\dsanimstudio\SoulsFormats.dll",
    [switch]$List
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$repo = [IO.Path]::GetFullPath("$PSScriptRoot\..")

function Get-ArchiveMetadata([string]$Name, [string]$Source, [string]$Sha256) {
    $path = Join-Path $repo ".cache/dev-tools/$Name"
    if (-not (Test-Path -LiteralPath $path)) {
        $null = New-Item -ItemType Directory -Force -Path (Split-Path $path)
        Write-Host "Fetching pinned UXM archive metadata: $Name"
        $url = "https://raw.githubusercontent.com/Nordgaren/UXM-Selective-Unpack/9501be87e272b6dae55e60a13c3f4753ca6fb3bb/UXM/$Source"
        Invoke-WebRequest -Uri $url -OutFile $path
    }
    if ((Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash -ne $Sha256) {
        throw "Archive metadata checksum mismatch: $path"
    }
    return $path
}

function Get-BundleHash([string]$Name) {
    # Sekiro's BHD5 uses the 32-bit path hash documented by UXM ArchiveDictionary.cs.
    $hash = 0L
    foreach ($character_code in $Name.ToLowerInvariant().ToCharArray()) {
        $hash = ($hash * 37 + [int]$character_code) -band 0xffffffffL
    }
    return [uint64]$hash
}

$loose_bundles = @()
$wanted = [Collections.Generic.Dictionary[uint64,string]]::new()
if ($Bundle) {
    $loose_bundles = @($Bundle | ForEach-Object {
        $file = Get-Item -LiteralPath $_
        if ($file.PSIsContainer -or $file.Name -notmatch '\.anibnd(\.dcx)?$') {
            throw "Expected an ANIBND or ANIBND.DCX file: $_"
        }
        $file
    })
    if ($List) { $loose_bundles.FullName; return }
} else {
    if (-not (Test-Path -LiteralPath (Join-Path $GameDir 'Data1.bhd') -PathType Leaf)) {
        throw "No Sekiro archives in $GameDir. Pass -GameDir or use -Bundle for loose files."
    }
    $dictionary = Get-ArchiveMetadata 'SekiroDictionary.txt' 'res/SekiroDictionary.txt' `
        'E7923FB704C45296A4B73D27A768BE51C7265F1418793AFE99C6E6FEC0F92D5F'
    $prefix = if ($Character -eq 'all') { 'c[0-9]{4}' } else { $Character }
    $pattern = "^/chr/$prefix(?:_[a-z0-9]+)*\.anibnd\.dcx$"
    foreach ($name in Get-Content -LiteralPath $dictionary) {
        if ($name -match $pattern) { $wanted[(Get-BundleHash $name)] = $name }
    }
    if ($wanted.Count -eq 0) { throw "No known animation bundles for $Character. Use -Character all -List." }
    if ($List) { $wanted.Values | Sort-Object; return }
}

if (-not (Test-Path -LiteralPath $SoulsFormats -PathType Leaf)) {
    throw 'SoulsFormats.dll not found. Pass -SoulsFormats with the DLL shipped by DS Anim Studio.'
}
$oodle = Join-Path $GameDir 'oo2core_6_win64.dll'
if (-not (Test-Path -LiteralPath $oodle -PathType Leaf)) {
    throw "Sekiro's oo2core_6_win64.dll was not found. Pass the game directory with -GameDir."
}
$formats_path = (Resolve-Path -LiteralPath $SoulsFormats).Path
$null = Add-Type -Path $formats_path
Add-Type -TypeDefinition @'
using System;
using System.IO;
using System.Numerics;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;

public static class SekiroAnimationArchive
{
    private static readonly byte[] HeaderMagic = Encoding.ASCII.GetBytes("BHD5");

    public static void UseOodle(Assembly formats, string path)
    {
        NativeLibrary.SetDllImportResolver(formats, (name, assembly, searchPath) =>
            name.StartsWith("oo2core_6_win64", StringComparison.OrdinalIgnoreCase)
                ? NativeLibrary.Load(path) : IntPtr.Zero);
    }

    // BHD headers use raw RSA blocks. The public modulus and exponent come from UXM metadata.
    public static Stream OpenHeader(string path, string publicKey)
    {
        var raw = File.ReadAllBytes(path);
        if (raw.AsSpan().StartsWith(HeaderMagic)) return new MemoryStream(raw, false);
        using var rsa = RSA.Create();
        rsa.ImportFromPem(publicKey);
        var key = rsa.ExportParameters(false);
        var modulus = new BigInteger(key.Modulus, true, true);
        var exponent = new BigInteger(key.Exponent, true, true);
        int width = key.Modulus.Length;
        if (raw.Length % width != 0) throw new InvalidDataException("Truncated BHD header: " + path);
        var decoded = new byte[raw.Length / width * (width - 1)];
        for (int pos = 0, dst = 0; pos < raw.Length; pos += width, dst += width - 1)
        {
            var block = new BigInteger(raw.AsSpan(pos, width), true, true);
            var bytes = BigInteger.ModPow(block, exponent, modulus).ToByteArray(true, true);
            if (bytes.Length > width - 1) throw new InvalidDataException("Invalid BHD block: " + path);
            bytes.CopyTo(decoded, dst + width - 1 - bytes.Length);
        }
        if (!decoded.AsSpan().StartsWith(HeaderMagic)) throw new InvalidDataException("Invalid BHD header: " + path);
        return new MemoryStream(decoded, false);
    }
}
'@
[SekiroAnimationArchive]::UseOodle([SoulsFormats.BND4].Assembly, (Resolve-Path -LiteralPath $oodle).Path)

if (-not $Output) {
    $Output = Join-Path $repo ".cache/animations/$(if ($Bundle) { 'loose' } else { $Character })"
}
$destination = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Output)
$game_root = (Resolve-Path -LiteralPath $GameDir).Path.TrimEnd('\', '/')
if ($destination.TrimEnd('\', '/') -eq $game_root -or $destination.StartsWith("$game_root\", 'OrdinalIgnoreCase')) {
    throw 'Choose an output folder outside the game directory.'
}
if (Test-Path -LiteralPath $destination) { throw "Output already exists. Choose a new folder: $destination" }

$index = [Collections.Generic.List[object]]::new()
function Export-AnimationBundle([string]$Name, [string]$Source, [byte[]]$Bytes) {
    $contents = [SoulsFormats.BND4]::Read($Bytes)
    $target = Join-Path $destination 'bundles' $Name
    if (Test-Path -LiteralPath $target) { throw "Duplicate bundle name: $Name" }
    $null = New-Item -ItemType Directory -Force -Path $target
    [IO.File]::WriteAllBytes((Join-Path $target $Name), $Bytes)
    $hkx = 0
    $tae = 0
    foreach ($entry in $contents.Files) {
        $leaf = [IO.Path]::GetFileName($entry.Name.Replace('/', '\'))
        if ($leaf -notmatch '^[a-z0-9_.-]+\.(hkx|tae)$') { continue }
        if ($leaf.EndsWith('.hkx', 'OrdinalIgnoreCase')) { $hkx++ } else { $tae++ }
        $filename = Join-Path $target $leaf
        if (Test-Path -LiteralPath $filename) { $filename = Join-Path $target "$($entry.ID)_$leaf" }
        if (Test-Path -LiteralPath $filename) { throw "Duplicate animation entry: $($entry.Name)" }
        [IO.File]::WriteAllBytes($filename, $entry.Bytes)
    }
    $index.Add([pscustomobject]@{ bundle = $Name; source = $Source; hkx_files = $hkx; tae_files = $tae })
    Write-Host "$Name ($hkx HKX, $tae TAE)"
}

foreach ($file in $loose_bundles) {
    Export-AnimationBundle $file.Name $file.FullName ([IO.File]::ReadAllBytes($file.FullName))
}
if ($wanted.Count) {
    $key_file = Get-ArchiveMetadata 'SekiroArchiveKeys.cs' 'ArchiveKeys.cs' `
        'E016CB66FED930D70A60D982B25FAB9EC3729BD7FB1F48BB35C6BF059CA23441'
    $key_section = [regex]::Match((Get-Content -Raw -LiteralPath $key_file), '(?s)\bSekiroKeys\s*=.*?\{(.*?)\};').Groups[1].Value
    foreach ($number in 1..5) {
        $stem = "Data$number"
        $public_key = [regex]::Match($key_section, "(?s)`"$stem`"\]\s*=\s*@`"([^`"]+)`"").Groups[1].Value
        $header_stream = [SekiroAnimationArchive]::OpenHeader((Join-Path $game_root "$stem.bhd"), $public_key)
        try { $header = [SoulsFormats.BHD5]::Read($header_stream, [SoulsFormats.BHD5+Game]::Sekiro) }
        finally { $header_stream.Dispose() }
        $data_stream = [IO.File]::OpenRead((Join-Path $game_root "$stem.bdt"))
        try {
            foreach ($bucket in $header.Buckets) {
                foreach ($entry in $bucket) {
                    $name = $null
                    if (-not $wanted.TryGetValue($entry.FileNameHash, [ref]$name)) { continue }
                    Export-AnimationBundle ([IO.Path]::GetFileName($name)) "$stem.bdt:$name" ($entry.ReadFile($data_stream))
                    $null = $wanted.Remove($entry.FileNameHash)
                }
            }
        } finally { $data_stream.Dispose() }
        if ($wanted.Count -eq 0) { break }
    }
}
if ($index.Count -eq 0) { throw 'No animation bundles were extracted.' }
$manifest = [ordered]@{
    game = 'Sekiro'; format = 'native HKX and TAE'; bundles = $index.ToArray()
    missing_archive_paths = @($wanted.Values | Sort-Object)
}
$manifest | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $destination 'manifest.json') -Encoding utf8
if ($wanted.Count) { Write-Warning "$($wanted.Count) dictionary entries were not present. See manifest.json." }
Write-Host "Extracted $($index.Count) bundles to $destination"
