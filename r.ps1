<#
.SYNOPSIS
    Builds CppComputerVoice (via b.ps1) and runs hey-computer.
.DESCRIPTION
    Any arguments this script does not recognise are passed straight to
    hey-computer, e.g. ./r.ps1 --text, ./r.ps1 --llm anthropic --model ID, ./r.ps1 -v --stt-model small.en
    (-v is forwarded as --verbose). This is the script for app options:
    b.ps1 and bt.ps1 only build and test.
.PARAMETER Preset
    CMake preset passed to b.ps1 (default clang).
.PARAMETER Clean
    Full rebuild first.
.PARAMETER SkipBuild
    Run the existing build.
.EXAMPLE
    ./r.ps1
.EXAMPLE
    ./r.ps1 -SkipBuild --text
.EXAMPLE
    ./r.ps1 --save-utterances D:\wavs -v
    Keep every utterance it hears as a WAV, for the audio regression tests.
.EXAMPLE
    ./r.ps1 --remote
    Also serve the web page to your phone (QR code under Health).
#>
[CmdletBinding(PositionalBinding = $false)]
param(
    [ValidateSet('clang', 'clang-cl', 'vs2022', 'release', 'cuda')]
    [string]$Preset = 'clang',
    [switch]$Clean,
    [switch]$SkipBuild,
    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]]$AppArgs
)
$ErrorActionPreference = 'Stop'

$AppArgs = @($AppArgs | Where-Object { $_ })
# PowerShell claims -v/-Verbose as a common parameter; hand it to the app.
if ($PSBoundParameters.ContainsKey('Verbose')) { $AppArgs = @('--verbose') + $AppArgs }

if (-not $SkipBuild) {
    & (Join-Path $PSScriptRoot 'b.ps1') -Preset $Preset -Clean:$Clean
}

$exeName = if ($IsWindows -or $env:OS -eq 'Windows_NT') { 'hey-computer.exe' } else { 'hey-computer' }
$exe = Join-Path (Join-Path $PSScriptRoot 'bin') $exeName
if (-not (Test-Path $exe)) { throw "$exe not found. Run without -SkipBuild." }

# DeepSeek (local Ollama) is the default; only --llm anthropic needs an API key.
$usesAnthropic = ($AppArgs -join ' ') -match '--llm[= ]anthropic'
if ($usesAnthropic -and -not $env:ANTHROPIC_API_KEY) {
    Write-Host 'ANTHROPIC_API_KEY is not set. In PowerShell: $env:ANTHROPIC_API_KEY = "sk-ant-..."' -ForegroundColor Yellow
    exit 1
}

Write-Host "==> $exe $($AppArgs -join ' ')" -ForegroundColor Cyan
& $exe @AppArgs
exit $LASTEXITCODE
