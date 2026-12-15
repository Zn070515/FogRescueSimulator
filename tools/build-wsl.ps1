#requires -Version 7.0
<#
.SYNOPSIS
Configure, build and test FogRescueSimulator inside WSL (Linux GCC + Ninja).

.DESCRIPTION
Translates the repository path to its WSL path and runs the Linux CMake preset
inside the given WSL distribution.

.PARAMETER Preset
Linux CMake preset to use (see CMakePresets.json).

.PARAMETER Distro
WSL distribution name (see `wsl -l -v`).

.PARAMETER Clean
Remove the preset's build directory before configuring.
#>
[CmdletBinding()]
param(
    [ValidateSet("linux-gcc-debug", "linux-gcc-release", "linux-gcc-sanitize", "linux-gcc-tsan", "linux-gcc-ubsan-release", "linux-gcc-coverage", "linux-loongarch64-cross")]
    [string]$Preset = "linux-gcc-debug",
    [string]$Distro = "Ubuntu-24.04",
    [switch]$Clean
)

$ErrorActionPreference = "Stop"
$repoRoot = Split-Path -Parent $PSScriptRoot

$repoRootWindows = $repoRoot -replace '\\', '/'
$linuxRootRaw = & wsl.exe -d $Distro -- wslpath -a -u $repoRootWindows 2>&1
$linuxRoot = ($linuxRootRaw | Select-Object -First 1)
$linuxRoot = if ($null -ne $linuxRoot) { $linuxRoot.ToString().Trim() } else { "" }
if (-not $linuxRoot.StartsWith("/")) {
    throw "Failed to resolve WSL path for '$repoRoot' in distro '$Distro' (is the distro installed?)."
}

$steps = @()
if ($Clean) {
    $steps += "rm -rf build/$Preset"
}
$testCommand = if ($Preset -eq "linux-gcc-tsan") {
    "setarch -R ctest --preset $Preset"
} elseif ($Preset -eq "linux-loongarch64-cross") {
    # Cross tests run under QEMU LoongArch64 and cannot load host x86_64 model
    # runtime libraries from the local environment; keep those tests skipped.
    "env -u FOGRE_ORT_LIBRARY -u FOGRE_LITERT_LIBRARY -u FOGRE_TFLITE_MODEL " +
        "-u FOGRE_TFLITE_CUSTOM_OP_MODEL ctest --preset $Preset"
} else {
    "ctest --preset $Preset"
}
$steps += @(
    "cmake --preset $Preset",
    "cmake --build --preset $Preset",
    $testCommand
)

$remote = "cd '$linuxRoot' && " + ($steps -join " && ")
Write-Host "==> WSL ($Distro): $remote" -ForegroundColor Cyan
& wsl.exe -d $Distro -- bash -lc $remote
exit $LASTEXITCODE
