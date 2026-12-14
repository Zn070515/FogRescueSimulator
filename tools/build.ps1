#requires -Version 7.0
<#
.SYNOPSIS
Configure, build and test FogRescueSimulator with MSVC + Ninja.

.DESCRIPTION
Locates Visual Studio Build Tools via vswhere, imports the x64 developer
environment (vcvars64.bat) and runs the CMake preset end to end.

.PARAMETER Preset
CMake preset to use (see CMakePresets.json).

.PARAMETER Clean
Remove the preset's build directory before configuring.
#>
[CmdletBinding()]
param(
    [ValidateSet("windows-msvc-debug", "windows-msvc-release")]
    [string]$Preset = "windows-msvc-debug",
    [switch]$Clean
)

$ErrorActionPreference = "Stop"

$repoRoot = Split-Path -Parent $PSScriptRoot
$vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) {
    throw "vswhere.exe not found. Install Visual Studio or Build Tools with the C++ workload."
}

$vsPath = & $vswhere -latest -products * `
    -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
    -property installationPath | Select-Object -First 1
if (-not $vsPath) {
    throw "No Visual Studio installation with the MSVC x64 toolset was found."
}

$vcvars = Join-Path $vsPath "VC\Auxiliary\Build\vcvars64.bat"
if (-not (Test-Path $vcvars)) {
    throw "vcvars64.bat not found at $vcvars"
}

# vcvars64.bat may look up vswhere.exe on PATH in some setups.
$installerDir = Split-Path -Parent $vswhere
$env:Path = "$installerDir;$env:Path"

$buildDir = Join-Path $repoRoot "build\$Preset"
if ($Clean -and (Test-Path $buildDir)) {
    Remove-Item -Recurse -Force $buildDir
}

Push-Location $repoRoot
try {
    $steps = @(
        "cmake --preset $Preset",
        "cmake --build --preset $Preset",
        "ctest --preset $Preset"
    )
    foreach ($step in $steps) {
        Write-Host "==> $step" -ForegroundColor Cyan
        & cmd.exe /d /c "call `"$vcvars`" >nul && $step"
        if ($LASTEXITCODE -ne 0) {
            exit $LASTEXITCODE
        }
    }
}
finally {
    Pop-Location
}
