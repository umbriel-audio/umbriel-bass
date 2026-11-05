# SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
# SPDX-License-Identifier: AGPL-3.0-or-later
<#
.SYNOPSIS
    Packages the Release build into the two Windows release artefacts and verifies them.
.DESCRIPTION
    From build/release (run ./build.ps1 first, or ./build.ps1 -Package for both) it writes to dist/:
      UmbrielBass-<version>-windows-x64.zip         Umbriel Bass.vst3 (bundle), Umbriel Bass.clap, Umbriel Bass.exe,
                                                    LICENSE, THIRD_PARTY_NOTICES.md, INSTALL.txt
      UmbrielBass-<version>-windows-x64-setup.exe   unsigned Inno Setup installer (installer/UmbrielBass.iss)
      SHA256SUMS.txt                                SHA-256 of both, in `sha256sum -c` format
    plus the installer's file manifest (checked here, not a release asset). <version> is the CMake project VERSION,
    read from build/<config>/umbriel-version.txt, which CMake writes at configure time (one source of truth).
    Then it verifies dist/: the zip's entries (exactly the expected files, '/' separators, binaries identical to the
    build), the installer (a PE file of plausible size whose manifest lists every expected file) and the checksums.
    Works in Windows PowerShell 5.1 and PowerShell 7. Needs no compiler environment.
.EXAMPLE
    ./tools/package.ps1                     # package build/release into dist/ and verify
    ./tools/package.ps1 -Verify             # only verify an existing dist/
    ./tools/package.ps1 -ZipOnly            # no installer (no Inno Setup needed)
    ./tools/package.ps1 -Iscc 'D:\Inno Setup 6\ISCC.exe' -ExpectedVersion 0.1.0
#>
param(
    [string] $BuildDir = '',
    [string] $OutDir = '',
    # ISCC.exe; otherwise the ISCC environment variable, the per-user Inno Setup 6 install, Program Files (x86),
    # Program Files, then PATH.
    [string] $Iscc = '',
    # Fail unless the CMake version is this one (CI passes the tag without its "v").
    [string] $ExpectedVersion = '',
    [switch] $Verify,
    [switch] $ZipOnly
)

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
if (-not $BuildDir) { $BuildDir = Join-Path $root 'build\release' }
if (-not $OutDir) { $OutDir = Join-Path $root 'dist' }
$BuildDir = [System.IO.Path]::GetFullPath($BuildDir)
$OutDir = [System.IO.Path]::GetFullPath($OutDir)

Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem

$vst3Name = 'Umbriel Bass.vst3'
$clapName = 'Umbriel Bass.clap'
$exeName = 'Umbriel Bass.exe'
# Every entry the zip must hold (and nothing else outside the VST3 bundle).
$requiredZipEntries = @(
    "$vst3Name/Contents/x86_64-win/$vst3Name",
    "$vst3Name/Contents/Resources/moduleinfo.json",
    $clapName,
    $exeName,
    'LICENSE',
    'THIRD_PARTY_NOTICES.md',
    'INSTALL.txt'
)
# Entries that are build binaries: the zip's copy must be byte-identical to the build's.
$binaryEntries = @{
    "$vst3Name/Contents/x86_64-win/$vst3Name" = "VST3\$vst3Name\Contents\x86_64-win\$vst3Name"
    $clapName = "CLAP\$clapName"
    $exeName = "Standalone\$exeName"
}

function Get-Version {
    $file = Join-Path $BuildDir 'umbriel-version.txt'
    if (-not (Test-Path $file)) { throw "No ${file}: configure and build first (./build.ps1)." }
    $version = (Get-Content $file -Raw).Trim()
    if ($version -notmatch '^\d+\.\d+\.\d+$') { throw "Unexpected version '$version' in $file" }
    if ($ExpectedVersion -and $version -ne $ExpectedVersion) {
        throw "The CMake project VERSION is $version but $ExpectedVersion was expected (tag and CMakeLists.txt disagree)."
    }
    return $version
}

function Get-ArtefactDir { return Join-Path $BuildDir 'UmbrielBass_artefacts\Release' }

function Get-Names([string] $version) {
    return @{
        Zip = "UmbrielBass-$version-windows-x64.zip"
        Setup = "UmbrielBass-$version-windows-x64-setup.exe"
        Manifest = "UmbrielBass-$version-windows-x64-setup-manifest.txt"
        Sums = 'SHA256SUMS.txt'
    }
}

