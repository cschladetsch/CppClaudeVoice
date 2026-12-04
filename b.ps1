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
.PARAMETER NoWeb
    Don't rebuild the web page. Normally it's rebuilt (npm ci, npm run build)
    whenever web/ changed since the last build, if Node.js is installed, so the
    page hey-computer serves always matches the app.
.PARAMETER Jobs
    Parallel compile jobs. Default: one per CPU core, capped so each job has
    about 1.5 GB of free memory (clang at -O3 can need that much on the big
    files, and running out shows up as "LLVM ERROR: out of memory").
.EXAMPLE
    ./b.ps1
.EXAMPLE
    ./b.ps1 -Preset clang-cl -Clean
#>
[CmdletBinding(PositionalBinding = $false)]
param(
    [ValidateSet('clang', 'clang-cl', 'vs2022', 'release', 'cuda')]
    [string]$Preset = 'clang',
    [switch]$Clean,
    [switch]$NoTests,
    [switch]$NoWeb,
    [int]$Jobs = 0,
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

function Write-Step([string]$Message) { Write-Host "==> $Message" -ForegroundColor Cyan }
function Test-CommandExists([string]$Name) { [bool](Get-Command $Name -ErrorAction SilentlyContinue) }
function Invoke-Native([string]$Exe, [string[]]$Arguments) {
    & $Exe @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Exe $($Arguments -join ' ') failed with exit code $LASTEXITCODE" }
}

$buildDir = Join-Path (Join-Path $PSScriptRoot 'build') $Preset

function Get-BuildJobs {
    $cores = [Environment]::ProcessorCount
    $freeGb = $null
    try {
        $os = Get-CimInstance Win32_OperatingSystem -ErrorAction Stop
        $freeGb = $os.FreePhysicalMemory / 1MB  # KB -> GB
    } catch {
        if (Test-Path /proc/meminfo) {
            $line = Select-String -Path /proc/meminfo -Pattern '^MemAvailable:\s+(\d+)' | Select-Object -First 1
            if ($line) { $freeGb = [double]$line.Matches[0].Groups[1].Value / 1MB }
        }
    }
    if ($null -eq $freeGb) { return $cores }
    return [Math]::Max(1, [Math]::Min($cores, [int][Math]::Floor($freeGb / 1.5)))
}
if ($Jobs -le 0) { $Jobs = Get-BuildJobs }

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

    Write-Step "Building ($Preset, $Jobs jobs)"
    Invoke-Native 'cmake' @('--build', '--preset', $Preset, '--parallel', "$Jobs")
} finally {
    Pop-Location
}

# The web page (web/dist), when its sources are newer than the last build.
function Get-Newest([string[]]$Paths) {
    $times = foreach ($p in $Paths) {
        if (Test-Path $p -PathType Container) {
            Get-ChildItem $p -Recurse -File -Force | ForEach-Object LastWriteTimeUtc
        } elseif (Test-Path $p) {
            (Get-Item -Force $p).LastWriteTimeUtc
        }
    }
    ($times | Measure-Object -Maximum).Maximum
}
if (-not $NoWeb) {
    $web = Join-Path $PSScriptRoot 'web'
    $built = Join-Path (Join-Path $web 'dist') 'index.html'
    $sources = @('src', 'public', 'index.html', 'package.json', 'package-lock.json', 'vite.config.ts', 'tsconfig.json') |
        ForEach-Object { Join-Path $web $_ }
    if (-not (Test-Path $built) -or (Get-Newest $sources) -gt (Get-Item -Force $built).LastWriteTimeUtc) {
        # npm.cmd itself, never the npm.ps1 shim (it mangles splatted arguments).
        $npm = (Get-Command npm -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1).Source
        if (-not $npm) {
            Write-Warning 'The web page is out of date, and Node.js is needed to rebuild it: winget install OpenJS.NodeJS.LTS'
        } else {
            Push-Location $web
            try {
                $stamp = Join-Path 'node_modules' '.package-lock.json'
                if (-not (Test-Path $stamp) -or (Get-Item -Force 'package-lock.json').LastWriteTimeUtc -gt (Get-Item -Force $stamp).LastWriteTimeUtc) {
                    Write-Step 'Installing the web page''s packages (npm ci)'
                    & $npm ci --no-audit --no-fund
                    if ($LASTEXITCODE -ne 0) { throw "npm ci failed (exit $LASTEXITCODE)" }
                }
                Write-Step 'Building the web page (npm run build)'
                & $npm run build
                if ($LASTEXITCODE -ne 0) { throw "npm run build failed (exit $LASTEXITCODE)" }
            } finally {
                Pop-Location
            }
        }
    }
}

Write-Step "Build complete. Binaries are in $binDir"
