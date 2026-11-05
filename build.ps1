<#
.SYNOPSIS
    Builds Umbriel Bass and optionally runs the test gates.
.DESCRIPTION
    Loads the MSVC x64 environment (like the Developer Command Prompt), then configures and builds
    with CMake + Ninja into build/<config>. Uses Visual Studio's bundled CMake/Ninja when they're not on PATH.
    Works even when the VS install is flagged "reboot required".
.EXAMPLE
    ./build.ps1                  # Release build (formats, tests, bench)
    ./build.ps1 -Test            # Release build + tests (what CI's Windows job runs)
    ./build.ps1 -Gates           # Release build (formats, tests, bench) + tests, then Debug tests (CLAUDE.md gates)
    ./build.ps1 -Test -Category Realtime   # Release build + one test category (Model, Audio, Realtime, State, Shipped)
    ./build.ps1 -Bench           # Release build + CPU benchmark (not a gate)
    ./build.ps1 -Spike           # Release build + UI spike tests with measurements (500 web cycles, CPU, memory)
    ./build.ps1 -Soak            # soak/lifecycle/perf runner (not a gate): self-tests, lifecycle, perf, 60 s soak
    ./build.ps1 -Soak -SoakSeconds 3600 -SoakCategory Soak   # one category, 1 h of audio (the nightly length)
    ./build.ps1 -Package         # Release build, then the release zip + installer in dist/ (tools/package.ps1)
    ./build.ps1 -Gates -Package  # the gates, then packaging
    A fresh configure passes the TONE3000 publishable key from the environment variable UMBRIEL_T3K_PUBLISHABLE_KEY
    when it is set (CI release builds); without it TONE3000 reports "not configured".
#>
param(
    [ValidateSet('Release', 'Debug')] [string] $Config = 'Release',
    [switch] $Test,
    [switch] $Gates,
    [switch] $Package,
    [string] $Category = '',
    [switch] $Bench,
    [switch] $Spike,
    [switch] $Soak,
    [double] $SoakSeconds = 60,
    [string] $SoakCategory = '',
    [string[]] $SoakArgs = @()
)

$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot

function Initialize-MsvcEnvironment {
    if ($env:VSCMD_ARG_TGT_ARCH -eq 'x64') { return }

    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path $vswhere)) { throw 'vswhere.exe not found; is Visual Studio installed?' }
    # -all includes installs flagged incomplete (e.g. waiting on a reboot).
    $vs = & $vswhere -all -prerelease -latest -products * `
        -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vs) { throw 'No Visual Studio with the C++ x64 tools found.' }

    # vcvars64.bat calls vswhere itself and expects it on PATH.
    $env:PATH = "$(Split-Path $vswhere);$env:PATH"
    $vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
    cmd /c "`"$vcvars`" >nul && set" | ForEach-Object {
        if ($_ -match '^([^=]+)=(.*)$') { Set-Item "env:$($Matches[1])" $Matches[2] }
    }

    $bundled = Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake'
    $env:PATH = "$env:PATH;$bundled\CMake\bin;$bundled\Ninja"
}

function Invoke-Build([string] $config, [string[]] $targets) {
    $dir = Join-Path $root "build\$($config.ToLower())"
    if (-not (Test-Path (Join-Path $dir 'CMakeCache.txt'))) {
        $configureArgs = @('-S', $root, '-B', $dir, '-G', 'Ninja', "-DCMAKE_BUILD_TYPE=$config")
        if ($env:UMBRIEL_T3K_PUBLISHABLE_KEY) { $configureArgs += "-DUMBRIEL_T3K_PUBLISHABLE_KEY=$env:UMBRIEL_T3K_PUBLISHABLE_KEY" }
        cmake @configureArgs | Out-Host
        if ($LASTEXITCODE) { throw "CMake configure failed ($config)" }
    }
    $targetArgs = @(); foreach ($t in $targets) { $targetArgs += @('--target', $t) }
    cmake --build $dir @targetArgs | Out-Host
    if ($LASTEXITCODE) { throw "Build failed ($config)" }
    return $dir
}

function Invoke-Tests([string] $dir, [string] $category = '') {
    $exe = Get-ChildItem $dir -Recurse -Filter 'UmbrielBassTests.exe' | Select-Object -First 1
    if (-not $exe) { throw "UmbrielBassTests.exe not found under $dir" }
    if ($category) { & $exe.FullName $category } else { & $exe.FullName }
    if ($LASTEXITCODE) { throw "Tests failed: $($exe.FullName)" }
}

# UI technology spike (N17, Windows only, never shipped): drives the real spike editors on screen.
function Invoke-SpikeTests([string] $dir, [string[]] $arguments = @()) {
    $exe = Get-ChildItem $dir -Recurse -Filter 'UmbrielUiSpikeTests.exe' | Select-Object -First 1
    if (-not $exe) { throw "UmbrielUiSpikeTests.exe not found under $dir" }
    & $exe.FullName @arguments
    if ($LASTEXITCODE) { throw "UI spike tests failed: $($exe.FullName)" }
}

Initialize-MsvcEnvironment

# Soak, lifecycle and perf (N30): builds only UmbrielBassSoak (excluded from the default build, so the gates never build
# or run it) and writes JSON + Markdown reports to build/soak. Timing verdicts apply in Release only.
if ($Soak) {
    $dir = Invoke-Build $Config @('UmbrielBassSoak')
    $exe = Get-ChildItem $dir -Recurse -Filter 'UmbrielBassSoak.exe' | Select-Object -First 1
    if (-not $exe) { throw "UmbrielBassSoak.exe not found under $dir" }
    $soakArguments = @()
    if ($SoakCategory) { $soakArguments += $SoakCategory }
    $soakArguments += @('--seconds', $SoakSeconds.ToString([cultureinfo]::InvariantCulture),'--out', (Join-Path $root 'build\soak')) + $SoakArgs
    & $exe.FullName @soakArguments
    if ($LASTEXITCODE) { throw "Soak checks failed: $($exe.FullName)" }
    return
}

# The shipped formats, the tests and the bench; the never-shipped UI spike (D1 decided) only builds with -Spike.
$shippedTargets = @('UmbrielBass_VST3', 'UmbrielBass_Standalone', 'UmbrielBass_CLAP', 'UmbrielBassTests', 'UmbrielBassBench')

if ($Gates) {
    Invoke-Tests (Invoke-Build 'Release' $shippedTargets)
    Invoke-Tests (Invoke-Build 'Debug' @('UmbrielBassTests'))
    Write-Host 'ALL GATES PASSED' -ForegroundColor Green
    if ($Package) { & (Join-Path $root 'tools\package.ps1') -BuildDir (Join-Path $root 'build\release') }
    return
}

if ($Package -and $Config -ne 'Release') { throw '-Package packages the Release build only.' }
$dir = Invoke-Build $Config $(if ($Spike) { @() } else { $shippedTargets })
if ($Test) { Invoke-Tests $dir $Category }
if ($Package) { & (Join-Path $root 'tools\package.ps1') -BuildDir $dir }
if ($Spike) { Invoke-SpikeTests $dir @('--measure') }
if ($Bench) {
    $bench = Get-ChildItem $dir -Recurse -Filter 'UmbrielBassBench.exe' | Select-Object -First 1
    if (-not $bench) { throw "UmbrielBassBench.exe not found under $dir" }
    & $bench.FullName
}
