#requires -Version 5.1
<#
    Packages the current dist folder into release-ready assets.

    Layout:
        release/VideoWallpaper-v<version>-win64.zip
        release/VideoWallpaper-v<version>-win64.exe
        release/SHA256SUMS.txt

    Requires dist to already contain the built exe and both media clips.
#>
[CmdletBinding()]
param(
    [string]$Version,
    [string]$OutDir
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$Root = Split-Path -Parent $PSScriptRoot

$fileVersion = (Get-Content -LiteralPath (Join-Path $Root 'VERSION') -Raw).Trim()
if (-not $Version) {
    $Version = $fileVersion
} elseif ($Version -ne $fileVersion) {
    throw "Requested version '$Version' does not match VERSION '$fileVersion'."
}
if ($Version -notmatch '^[0-9]+\.[0-9]+\.[0-9]+$') {
    throw "Version must be in major.minor.patch form, got '$Version'."
}
if (-not $OutDir) {
    $OutDir = Join-Path $Root 'release'
}

$Dist = Join-Path $Root 'dist'
if (-not (Test-Path -LiteralPath (Join-Path $Dist 'VideoWallpaper.exe'))) {
    throw "dist\VideoWallpaper.exe not found. Run tools\build.ps1 first."
}
foreach ($name in 'wallpaper-900p.mp4', 'wallpaper-1080p.mp4') {
    if (-not (Test-Path -LiteralPath (Join-Path $Dist "media\$name"))) {
        throw "dist\media\$name not found. Run tools\make-placeholder-media.ps1 (or provide your own media) and rebuild."
    }
}

New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$tag = "v$Version"
$zipName = "VideoWallpaper-$tag-win64.zip"
$exeName = "VideoWallpaper-$tag-win64.exe"
$zipPath = Join-Path $OutDir $zipName
$exePath = Join-Path $OutDir $exeName

Remove-Item -LiteralPath $zipPath -Force -ErrorAction SilentlyContinue
Remove-Item -LiteralPath $exePath -Force -ErrorAction SilentlyContinue

Compress-Archive -Path (Join-Path $Dist '*') -DestinationPath $zipPath
Copy-Item -LiteralPath (Join-Path $Dist 'VideoWallpaper.exe') -Destination $exePath -Force

$sumsPath = Join-Path $OutDir 'SHA256SUMS.txt'
$lines = foreach ($file in $zipPath, $exePath) {
    $hash = (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash.ToLowerInvariant()
    "{0}  {1}" -f $hash, (Split-Path -Leaf $file)
}
Set-Content -LiteralPath $sumsPath -Value $lines -Encoding ASCII

Write-Host "Release assets:"
Write-Host "  $zipPath"
Write-Host "  $exePath"
Write-Host "  $sumsPath"
