# SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
# SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
    Validates the built VST3 with pluginval (Tracktion) at strictness 10. Used by CI; runs locally too.
.DESCRIPTION
    Downloads a pinned pluginval release into build/tools (checked against a SHA-256), runs it against
    the Release VST3 and writes its log to build/pluginval. Exits non-zero if validation fails.
    Build first with ./build.ps1.
.EXAMPLE
    ./tools/pluginval.ps1
#>
param(
    [string] $Plugin = (Join-Path $PSScriptRoot '..\build\release\UmbrielBass_artefacts\Release\VST3\Umbriel Bass.vst3'),
    [int] $Strictness = 10
)

$ErrorActionPreference = 'Stop'
$version = 'v1.0.4'
$sha256 = 'C08E61CE3B96DB41636F8EC7E76F4C7E2C13EBDAC7FA1B5A1F52B4F32EC715AB'

$root = Split-Path $PSScriptRoot
$toolDir = Join-Path $root "build\tools\pluginval-$version"
$exe = Join-Path $toolDir 'pluginval.exe'
if (-not (Test-Path $exe)) {
    New-Item -ItemType Directory -Force $toolDir | Out-Null
    $zip = Join-Path $toolDir 'pluginval_Windows.zip'
    $ProgressPreference = 'SilentlyContinue'
    Invoke-WebRequest "https://github.com/Tracktion/pluginval/releases/download/$version/pluginval_Windows.zip" -OutFile $zip
    $actual = (Get-FileHash $zip -Algorithm SHA256).Hash
    if ($actual -ne $sha256) { Remove-Item $zip; throw "pluginval $version download has SHA-256 $actual, expected $sha256" }
    Expand-Archive $zip -DestinationPath $toolDir -Force
}

$Plugin = (Resolve-Path $Plugin).Path
$logDir = Join-Path $root 'build\pluginval'
New-Item -ItemType Directory -Force $logDir | Out-Null

# pluginval is a GUI-subsystem program, so PowerShell wouldn't wait for it or see its exit code without Start-Process.
$arguments = @('--strictness-level', $Strictness, '--output-dir', "`"$logDir`"", '--validate', "`"$Plugin`"")
$process = Start-Process -FilePath $exe -ArgumentList $arguments -Wait -PassThru -NoNewWindow

if ($process.ExitCode -ne 0) { throw "pluginval failed (exit code $($process.ExitCode)); logs are in $logDir" }
Write-Host "pluginval $version passed at strictness $Strictness" -ForegroundColor Green
