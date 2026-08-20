[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$SourceDir,
    [string]$InstallDir = "$env:ProgramFiles\HardwareMonitor",
    [switch]$RegisterService
)

$ErrorActionPreference = "Stop"
$source = (Resolve-Path $SourceDir).Path
$programData = Join-Path $env:ProgramData "HardwareMonitor"
$startMenu = Join-Path $env:ProgramData "Microsoft\Windows\Start Menu\Programs\Hardware Monitor"
$desktop = [Environment]::GetFolderPath("CommonDesktopDirectory")

New-Item -ItemType Directory -Force -Path $InstallDir, $programData,
    (Join-Path $programData "sessions"), (Join-Path $programData "crashdumps"),
    (Join-Path $programData "plugins"), $startMenu | Out-Null
Copy-Item (Join-Path $source "HardwareMonitor.exe") $InstallDir -Force
if (Test-Path (Join-Path $source "HardwareMonitorOverlay.exe")) {
    Copy-Item (Join-Path $source "HardwareMonitorOverlay.exe") $InstallDir -Force
}
foreach ($file in @("config.ini", "devices.json", "README.txt")) {
    $candidate = Join-Path $source $file
    if (-not (Test-Path $candidate)) {
        $candidate = Join-Path $PSScriptRoot "..\packaging\$file"
    }
    if (Test-Path $candidate) {
        Copy-Item $candidate $InstallDir -Force
    }
}
if (Test-Path (Join-Path $source "plugins")) {
    Copy-Item (Join-Path $source "plugins\*") (Join-Path $InstallDir "plugins") -Recurse -Force
}

$shell = New-Object -ComObject WScript.Shell
foreach ($shortcutPath in @(
    (Join-Path $startMenu "Hardware Monitor.lnk"),
    (Join-Path $desktop "Hardware Monitor.lnk"))) {
    $shortcut = $shell.CreateShortcut($shortcutPath)
    $shortcut.TargetPath = Join-Path $InstallDir "HardwareMonitor.exe"
    $shortcut.WorkingDirectory = $InstallDir
    $shortcut.Arguments = "--monitor"
    $shortcut.Save()
}

$runKey = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Run"
New-ItemProperty -Path $runKey -Name "HardwareMonitor" `
    -Value (Join-Path $InstallDir "HardwareMonitor.exe") -PropertyType String -Force | Out-Null

if ($RegisterService) {
    $binary = Join-Path $InstallDir "HardwareMonitor.exe"
    & sc.exe create HardwareMonitor binPath= "`"$binary`"" start= auto DisplayName= "Hardware Monitor" | Out-Null
    & sc.exe description HardwareMonitor "Hardware telemetry and peripheral management service" | Out-Null
}

Write-Output "Hardware Monitor deployed to $InstallDir"
