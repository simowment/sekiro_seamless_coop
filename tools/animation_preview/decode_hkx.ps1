#Requires -Version 7.2
param(
    [Parameter(Mandatory)][string]$Studio,
    [Parameter(Mandatory)][string]$Game,
    [Parameter(Mandatory)][string]$Skeleton,
    [Parameter(Mandatory)][string]$SkeletonBinder,
    [Parameter(Mandatory)][string]$Clip,
    [Parameter(Mandatory)][string]$Binder,
    [Parameter(Mandatory)][string]$Output
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
foreach ($lib in 'SoulsFormats.dll', 'Havoc.dll', 'SoulsAssetPipeline.dll') {
    $null = Add-Type -Path (Join-Path $Studio $lib)
}
$null = [Runtime.InteropServices.NativeLibrary]::Load((Join-Path $Game 'oo2core_6_win64.dll'))

function Read-Havok([string]$Path, [byte[]]$Compendium) {
    $bytes = [IO.File]::ReadAllBytes($Path)
    if ($bytes.Length -ge 8 -and [Text.Encoding]::ASCII.GetString($bytes, 4, 4) -eq 'TAG0') {
        return [SoulsAssetPipeline.Animation.HKX]::GenFakeFromTagFile($bytes, $Compendium)
    }
    return [SoulsAssetPipeline.Animation.HKX]::Read($bytes, [SoulsAssetPipeline.Animation.HKX+HKXVariation]::HKXDS3, $false, $false)
}

function Get-Compendium($Bnd, [string]$Path) {
    $leaf = [IO.Path]::GetFileName($Path)
    $entry = $bnd.Files | Where-Object { [IO.Path]::GetFileName($_.Name) -eq $leaf } | Select-Object -First 1
    if ($null -eq $entry) { throw "The file is not in its original bundle: $leaf" }
    $compendium_path = Split-Path -Path $entry.Name -Parent
    $compendium_header = $bnd.Files | Where-Object {
        $_.Name -like '*.compendium' -and (Split-Path -Path $_.Name -Parent) -eq $compendium_path
    } | Select-Object -First 1
    if ($null -ne $compendium_header) {
        return ,$bnd.ReadFile($compendium_header)
    }
    return $null
}

$bnd = [SoulsFormats.BND4Reader]::new($Binder)
try {
    $compendium = Get-Compendium $bnd $Clip
    if ($SkeletonBinder -eq $Binder) {
        $rig_compendium = Get-Compendium $bnd $Skeleton
    } else {
        $rig_bnd = [SoulsFormats.BND4Reader]::new($SkeletonBinder)
        try { $rig_compendium = Get-Compendium $rig_bnd $Skeleton }
        finally { $rig_bnd.Dispose() }
    }
} finally { $bnd.Dispose() }

$rig_file = Read-Havok $Skeleton $rig_compendium
$clip_file = Read-Havok $Clip $compendium
$rig = $rig_file.DataSection.Objects | Where-Object { $_ -is [SoulsAssetPipeline.Animation.HKX+HKASkeleton] } | Select-Object -First 1
$spline = $clip_file.DataSection.Objects | Where-Object { $_ -is [SoulsAssetPipeline.Animation.HKX+HKASplineCompressedAnimation] } | Select-Object -First 1
$binding = $clip_file.DataSection.Objects | Where-Object { $_ -is [SoulsAssetPipeline.Animation.HKX+HKAAnimationBinding] } | Select-Object -First 1
$motion = $clip_file.DataSection.Objects | Where-Object { $_ -is [SoulsAssetPipeline.Animation.HKX+HKADefaultAnimatedReferenceFrame] } | Select-Object -First 1
if ($null -eq $rig -or $null -eq $spline -or $null -eq $binding) {
    throw 'This bundle does not contain the expected Sekiro skeleton, spline clip and binding.'
}
$name = [IO.Path]::GetFileNameWithoutExtension($Clip)
$animation = [SoulsAssetPipeline.Animation.HavokAnimationData_SplineCompressed]::new($name, $rig, $motion, $binding, $spline)
if ($animation.FrameCount -lt 1 -or $animation.FrameCount -gt 3600 -or $animation.FrameDuration -le 0) {
    throw 'Invalid frame rate or preview exceeds the 3,600-frame limit.'
}

function Convert-Transform($Transform) {
    [double[]]@($Transform.Translation.X, $Transform.Translation.Y, $Transform.Translation.Z,
        $Transform.Rotation.W, $Transform.Rotation.X, $Transform.Rotation.Y, $Transform.Rotation.Z)
}
$rest = @(for ($bone = 0; $bone -lt $rig.Bones.Size; $bone++) {
    [ordered]@{
        name = $rig.Bones[$bone].Name.GetString()
        parent = $rig.ParentIndices[$bone].data
        transform = @(Convert-Transform ([SoulsAssetPipeline.Animation.NewBlendableTransform]::FromHKXTransform($rig.Transforms[$bone])))
    }
})
$frames = [Collections.Generic.List[object]]::new($animation.FrameCount)
for ($frame = 0; $frame -lt $animation.FrameCount; $frame++) {
    $values = [Collections.Generic.List[object]]::new($rig.Bones.Size)
    for ($bone = 0; $bone -lt $rig.Bones.Size; $bone++) {
        if ($animation.HkxBoneIndexToTransformTrackMap[$bone] -ge 0) {
            $values.Add(@(Convert-Transform ($animation.GetTransformOnFrameByBone($bone, $frame, $false))))
        } else { $values.Add($rest[$bone].transform) }
    }
    $frames.Add($values.ToArray())
}
$root_motion = @()
if ($null -ne $animation.RootMotion) {
    $root_motion = @(for ($frame = 0; $frame -lt $animation.FrameCount; $frame++) {
        $sample = $animation.RootMotion.GetSampleClamped($frame * $animation.FrameDuration)
        ,@($sample.X, $sample.Y, $sample.Z, $sample.W)
    })
}
[ordered]@{clip = $name; fps = (1 / $animation.FrameDuration); rest = $rest; frames = $frames.ToArray(); root_motion = $root_motion} |
    ConvertTo-Json -Depth 6 -Compress | Set-Content -LiteralPath $Output -Encoding utf8
