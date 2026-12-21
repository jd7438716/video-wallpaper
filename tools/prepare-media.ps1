#requires -Version 5.1
<#
    Recreates media\wallpaper-900p.mp4 and media\wallpaper-1080p.mp4 from a source clip.

    Requirements: ffmpeg on PATH.
    Example:
        powershell -ExecutionPolicy Bypass -File .\tools\prepare-media.ps1 `
            -Source "D:\Downloads\机甲少女-第19集-大鸟-7721379859486883155.mp4"
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$Source,
    [string]$OutDir
)

$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $PSScriptRoot
if (-not $OutDir) {
    $OutDir = Join-Path $Root 'media'
}

if (-not (Test-Path -LiteralPath $Source -PathType Leaf)) {
    throw "Source video not found: $Source"
}
if (-not (Get-Command ffmpeg -ErrorAction SilentlyContinue)) {
    throw "ffmpeg is not on PATH."
}
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

# H.264 High, 8-bit 4:2:0, 30 fps, no audio, no B-frames, 2 reference frames.
# - no audio stream at all
# - 2 s GOP with a keyframe at t=0 (fast loop restart)
# - no B-frames / only 2 refs to keep the decoder's frame pool small
# - BT.709 limited range tags carried in the bitstream
$commonArgs = @(
    '-hide_banner', '-loglevel', 'error', '-y',
    '-i', $Source,
    '-an',
    '-map', '0:v:0',
    '-c:v', 'libx264',
    '-preset', 'slow',
    '-crf', '19',
    '-profile:v', 'high',
    '-level', '4.0',
    '-pix_fmt', 'yuv420p',
    '-r', '30',
    '-x264-params', 'keyint=60:min-keyint=60:scenecut=0:ref=2:bframes=0',
    '-movflags', '+faststart',
    '-map_metadata', '-1',
    '-color_primaries', 'bt709',
    '-color_trc', 'bt709',
    '-colorspace', 'bt709',
    '-color_range', 'tv'
)

$outputs = @(
    @{ Size = '1600:900'; Name = 'wallpaper-900p.mp4' },
    @{ Size = '1920:1080'; Name = 'wallpaper-1080p.mp4' }
)

foreach ($output in $outputs) {
    $path = Join-Path $OutDir $output.Name
    $filter = "scale=$($output.Size):force_original_aspect_ratio=increase:flags=lanczos,crop=$($output.Size)"
    $arguments = $commonArgs + @('-vf', $filter, $path)
    Write-Host "Encoding $($output.Name) ..."
    & ffmpeg @arguments
    if ($LASTEXITCODE -ne 0) {
        throw "ffmpeg failed for $($output.Name) (exit $LASTEXITCODE)."
    }
}

Get-ChildItem -LiteralPath $OutDir -Filter 'wallpaper-*.mp4' |
    Select-Object Name, Length |
    Format-Table -AutoSize
