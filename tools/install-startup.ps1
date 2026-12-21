#requires -Version 5.1
<#
    Enables or removes the per-user Run entry used by the tray menu's "开机启动" toggle.

    This script is optional and is never run automatically. It does not require
    administrator rights.

        powershell -ExecutionPolicy Bypass -File .\tools\install-startup.ps1
        powershell -ExecutionPolicy Bypass -File .\tools\install-startup.ps1 -Remove
#>
[CmdletBinding()]
param(
    [switch]$Remove
)

$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $PSScriptRoot
$Exe = Join-Path $Root 'dist\VideoWallpaper.exe'
$RunKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
$ValueName = 'VideoWallpaper'
$OldStartupShortcut = Join-Path ([Environment]::GetFolderPath('Startup')) 'Video Wallpaper.lnk'

# Older builds of this script used a Startup-folder shortcut. Remove it so the
# Run entry is the single source of truth.
if (Test-Path -LiteralPath $OldStartupShortcut) {
    Remove-Item -LiteralPath $OldStartupShortcut -Force
}

if ($Remove) {
    $value = Get-ItemProperty -Path $RunKey -Name $ValueName -ErrorAction SilentlyContinue
    if ($null -ne $value) {
        Remove-ItemProperty -Path $RunKey -Name $ValueName -Force
        Write-Host "Removed HKCU Run entry '$ValueName'."
    } else {
        Write-Host "No HKCU Run entry found."
    }
    return
}

if (-not (Test-Path -LiteralPath $Exe)) {
    throw "Executable not found: $Exe (run tools\build.ps1 first)."
}

Set-ItemProperty -Path $RunKey -Name $ValueName -Value ('"' + $Exe + '"')
Write-Host "Enabled startup: $RunKey\$ValueName = `"$Exe`""
