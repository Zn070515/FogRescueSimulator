#requires -Version 7.0
<#
.SYNOPSIS
Probe the local development toolchain available for FogRescueSimulator.

.DESCRIPTION
Prints detected versions of compilers, build tools, runtimes and helper
utilities. Missing tools are reported as MISSING rather than treated as fatal.
Use -OutputPath to save the report (UTF-8).

.EXAMPLE
pwsh -NoProfile -File tools/probe_toolchain.ps1
pwsh -NoProfile -File tools/probe_toolchain.ps1 -OutputPath docs/reports/toolchain-probe.txt
#>
[CmdletBinding()]
param(
    [string]$OutputPath
)

$lines = [System.Collections.Generic.List[string]]::new()

function Add-Line {
    param([string]$Text = "")
    $lines.Add($Text)
}

function Get-ToolSummary {
    param([string]$Exe, [string[]]$Arguments)
    $cmd = Get-Command $Exe -ErrorAction SilentlyContinue
    if (-not $cmd) {
        return "MISSING"
    }
    try {
        $out = & $Exe @Arguments 2>&1 | Select-Object -First 1
        if ($null -eq $out) {
            return "installed ($($cmd.Source))"
        }
        return ($out.ToString().Trim())
    }
    catch {
        return "ERROR: $($_.Exception.Message)"
    }
}

function Add-Tool {
    param([string]$Name, [string]$Exe, [string[]]$Arguments = @())
    $summary = Get-ToolSummary -Exe $Exe -Arguments $Arguments
    Add-Line ("{0,-22} {1}" -f $Name, $summary)
}

function Add-Section {
    param([string]$Title)
    Add-Line ""
    Add-Line "== $Title =="
}

$os = Get-CimInstance Win32_OperatingSystem
$cpu = Get-CimInstance Win32_Processor | Select-Object -First 1
$memGb = [math]::Round((Get-CimInstance Win32_ComputerSystem).TotalPhysicalMemory / 1GB, 1)

Add-Line "FogRescueSimulator toolchain probe"
Add-Line ("Date: {0}" -f (Get-Date -Format "yyyy-MM-dd HH:mm:ss"))
Add-Line ("OS: {0} {1}" -f $os.Caption, $os.Version)
Add-Line ("CPU: {0} ({1} logical)" -f $cpu.Name, $cpu.NumberOfLogicalProcessors)
Add-Line ("RAM: {0} GB" -f $memGb)

Add-Section "C/C++ build chain"
Add-Tool "cmake" "cmake" @("--version")
Add-Tool "ninja" "ninja" @("--version")
Add-Tool "clang-format" "clang-format" @("--version")
Add-Tool "clang++" "clang++" @("--version")
Add-Tool "g++" "g++" @("--version")
Add-Tool "nvcc" "nvcc" @("--version")
$vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
if (Test-Path $vswhere) {
    $vs = & $vswhere -latest -products * -property installationVersion | Select-Object -First 1
    Add-Line ("{0,-22} {1} (vswhere)" -f "Visual Studio", $vs)
    $sdkRoot = Join-Path ${env:ProgramFiles(x86)} "Windows Kits\10\Include"
    if (Test-Path $sdkRoot) {
        $sdk = Get-ChildItem $sdkRoot -Directory | Sort-Object Name -Descending |
            Select-Object -First 1 -ExpandProperty Name
        Add-Line ("{0,-22} {1}" -f "Windows SDK", $sdk)
    }
}
else {
    Add-Line ("{0,-22} MISSING" -f "vswhere.exe")
}
Add-Tool "vcpkg" "vcpkg" @("version")
Add-Tool "conan" "conan" @("--version")

Add-Section "Python"
Add-Tool "python" "python" @("--version")
Add-Tool "py launcher" "py" @("--list")
Add-Tool "uv" "uv" @("--version")
Add-Tool "pip" "pip" @("--version")
Add-Tool "git" "git" @("--version")

Add-Section "Other runtimes / engines"
Add-Tool "node" "node" @("--version")
Add-Tool "npm" "npm" @("--version")
Add-Tool "pnpm" "pnpm" @("--version")
Add-Tool "bun" "bun" @("--version")
Add-Tool "dotnet" "dotnet" @("--version")
Add-Tool "rustc" "rustc" @("--version")
Add-Tool "cargo" "cargo" @("--version")
Add-Tool "go" "go" @("version")
Add-Tool "java" "java" @("-version")
Add-Tool "godot" "godot" @("--version")

Add-Section "Media / misc"
Add-Tool "ffmpeg" "ffmpeg" @("-version")
Add-Tool "ffprobe" "ffprobe" @("-version")
Add-Tool "gh" "gh" @("--version")

$text = ($lines -join [Environment]::NewLine) + [Environment]::NewLine
Write-Output $text
if ($OutputPath) {
    $target = [System.IO.Path]::GetFullPath($OutputPath)
    $dir = Split-Path -Parent $target
    if ($dir -and -not (Test-Path $dir)) {
        New-Item -ItemType Directory -Force -Path $dir | Out-Null
    }
    Set-Content -Path $target -Value $text -Encoding utf8
}
