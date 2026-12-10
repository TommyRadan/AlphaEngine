# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

<#
.SYNOPSIS
    Configures and builds AlphaEngine, or a game or tool built on it, on Windows.

.DESCRIPTION
    Builds the CMake project in the current directory when that directory
    holds a CMakeLists.txt, and the engine's own repository otherwise. Run it
    from the root of a game's or a tool's repository, which has the engine as
    the submodule alpha\ (AlphaSamples, AlphaEditor), as
    .\alpha\scripts\build.ps1, and from the engine's root as
    .\scripts\build.ps1.

    Detects an installed toolchain:
    - If vcpkg is present at -VcpkgRoot, uses the Visual Studio 2022 generator
      with the vcpkg toolchain file (the setup that setup-windows.ps1, beside
      this script, produces).
    - Otherwise, falls back to MSYS2 UCRT64 (Ninja + g++) if installed.

    Lists the executables the build wrote to Binaries\ (Binaries\<Configuration>\
    with the Visual Studio generator), where the engine, AlphaSamples and
    AlphaEditor write them.

.PARAMETER SourceDir
    The CMake project to build. Defaults to the current directory when it
    holds a CMakeLists.txt, otherwise the engine's repository (the parent of
    this script's directory).

.PARAMETER Toolchain
    auto (default), msvc, or msys2.

.PARAMETER Configuration
    CMake build configuration. Debug, Development, Release, RelWithDebInfo,
    MinSizeRel. Defaults to Release. Development is optimised and keeps the
    tools (the profiler, hot reload, the validation layer) and asserts.

.PARAMETER Clean
    Delete the build directory before configuring.

.PARAMETER VcpkgRoot
    vcpkg install location. Defaults to C:\vcpkg.

.PARAMETER Msys2Root
    MSYS2 install location. Defaults to C:\msys64.

.PARAMETER BuildDir
    Override the build directory (default: <source dir>\build).

.EXAMPLE
    PS> .\alpha\scripts\build.ps1 -Configuration Debug
    (from the root of AlphaSamples or AlphaEditor)
