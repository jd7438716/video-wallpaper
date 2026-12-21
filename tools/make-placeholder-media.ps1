#requires -Version 5.1
<#
    Generates small, original placeholder videos when no sample media is available.
    The project repository intentionally does not include the anime sample clips.

    Usage:
        powershell -ExecutionPolicy Bypass -File .\tools\make-placeholder-media.ps1
#>
[CmdletBinding()]
param(
    [switch]$Force
)

$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $PSScriptRoot
$Media = Join-Path $Root 'media'
New-Item -ItemType Directory -Force -Path $Media | Out-Null

$ffmpeg = Get-Command ffmpeg -ErrorAction SilentlyContinue
if (-not $ffmpeg) {
    throw "ffmpeg was not found in PATH. Install FFmpeg or place your own media in .\media."
}

$clips = @(
    @{ Name = 'wallpaper-900p.mp4'; Width = 1600; Height = 900 },
    @{ Name = 'wallpaper-1080p.mp4'; Width = 1920; Height = 1080 }
)

foreach ($clip in $clips) {
    $output = Join-Path $Media $clip.Name
    if ((Test-Path -LiteralPath $output) -and -not $Force) {
        Write-Host "Keep existing $output"
        continue
    }

    $source = "gradients=s=$($clip.Width)x$($clip.Height):r=30:d=6:c0=0x0B1220:c1=0x1D4ED8:c2=0x0EA5E9:n=3:speed=0.02"
    & $ffmpeg.Source -y -hide_banner -loglevel error -f lavfi -i $source `
        -c:v libx264 -profile:v high -pix_fmt yuv420p -preset medium `
        -crf 22 -g 60 -bf 0 -an -movflags +faststart $output
    if ($LASTEXITCODE -ne 0) {
        throw "ffmpeg failed while generating $output"
    }
    Write-Host "Generated $output"
}
