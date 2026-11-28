<#
.SYNOPSIS
    Configures and builds CppComputerVoice (app + tests) with CMake presets.
    Executables are written to .\bin; intermediate files to .\build\<preset>.
.PARAMETER Preset
    CMake preset: clang (default; clang/clang++ + Ninja), clang-cl, vs2022,
    release (CMake's default compiler) or cuda.
.PARAMETER Clean
    Delete the preset's build directory and .\bin first.
.PARAMETER NoTests
    Configure with HC_BUILD_TESTS=OFF.
.EXAMPLE
    ./b.ps1
.EXAMPLE
    ./b.ps1 -Preset clang-cl -Clean
#>
[CmdletBinding()]
param(
    [ValidateSet('clang', 'clang-cl', 'vs2022', 'release', 'cuda')]
    [string]$Preset = 'clang',
    [switch]$Clean,
    [switch]$NoTests
)
$ErrorActionPreference = 'Stop'

function Write-Step([string]$Message) { Write-Host "==> $Message" -ForegroundColor Cyan }
function Test-CommandExists([string]$Name) { [bool](Get-Command $Name -ErrorAction SilentlyContinue) }
function Invoke-Native([string]$Exe, [string[]]$Arguments) {
    & $Exe @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Exe $($Arguments -join ' ') failed with exit code $LASTEXITCODE" }
}

$buildDir = Join-Path (Join-Path $PSScriptRoot 'build') $Preset

if (-not (Test-CommandExists 'cmake')) {
    throw "cmake not found on PATH. Install it (e.g. 'winget install Kitware.CMake')."
}
if ($Preset -ne 'vs2022' -and -not (Test-CommandExists 'ninja')) {
    throw "ninja not found on PATH. Install it (e.g. 'winget install Ninja-build.Ninja') or use -Preset vs2022."
}
switch ($Preset) {
    'clang'    { if (-not (Test-CommandExists 'clang++')) { throw "clang++ not found on PATH. Install LLVM (e.g. 'winget install LLVM.LLVM')." } }
    'clang-cl' { if (-not (Test-CommandExists 'clang-cl')) { throw "clang-cl not found on PATH. Install LLVM (e.g. 'winget install LLVM.LLVM')." } }
}

$binDir = Join-Path $PSScriptRoot 'bin'
if ($Clean) {
    foreach ($dir in @($buildDir, $binDir)) {
        if (Test-Path $dir) {
            Write-Step "Removing $dir"
            Remove-Item -Recurse -Force $dir
        }
    }
}

Push-Location $PSScriptRoot
try {
    $configure = @('--preset', $Preset)
    if ($NoTests) { $configure += '-DHC_BUILD_TESTS=OFF' } else { $configure += '-DHC_BUILD_TESTS=ON' }
    Write-Step "Configuring ($Preset)"
    Invoke-Native 'cmake' $configure

    Write-Step "Building ($Preset)"
    Invoke-Native 'cmake' @('--build', '--preset', $Preset, '--parallel')
} finally {
    Pop-Location
}

Write-Step "Build complete. Binaries are in $binDir"
