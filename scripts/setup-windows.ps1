# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

<#
.SYNOPSIS
    Bootstraps a Windows 11 machine so AlphaEngine, and the games and tools
    built on it, can be built and run with MSVC.

.DESCRIPTION
    Installs Git, Visual Studio 2022 Build Tools (C++ workload), CMake, the
    Vulkan SDK and vcpkg. The Vulkan SDK supplies the Vulkan headers and
    loader, the HLSL compiler (DXC) and SPIRV-Cross; every other library is
    fetched and built from source by the engine's CMake via FetchContent, so
    no vcpkg packages need to be installed. Safe to re-run: every step skips
    work that has already been done.

    After completion, build with build.ps1, beside this script, from the root
    of the repository to build: in a game's or a tool's repository, which has
    the engine as the submodule alpha\ (AlphaSamples, AlphaEditor),

        .\alpha\scripts\build.ps1 -Configuration Debug

    and in the engine's own repository

        .\scripts\build.ps1 -Configuration Debug

    The executables are written to Binaries\Debug\.

.PARAMETER VcpkgRoot
    Location where vcpkg is (or will be) installed. Defaults to C:\vcpkg.

.EXAMPLE
    PS> .\alpha\scripts\setup-windows.ps1
    (from the root of AlphaSamples or AlphaEditor)
.EXAMPLE
    PS> .\scripts\setup-windows.ps1
    (from the engine's root)
#>
[CmdletBinding()]
param(
    [string]$VcpkgRoot = 'C:\vcpkg'
)

$ErrorActionPreference = 'Stop'

function Write-Step { param([string]$Message) Write-Host "==> $Message" -ForegroundColor Cyan }
function Write-Ok   { param([string]$Message) Write-Host "    $Message" -ForegroundColor Green }

if (-not [System.Environment]::OSVersion.Platform.ToString().StartsWith('Win')) {
    throw "This script only runs on Windows."
}

Write-Step "Checking for winget"
$winget = Get-Command winget -ErrorAction SilentlyContinue
if (-not $winget) {
    throw "winget is not available. Install 'App Installer' from the Microsoft Store, then re-run this script."
}
Write-Ok "winget found"

Write-Step "Installing Git (if missing)"
if (Get-Command git -ErrorAction SilentlyContinue) {
    Write-Ok "Git already installed"
} else {
    winget install --id Git.Git --silent --accept-package-agreements --accept-source-agreements | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "Failed to install Git (exit $LASTEXITCODE)." }
    # Refresh PATH for this session so `git` is usable below.
    $env:Path = [Environment]::GetEnvironmentVariable('Path','Machine') + ';' + [Environment]::GetEnvironmentVariable('Path','User')
    Write-Ok "Git installed"
}

Write-Step "Installing Visual Studio 2022 Build Tools with C++ workload (if missing)"
# vswhere.exe ships with any VS installation and is the canonical way to detect one.
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$hasVcTools = $false
if (Test-Path $vswhere) {
    $found = & $vswhere -products '*' -requires Microsoft.VisualStudio.Workload.VCTools -latest -property installationPath 2>$null
    if ($LASTEXITCODE -eq 0 -and $found) { $hasVcTools = $true }
}
if ($hasVcTools) {
    Write-Ok "Visual Studio Build Tools with C++ workload already installed"
} else {
    Write-Host "    Installing - this is a multi-GB download and may take a while..."
    winget install --id Microsoft.VisualStudio.2022.BuildTools `
        --silent --accept-package-agreements --accept-source-agreements `
        --override "--wait --quiet --norestart --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended" | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "Failed to install VS Build Tools (exit $LASTEXITCODE)." }
    Write-Ok "Visual Studio Build Tools installed"
}

Write-Step "Installing CMake (if missing)"
if (Get-Command cmake -ErrorAction SilentlyContinue) {
    Write-Ok "CMake already on PATH"
} else {
    winget install --id Kitware.CMake --silent --accept-package-agreements --accept-source-agreements | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "Failed to install CMake (exit $LASTEXITCODE)." }
    $env:Path = [Environment]::GetEnvironmentVariable('Path','Machine') + ';' + [Environment]::GetEnvironmentVariable('Path','User')
    Write-Ok "CMake installed"
}

Write-Step "Installing the Vulkan SDK (if missing)"
# The LunarG installer sets VULKAN_SDK for the machine; a terminal opened
# before the install does not see it yet.
$vulkanSdk = $env:VULKAN_SDK
if (-not $vulkanSdk) { $vulkanSdk = [Environment]::GetEnvironmentVariable('VULKAN_SDK','Machine') }
if ($vulkanSdk -and (Test-Path $vulkanSdk)) {
    Write-Ok "Vulkan SDK already installed at $vulkanSdk"
} else {
    winget install --exact --id KhronosGroup.VulkanSDK --silent --accept-package-agreements --accept-source-agreements | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "Failed to install the Vulkan SDK (exit $LASTEXITCODE)." }
    $env:VULKAN_SDK = [Environment]::GetEnvironmentVariable('VULKAN_SDK','Machine')
    $env:Path = [Environment]::GetEnvironmentVariable('Path','Machine') + ';' + [Environment]::GetEnvironmentVariable('Path','User')
    Write-Ok "Vulkan SDK installed at $env:VULKAN_SDK"
}

Write-Step "Setting up vcpkg at $VcpkgRoot"
if (-not (Test-Path $VcpkgRoot)) {
    git clone --depth 1 https://github.com/microsoft/vcpkg.git $VcpkgRoot
    if ($LASTEXITCODE -ne 0) { throw "git clone of vcpkg failed." }
}
$vcpkgExe = Join-Path $VcpkgRoot 'vcpkg.exe'
if (-not (Test-Path $vcpkgExe)) {
    & (Join-Path $VcpkgRoot 'bootstrap-vcpkg.bat') -disableMetrics
    if ($LASTEXITCODE -ne 0) { throw "vcpkg bootstrap failed." }
}
Write-Ok "vcpkg ready at $VcpkgRoot"

$template = @'

Environment is ready. Open a new terminal so that it sees the Vulkan SDK and
the tools installed above.

To build a game or a tool built on AlphaEngine (AlphaSamples, AlphaEditor),
run from the root of its repository:

    .\alpha\scripts\build.ps1 -Configuration Debug

To build the engine on its own, run from the engine's root:

    .\scripts\build.ps1 -Configuration Debug

The executables are written to Binaries\Debug\.
'@
Write-Host $template -ForegroundColor Green