.EXAMPLE
    PS> .\scripts\build.ps1
    PS> .\scripts\build.ps1 -Configuration Debug -Clean
    PS> .\scripts\build.ps1 -Configuration Development
    PS> .\scripts\build.ps1 -Toolchain msys2
    (from the engine's root)
#>
[CmdletBinding()]
param(
    [string]$SourceDir,
    [ValidateSet('auto','msvc','msys2')]
    [string]$Toolchain = 'auto',
    [ValidateSet('Debug','Development','Release','RelWithDebInfo','MinSizeRel')]
    [string]$Configuration = 'Release',
    [switch]$Clean,
    [string]$VcpkgRoot = 'C:\vcpkg',
    [string]$Msys2Root = 'C:\msys64',
    [string]$BuildDir
)

$ErrorActionPreference = 'Stop'

function Write-Step { param([string]$m) Write-Host "==> $m" -ForegroundColor Cyan }
function Write-Ok   { param([string]$m) Write-Host "    $m" -ForegroundColor Green }
function Write-Warn { param([string]$m) Write-Host "    $m" -ForegroundColor Yellow }
function Fail       { param([string]$m) Write-Host "    $m" -ForegroundColor Red; throw $m }

# --- Source and build directories ---
$engineRoot = Split-Path -Parent $PSScriptRoot
if (-not $SourceDir) {
    $here = $PWD.ProviderPath
    if (Test-Path -LiteralPath (Join-Path $here 'CMakeLists.txt')) { $SourceDir = $here }
    else { $SourceDir = $engineRoot }
}
if (-not (Test-Path -LiteralPath $SourceDir)) { Fail "Source directory not found: $SourceDir" }
$SourceDir = (Resolve-Path -LiteralPath $SourceDir).ProviderPath
if (-not (Test-Path -LiteralPath (Join-Path $SourceDir 'CMakeLists.txt'))) {
    Fail "CMakeLists.txt not found in $SourceDir."
}
if (-not $BuildDir) { $BuildDir = Join-Path $SourceDir 'build' }

Write-Step "Source: $SourceDir"
Write-Ok   "Build dir: $BuildDir"
Write-Ok   "Configuration: $Configuration"

# --- Toolchain detection ---
$setupScript = Join-Path $PSScriptRoot 'setup-windows.ps1'
$vcpkgExe = Join-Path $VcpkgRoot 'vcpkg.exe'
$msys2Gpp = Join-Path $Msys2Root 'ucrt64\bin\g++.exe'

if ($Toolchain -eq 'auto') {
    if (Test-Path $vcpkgExe)      { $Toolchain = 'msvc' }
    elseif (Test-Path $msys2Gpp)  { $Toolchain = 'msys2' }
    else { Fail "No toolchain detected. Run $setupScript first (or install MSYS2 at $Msys2Root)." }
}
Write-Step "Toolchain: $Toolchain"

if ($Toolchain -eq 'msvc') {
    if (-not (Test-Path $vcpkgExe)) { Fail "vcpkg not found at $vcpkgExe." }
} else {
    if (-not (Test-Path $msys2Gpp)) { Fail "MSYS2 g++ not found at $msys2Gpp." }
}

# --- Optional clean ---
if ($Clean -and (Test-Path $BuildDir)) {
    Write-Step "Cleaning $BuildDir"
    Remove-Item -Recurse -Force -LiteralPath $BuildDir
    Write-Ok "Removed"
}

# --- Find cmake ---
$cmakeCmd = Get-Command cmake -ErrorAction SilentlyContinue
$cmake = if ($cmakeCmd) { $cmakeCmd.Source } else { $null }
if (-not $cmake) {
    $fallback = if ($Toolchain -eq 'msys2') { Join-Path $Msys2Root 'ucrt64\bin\cmake.exe' } else { $null }
    if ($fallback -and (Test-Path $fallback)) { $cmake = $fallback }
    else { Fail "cmake not found on PATH. Install it ($setupScript handles this) or point PATH at one." }
}
Write-Ok "CMake: $cmake"

# --- Configure + build ---
$configArgs = @('-S', $SourceDir, '-B', $BuildDir)
$buildArgs  = @('--build', $BuildDir)

if ($Toolchain -eq 'msvc') {
    $vcpkgFwd = $VcpkgRoot -replace '\\','/'
    $configArgs += @(
        '-G', 'Visual Studio 17 2022',
        '-A', 'x64',
        "-DCMAKE_TOOLCHAIN_FILE=$vcpkgFwd/scripts/buildsystems/vcpkg.cmake"
    )
    $buildArgs += @('--config', $Configuration)
    $binDir = Join-Path $SourceDir "Binaries\$Configuration"
} else {
    $gppFwd = ($msys2Gpp -replace '\\','/')
    $env:Path = (Join-Path $Msys2Root 'ucrt64\bin') + ';' + $env:Path
    $configArgs += @(
        '-G', 'Ninja',
        "-DCMAKE_BUILD_TYPE=$Configuration",
        "-DCMAKE_CXX_COMPILER=$gppFwd"
    )
    $binDir = Join-Path $SourceDir 'Binaries'
}

Write-Step "Configuring"
& $cmake @configArgs
if ($LASTEXITCODE -ne 0) { Fail "cmake configure failed (exit $LASTEXITCODE)." }
Write-Ok "Configure succeeded"

Write-Step "Building"
& $cmake @buildArgs
if ($LASTEXITCODE -ne 0) { Fail "cmake build failed (exit $LASTEXITCODE)." }
Write-Ok "Build succeeded"

# --- List the executables ---
# A game defined on its own (a copy of AlphaSamples' hello_world) writes its
# executable to the build directory instead of Binaries\.
Write-Step "Executables"
$exes = @()
foreach ($dir in @($binDir, (Join-Path $BuildDir $Configuration), $BuildDir)) {
    if (Test-Path -LiteralPath $dir) {
        $exes = @(Get-ChildItem -LiteralPath $dir -Filter '*.exe' -File)
        if ($exes.Count -gt 0) { break }
    }
}
if ($exes.Count -eq 0) {
    Write-Warn "No executable found in $binDir or $BuildDir."
} else {
    foreach ($exe in $exes) { Write-Ok ("{0} ({1:N0} bytes)" -f $exe.FullName, $exe.Length) }
}

Write-Host ""
Write-Host "Build complete." -ForegroundColor Green
