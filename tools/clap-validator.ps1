# SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
# SPDX-License-Identifier: AGPL-3.0-or-later

<#
.SYNOPSIS
    Validates the built CLAP with clap-validator (free-audio). Used by CI; runs locally too.
.DESCRIPTION
    Downloads a pinned clap-validator release into build/tools (checked against a SHA-256), runs its full test
    suite against the Release CLAP and writes the report to build/clap-validator. Exits non-zero if any test fails.
    Build first with ./build.ps1.
.EXAMPLE
    ./tools/clap-validator.ps1
#>
param(
    [string] $Plugin = (Join-Path $PSScriptRoot '..\build\release\UmbrielBass_artefacts\Release\CLAP\Umbriel Bass.clap')
)

$ErrorActionPreference = 'Stop'
$version = '0.4.1'
$asset = 'clap-validator-0.4.1-127-g152b982-windows.zip'
$sha256 = 'D935C3AF0A45C3911EA2E900F4AA5D6709DAC82BB485F0C4CE28648AB2CD0C10'

$root = Split-Path $PSScriptRoot
$toolDir = Join-Path $root "build\tools\clap-validator-$version"
$exe = Join-Path $toolDir 'clap-validator.exe'
if (-not (Test-Path $exe)) {
    New-Item -ItemType Directory -Force $toolDir | Out-Null
    $zip = Join-Path $toolDir $asset
    $ProgressPreference = 'SilentlyContinue'
    Invoke-WebRequest "https://github.com/free-audio/clap-validator/releases/download/$version/$asset" -OutFile $zip
    $actual = (Get-FileHash $zip -Algorithm SHA256).Hash
    if ($actual -ne $sha256) { Remove-Item $zip; throw "clap-validator $version download has SHA-256 $actual, expected $sha256" }
    Expand-Archive $zip -DestinationPath $toolDir -Force
}

$Plugin = (Resolve-Path $Plugin).Path
$logDir = Join-Path $root 'build\clap-validator'
New-Item -ItemType Directory -Force $logDir | Out-Null
$log = Join-Path $logDir 'clap-validator.txt'

# Windows PowerShell turns redirected native stderr into errors, which 'Stop' would make fatal mid-run.
$ErrorActionPreference = 'Continue'
& $exe validate $Plugin 2>&1 | ForEach-Object { "$_" } | Tee-Object -FilePath $log | Out-Host
$exitCode = $LASTEXITCODE
$ErrorActionPreference = 'Stop'
if ($exitCode) { throw "clap-validator failed (exit code $exitCode); report is in $log" }
Write-Host "clap-validator $version passed" -ForegroundColor Green