function Assert-Artefacts([string] $version) {
    $art = Get-ArtefactDir
    $missing = @()
    foreach ($relative in @($binaryEntries.Values) + @("VST3\$vst3Name\Contents\Resources\moduleinfo.json")) {
        if (-not (Test-Path -LiteralPath (Join-Path $art $relative) -PathType Leaf)) { $missing += (Join-Path $art $relative) }
    }
    if ($missing) { throw "Missing build artefacts (run ./build.ps1):`n  $($missing -join "`n  ")" }
    # A stale build from another version must not be packaged under this version's name.
    $exeVersion = (Get-Item -LiteralPath (Join-Path $art "Standalone\$exeName")).VersionInfo.ProductVersion
    if ($exeVersion -ne $version) {
        throw "$exeName reports version '$exeVersion', not ${version}: rebuild (./build.ps1) before packaging."
    }
}

function Find-Iscc {
    if ($Iscc) {
        if (Test-Path -LiteralPath $Iscc -PathType Leaf) { return $Iscc }
        throw "ISCC not found at -Iscc '$Iscc'."
    }
    $candidates = @()
    if ($env:ISCC) { $candidates += $env:ISCC }
    if ($env:LOCALAPPDATA) { $candidates += (Join-Path $env:LOCALAPPDATA 'Programs\Inno Setup 6\ISCC.exe') }
    if (${env:ProgramFiles(x86)}) { $candidates += (Join-Path ${env:ProgramFiles(x86)} 'Inno Setup 6\ISCC.exe') }
    if ($env:ProgramFiles) { $candidates += (Join-Path $env:ProgramFiles 'Inno Setup 6\ISCC.exe') }
    foreach ($c in $candidates) { if (Test-Path -LiteralPath $c -PathType Leaf) { return $c } }
    $onPath = Get-Command 'iscc.exe' -ErrorAction SilentlyContinue
    if ($onPath) { return $onPath.Source }
    return $null
}

function Write-TextFile([string] $path, [string] $text) {
    [System.IO.File]::WriteAllText($path, $text, (New-Object System.Text.UTF8Encoding($false)))
}

function Get-Sha256([string] $path) { return (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant() }

function New-Stage([string] $version) {
    $stage = Join-Path $root 'build\package\stage'
    if (Test-Path $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
    New-Item -ItemType Directory -Force $stage | Out-Null
    $art = Get-ArtefactDir
    Copy-Item -LiteralPath (Join-Path $art "VST3\$vst3Name") -Destination $stage -Recurse
    Copy-Item -LiteralPath (Join-Path $art "CLAP\$clapName") -Destination $stage
    Copy-Item -LiteralPath (Join-Path $art "Standalone\$exeName") -Destination $stage
    Copy-Item -LiteralPath (Join-Path $root 'LICENSE') -Destination $stage
    Copy-Item -LiteralPath (Join-Path $root 'THIRD_PARTY_NOTICES.md') -Destination $stage
    $install = (Get-Content -LiteralPath (Join-Path $root 'installer\INSTALL.txt') -Raw).Replace('@VERSION@', $version)
    # Notepad-friendly line endings whatever the checkout's.
    Write-TextFile (Join-Path $stage 'INSTALL.txt') (($install -replace "`r`n", "`n") -replace "`n", "`r`n")
    return $stage
}

function New-Zip([string] $stage, [string] $zipPath) {
    if (Test-Path -LiteralPath $zipPath) { Remove-Item -LiteralPath $zipPath -Force }
    # Entries are written one by one with '/' separators (Windows PowerShell's Compress-Archive writes '\').
    $zip = [System.IO.Compression.ZipFile]::Open($zipPath, [System.IO.Compression.ZipArchiveMode]::Create)
    try {
        $stageFull = (Resolve-Path -LiteralPath $stage).Path.TrimEnd('\') + '\'
        Get-ChildItem -LiteralPath $stage -Recurse -File | Sort-Object FullName | ForEach-Object {
            $name = $_.FullName.Substring($stageFull.Length).Replace('\', '/')
            [System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
                $zip, $_.FullName, $name, [System.IO.Compression.CompressionLevel]::Optimal) | Out-Null
        }
    }
    finally { $zip.Dispose() }
}

function Invoke-Iscc([string] $iscc, [string] $version, [string] $stage) {
    $script = Join-Path $root 'installer\UmbrielBass.iss'
    & $iscc '/Q' "/O$OutDir" "/DAppVersion=$version" "/DStageDir=$stage" $script | Out-Host
    if ($LASTEXITCODE) { throw "ISCC failed (exit $LASTEXITCODE) compiling $script" }
}

function Test-Dist([string] $version) {
    $names = Get-Names $version
    $problems = New-Object System.Collections.Generic.List[string]
    $zipPath = Join-Path $OutDir $names.Zip
    $setupPath = Join-Path $OutDir $names.Setup
    $zipHashes = @{}

    # The zip: exactly the expected entries, '/' separators, non-empty, binaries identical to the build's.
    if (-not (Test-Path -LiteralPath $zipPath)) { $problems.Add("missing $($names.Zip)") }
    else {
        $zip = [System.IO.Compression.ZipFile]::OpenRead($zipPath)
        try {
            $entries = @{}
            foreach ($e in $zip.Entries) { $entries[$e.FullName] = $e }
            foreach ($required in $requiredZipEntries) {
                if (-not $entries.ContainsKey($required)) { $problems.Add("zip lacks '$required'") }
                elseif ($entries[$required].Length -le 0) { $problems.Add("zip entry '$required' is empty") }
            }
            foreach ($name in $entries.Keys) {
                if ($name.Contains('\')) { $problems.Add("zip entry '$name' uses '\'") }
                if (($requiredZipEntries -notcontains $name) -and -not $name.StartsWith("$vst3Name/")) {
                    $problems.Add("unexpected zip entry '$name'")
                }
                if ($name -match '\.(lib|exp|pdb|ilk)$') { $problems.Add("build by-product in the zip: '$name'") }
            }
            foreach ($name in $entries.Keys) {
                $stream = $entries[$name].Open()
                try {
                    $sha = [System.Security.Cryptography.SHA256]::Create()
                    $zipHashes[$name] = (($sha.ComputeHash($stream) | ForEach-Object { $_.ToString('x2') }) -join '')
                }
                finally { $stream.Dispose() }
            }
            $art = Get-ArtefactDir
            foreach ($entryName in $binaryEntries.Keys) {
                $built = Join-Path $art $binaryEntries[$entryName]
                if (-not $zipHashes.ContainsKey($entryName) -or -not (Test-Path -LiteralPath $built)) { continue }
                if ($zipHashes[$entryName] -ne (Get-Sha256 $built)) {
                    $problems.Add("zip entry '$entryName' differs from the build's $built")
                }
            }
            Write-Host "zip: $($entries.Count) entries"
            foreach ($name in ($entries.Keys | Sort-Object)) { Write-Host "  $name ($($entries[$name].Length) bytes)" }
        }
        finally { $zip.Dispose() }
    }

    # The installer: a Windows executable of plausible size whose manifest lists every installed file.
    if (-not $ZipOnly) {
        if (-not (Test-Path -LiteralPath $setupPath)) { $problems.Add("missing $($names.Setup)") }
        else {
            $size = (Get-Item -LiteralPath $setupPath).Length
            $bytes = New-Object byte[] 2
            $fs = [System.IO.File]::OpenRead($setupPath)
            try { $fs.Read($bytes, 0, 2) | Out-Null } finally { $fs.Dispose() }
            if ($bytes[0] -ne 0x4D -or $bytes[1] -ne 0x5A) { $problems.Add("$($names.Setup) is not a Windows executable") }
            # The plugin binaries alone compress to several MB.
            if ($size -lt 2MB) { $problems.Add("$($names.Setup) is only $size bytes") }
            Write-Host "installer: $($names.Setup) ($size bytes)"
            $manifestPath = Join-Path $OutDir $names.Manifest
            if (-not (Test-Path -LiteralPath $manifestPath)) { $problems.Add("missing the installer manifest $($names.Manifest)") }
            else {
                # ISCC's manifest is tab-separated: SourceFilename (under the stage folder) and SHA256Sum per file. The
                # installer must hold exactly the zip's files, byte for byte.
                $rows = @(Get-Content -LiteralPath $manifestPath | ConvertFrom-Csv -Delimiter "`t")
                # Older Inno Setup versions write no SHA256Sum column: then only the file list is compared.
                $hasHashes = $rows.Count -gt 0 -and ($rows[0].PSObject.Properties.Name -contains 'SHA256Sum')
                if (-not $hasHashes) { Write-Host 'installer manifest has no SHA-256 column (older Inno Setup): comparing names only' }
                $installed = @{}
                foreach ($row in $rows) {
                    $source = [string] $row.SourceFilename
                    $at = $source.IndexOf('\stage\', [System.StringComparison]::OrdinalIgnoreCase)
                    if ($at -lt 0) { $problems.Add("installer manifest: unexpected source '$source'"); continue }
                    $installed[$source.Substring($at + 7).Replace('\', '/')] = ([string] $row.SHA256Sum).ToLowerInvariant()
                }
                foreach ($name in $installed.Keys) {
                    if (-not $zipHashes.ContainsKey($name)) { $problems.Add("installer holds '$name', the zip doesn't") }
                    elseif ($hasHashes -and $installed[$name] -ne $zipHashes[$name]) { $problems.Add("installer's '$name' differs from the zip's") }
                }
                foreach ($name in $zipHashes.Keys) {
                    if (-not $installed.ContainsKey($name)) { $problems.Add("installer manifest doesn't list '$name'") }
                }
                Write-Host "installer manifest: $($installed.Count) files"
            }
        }
    }

    # The checksums: one line per artefact, each matching.
    $sumsPath = Join-Path $OutDir $names.Sums
    if (-not (Test-Path -LiteralPath $sumsPath)) { $problems.Add("missing $($names.Sums)") }
    else {
        $expectedFiles = @($names.Zip)
        if (-not $ZipOnly) { $expectedFiles += $names.Setup }
        $lines = @(Get-Content -LiteralPath $sumsPath | Where-Object { $_.Trim() })
        $listed = @{}
        foreach ($line in $lines) {
            if ($line -match '^([0-9a-f]{64})  (.+)$') { $listed[$Matches[2]] = $Matches[1] }
            else { $problems.Add("bad line in $($names.Sums): '$line'") }
        }
        foreach ($f in $expectedFiles) {
            $path = Join-Path $OutDir $f
            if (-not $listed.ContainsKey($f)) { $problems.Add("$($names.Sums) doesn't list $f") }
            elseif ((Test-Path -LiteralPath $path) -and $listed[$f] -ne (Get-Sha256 $path)) { $problems.Add("$($names.Sums): $f doesn't match") }
        }
    }

    if ($problems.Count) { throw "Package verification failed:`n  $($problems -join "`n  ")" }
    Write-Host "Package verified: $OutDir" -ForegroundColor Green
}

$version = Get-Version
$names = Get-Names $version

if ($Verify) {
    Test-Dist $version
    return
}

Assert-Artefacts $version
New-Item -ItemType Directory -Force $OutDir | Out-Null
foreach ($n in $names.Values) {
    $p = Join-Path $OutDir $n
    if (Test-Path -LiteralPath $p) { Remove-Item -LiteralPath $p -Force }
}

$stage = New-Stage $version
New-Zip $stage (Join-Path $OutDir $names.Zip)
Write-Host "Wrote $($names.Zip)"

$isccError = $null
if (-not $ZipOnly) {
    $isccPath = Find-Iscc
    if ($isccPath) {
        Write-Host "Compiling the installer with $isccPath"
        Invoke-Iscc $isccPath $version $stage
        Write-Host "Wrote $($names.Setup)"
    }
    else {
        $isccError = 'Inno Setup 6 (ISCC.exe) not found, so no installer was built (the zip was). Install Inno Setup 6, ' +
            'or pass -Iscc <path to ISCC.exe> or set ISCC; -ZipOnly packages the zip alone.'
    }
}

$sums = @($names.Zip)
if (-not $ZipOnly -and -not $isccError) { $sums += $names.Setup }
$sumsText = ($sums | ForEach-Object { "$(Get-Sha256 (Join-Path $OutDir $_))  $_" }) -join "`n"
Write-TextFile (Join-Path $OutDir $names.Sums) ($sumsText + "`n")
Write-Host "Wrote $($names.Sums)"

if ($isccError) { throw $isccError }
Test-Dist $version
