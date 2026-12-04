<#
.SYNOPSIS
    Builds CppComputerVoice (via b.ps1) and runs every GoogleTest suite.
.PARAMETER Preset
    CMake preset passed to b.ps1 (default clang).
.PARAMETER Clean
    Full rebuild first.
.PARAMETER SkipBuild
    Run the tests from the existing build.
.PARAMETER Filter
    Run hc_tests directly with this --gtest_filter (e.g. 'WakeWord*:Segmenter.*')
    instead of the whole suite through CTest.
.EXAMPLE
    ./bt.ps1
.EXAMPLE
    ./bt.ps1 -SkipBuild -Filter 'Anthropic*'
#>
[CmdletBinding(PositionalBinding = $false)]
param(
    [ValidateSet('clang', 'clang-cl', 'vs2022', 'release', 'cuda')]
    [string]$Preset = 'clang',
    [switch]$Clean,
    [switch]$SkipBuild,
    [string]$Filter,
    # Anything else (such as app options) lands here, to say where it belongs.
    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]]$Rest
)
$ErrorActionPreference = 'Stop'
if ($Rest) {
    throw ("$(Split-Path $PSCommandPath -Leaf) only builds" + $(if ($PSCommandPath -like '*bt.ps1') { ' and tests' } else { '' }) +
        "; it doesn't take '$($Rest -join ' ')'. To run the app with options, use ./r.ps1 (builds, then runs)" +
        " or bin/hey-computer directly, e.g. ./r.ps1 $($Rest -join ' ')")
}

if (-not $SkipBuild) {
    & (Join-Path $PSScriptRoot 'b.ps1') -Preset $Preset -Clean:$Clean
}

$buildDir = Join-Path (Join-Path $PSScriptRoot 'build') $Preset
if (-not (Test-Path $buildDir)) { throw "No build at $buildDir. Run without -SkipBuild first." }

# vs2022 is a multi-config generator; everything else is single-config Ninja.
$configArgs = if ($Preset -eq 'vs2022') { @('-C', 'Release') } else { @() }

if ($Filter) {
    $exeName = if ($IsWindows -or $env:OS -eq 'Windows_NT') { 'hc_tests.exe' } else { 'hc_tests' }
    $exe = Join-Path (Join-Path $PSScriptRoot 'bin') $exeName
    if (-not (Test-Path $exe)) { throw "$exe not found (was it built with -NoTests?)" }
    Write-Host "==> $exe --gtest_filter=$Filter" -ForegroundColor Cyan
    & $exe "--gtest_filter=$Filter" '--gtest_color=yes'
} else {
    Write-Host "==> Running all GoogleTest suites ($Preset)" -ForegroundColor Cyan
    & ctest --test-dir $buildDir --output-on-failure --parallel 4 @configArgs
}

if ($LASTEXITCODE -ne 0) {
    Write-Host "Tests FAILED" -ForegroundColor Red
    exit $LASTEXITCODE
}
Write-Host "All tests passed" -ForegroundColor Green
