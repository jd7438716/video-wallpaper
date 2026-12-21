#requires -Version 5.1
<#
    Builds VideoWallpaper.exe with the MSVC toolchain found by vswhere and copies the
    runnable package into ..\dist.

    Usage (from any directory):
        powershell -ExecutionPolicy Bypass -File .\tools\build.ps1
#>
[CmdletBinding()]
param(
    [ValidateSet('Release', 'Debug')]
    [string]$Configuration = 'Release'
)

$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $PSScriptRoot
$Build = Join-Path $Root 'build'
$Dist = Join-Path $Root 'dist'
$Vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'

if (-not (Test-Path -LiteralPath $Vswhere)) {
    throw "vswhere.exe not found. Install Visual Studio with the Desktop development with C++ workload."
}

$installationPaths = @(& $Vswhere -products * -property installationPath)
$toolchains = @()
foreach ($installationPath in $installationPaths) {
    if (-not $installationPath) {
        continue
    }
    $vcvars = Join-Path $installationPath 'VC\Auxiliary\Build\vcvars64.bat'
    $vcvarsAll = Join-Path $installationPath 'VC\Auxiliary\Build\vcvarsall.bat'
    if (-not (Test-Path -LiteralPath $vcvars) -or -not (Test-Path -LiteralPath $vcvarsAll)) {
        continue
    }
    $msvcRoot = Join-Path $installationPath 'VC\Tools\MSVC'
    $cl = Get-ChildItem -LiteralPath $msvcRoot -Recurse -Filter cl.exe -ErrorAction SilentlyContinue |
        Select-Object -First 1
    if (-not $cl) {
        continue
    }

    $ninja = Join-Path $installationPath 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe'
    if (-not (Test-Path -LiteralPath $ninja)) {
        $ninja = $null
    }
    $toolchains += [pscustomobject]@{
        InstallationPath = $installationPath
        Vcvars = $vcvars
        Ninja = $ninja
    }
}

if ($toolchains.Count -eq 0) {
    throw "No usable MSVC toolchain found. Install the 'Desktop development with C++' workload."
}

# Prefer an installation that also ships Ninja. If none does, use Ninja from PATH or NMake.
$selected = $toolchains | Where-Object { $_.Ninja } | Select-Object -First 1
if (-not $selected) {
    $selected = $toolchains | Select-Object -First 1
}
$ninjaPath = $selected.Ninja
if (-not $ninjaPath) {
    $systemNinja = Get-Command ninja -ErrorAction SilentlyContinue
    if ($systemNinja) {
        $ninjaPath = $systemNinja.Source
    }
}
$generator = if ($ninjaPath) { 'Ninja' } else { 'NMake Makefiles' }

Write-Host "Toolchain: $($selected.InstallationPath)"
Write-Host "Generator: $generator"
if ($ninjaPath) {
    Write-Host "Ninja: $ninjaPath"
}

$command = 'set VSLANG=1033 && '
if ($ninjaPath) {
    $ninjaDirectory = Split-Path -Parent $ninjaPath
    $command += 'set "PATH=' + $ninjaDirectory + ';%PATH%" && '
}
$command += 'call "' + $selected.Vcvars + '" >nul && '
$command += 'cmake -S "' + $Root + '" -B "' + $Build + '" -G "' + $generator + '" -DCMAKE_BUILD_TYPE=' + $Configuration + ' && '
$command += 'cmake --build "' + $Build + '"'

$buildOutput = & cmd.exe /c $command 2>&1
$buildExit = $LASTEXITCODE
$buildOutput | Where-Object {
    $_ -notmatch '注意: 包含文件:' -and $_ -notmatch 'Note: including file:'
} | ForEach-Object { Write-Host $_ }
if ($buildExit -ne 0) {
    throw "CMake build failed with exit code $buildExit."
}

$exe = Join-Path $Build "bin\VideoWallpaper.exe"
if (-not (Test-Path -LiteralPath $exe)) {
    throw "Build finished but $exe was not found."
}
if (Get-Process -Name VideoWallpaper -ErrorAction SilentlyContinue) {
    throw "VideoWallpaper is running. Exit it from the tray (or stop it) before copying a new build into dist."
}

New-Item -ItemType Directory -Force -Path $Dist, (Join-Path $Dist 'media'), (Join-Path $Dist 'docs') | Out-Null
Copy-Item -LiteralPath $exe -Destination (Join-Path $Dist 'VideoWallpaper.exe') -Force

$sourceConfig = Join-Path $Root 'config.ini'
$distConfig = Join-Path $Dist 'config.ini'
if (-not (Test-Path -LiteralPath $distConfig)) {
    Copy-Item -LiteralPath $sourceConfig -Destination $distConfig
}

$media = Join-Path $Root 'media'
foreach ($name in 'wallpaper-900p.mp4', 'wallpaper-1080p.mp4') {
    $sourceMedia = Join-Path $media $name
    if (Test-Path -LiteralPath $sourceMedia) {
        Copy-Item -LiteralPath $sourceMedia -Destination (Join-Path $Dist "media\$name") -Force
    }
}

$readme = Join-Path $Root 'README.md'
if (Test-Path -LiteralPath $readme) {
    Copy-Item -LiteralPath $readme -Destination (Join-Path $Dist 'README.md') -Force
}
$license = Join-Path $Root 'LICENSE'
if (Test-Path -LiteralPath $license) {
    Copy-Item -LiteralPath $license -Destination (Join-Path $Dist 'LICENSE') -Force
}
$screenshot = Join-Path $Root 'docs\wallpaper-verified.jpg'
if (Test-Path -LiteralPath $screenshot) {
    Copy-Item -LiteralPath $screenshot -Destination (Join-Path $Dist 'docs\wallpaper-verified.jpg') -Force
}
$iconPreview = Join-Path $Root 'docs\icon-preview.png'
if (Test-Path -LiteralPath $iconPreview) {
    Copy-Item -LiteralPath $iconPreview -Destination (Join-Path $Dist 'docs\icon-preview.png') -Force
}

$runBat = Join-Path $Dist 'run.bat'
@'
@echo off
cd /d "%~dp0"
start "" "%~dp0VideoWallpaper.exe"
'@ | Set-Content -LiteralPath $runBat -Encoding ASCII

Write-Host "Done. Runnable package: $Dist"
