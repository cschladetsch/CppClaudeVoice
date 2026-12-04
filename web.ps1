<#
.SYNOPSIS
    Builds the web page (web/) and the assistant, starts hey-computer --serve
    and opens the page in your browser.
.DESCRIPTION
    The page talks to the assistant over a small HTTP API on 127.0.0.1 (see
    docs/web.md). By default only the page asks questions (--web-only), so
    it doesn't fight a copy of hey-computer that is already listening to the
    microphone. -Voice runs the full voice assistant as well, and the page
    then shows what you say to it live.

    Needs Node.js 18 or later for the page: winget install OpenJS.NodeJS.LTS

    Any arguments this script does not recognise are passed to hey-computer,
    e.g. ./web.ps1 --llm anthropic, ./web.ps1 --ollama-model qwen2.5:7b.
    ./web.ps1 --remote lets your phone use the page over Wi-Fi: the page's
    Phone button shows a QR code with a secret link (see docs/web.md).
.PARAMETER Port
    Port for the page and its API (default 8766).
.PARAMETER Voice
    Also listen on the microphone (hey-computer --serve instead of --web-only).
.PARAMETER Dev
    Work on the page: hot-reloading Vite dev server on http://127.0.0.1:5173,
    with the assistant running in the background behind it.
.PARAMETER SkipBuild
    Don't build the page or the assistant; use what's there.
.PARAMETER NoBrowser
    Don't open the browser.
.PARAMETER Preset
    CMake preset passed to b.ps1 (default clang).
.PARAMETER Clean
    Full rebuild of the assistant and a fresh npm install.
.EXAMPLE
    ./web.ps1
.EXAMPLE
    ./web.ps1 -Voice
.EXAMPLE
    ./web.ps1 -Dev
.EXAMPLE
    ./web.ps1 -Port 9000 --llm anthropic
#>
[CmdletBinding(PositionalBinding = $false)]
param(
    [ValidateRange(1, 65535)]
    [int]$Port = 8766,
    [switch]$Voice,
    [switch]$Dev,
    [switch]$SkipBuild,
    [switch]$NoBrowser,
    [ValidateSet('clang', 'clang-cl', 'vs2022', 'release', 'cuda')]
    [string]$Preset = 'clang',
    [switch]$Clean,
    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]]$AppArgs
)
$ErrorActionPreference = 'Stop'

function Write-Step([string]$Message) { Write-Host "==> $Message" -ForegroundColor Cyan }
function Test-CommandExists([string]$Name) { [bool](Get-Command $Name -ErrorAction SilentlyContinue) }

$AppArgs = @($AppArgs | Where-Object { $_ })
if ($PSBoundParameters.ContainsKey('Verbose')) { $AppArgs = @('--verbose') + $AppArgs }

$root = $PSScriptRoot
$web = Join-Path $root 'web'
$dist = Join-Path $web 'dist'
$onWindows = $IsWindows -or $env:OS -eq 'Windows_NT'
$exe = Join-Path (Join-Path $root 'bin') ($(if ($onWindows) { 'hey-computer.exe' } else { 'hey-computer' }))
$url = "http://127.0.0.1:$Port/"

# Newest write time of the files under these paths (missing ones are skipped).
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

function Invoke-Npm([string[]]$Arguments) {
    Push-Location $web
    try {
        & $script:Npm @Arguments
        if ($LASTEXITCODE -ne 0) { throw "npm $($Arguments -join ' ') failed (exit $LASTEXITCODE)" }
    } finally {
        Pop-Location
    }
}

function Test-PortBusy([int]$P) {
    $client = [System.Net.Sockets.TcpClient]::new()
    try {
        return $client.ConnectAsync('127.0.0.1', $P).Wait(300) -and $client.Connected
    } catch {
        return $false
    } finally {
        $client.Dispose()
    }
}

function Open-Browser([string]$Address) {
    if ($NoBrowser) { return }
    try {
        # Straight to the OS (ShellExecute on Windows, open/xdg-open elsewhere).
        # Start-Process would first look the URL up as a command, which sets
        # off "not found" handlers in some shells.
        $info = [System.Diagnostics.ProcessStartInfo]::new($Address)
        $info.UseShellExecute = $true
        $null = [System.Diagnostics.Process]::Start($info)
    } catch {
        Write-Host "Open $Address in your browser." -ForegroundColor Yellow
    }
}

# Waits until the API answers (the first start can spend a while loading models).
function Wait-Backend([System.Diagnostics.Process]$Process, [int]$Seconds = 120) {
    $deadline = (Get-Date).AddSeconds($Seconds)
    while ((Get-Date) -lt $deadline) {
        if ($Process.HasExited) { throw "hey-computer exited (code $($Process.ExitCode)) before the page was up. See the output above." }
        try {
            $null = Invoke-RestMethod -Uri "${url}api/status" -TimeoutSec 2
            return
        } catch {
            Start-Sleep -Milliseconds 400
        }
    }
    throw "hey-computer didn't answer on $url within $Seconds seconds."
}

# --- the page ----------------------------------------------------------------

if (-not $SkipBuild -or $Dev) {
    if (-not (Test-CommandExists 'node') -or -not (Test-CommandExists 'npm')) {
        throw 'Node.js is needed to build the page. Install it with: winget install OpenJS.NodeJS.LTS (then open a new terminal).'
    }
    # The npm program itself (npm.cmd on Windows), never the npm.ps1 shim: that
    # re-parses its own command line and mangles splatted arguments ("npm ci"
    # arrives as "pm").
    $script:Npm = (Get-Command npm -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1).Source
    if (-not $script:Npm) { throw 'npm was not found on PATH. Reinstall Node.js: winget install OpenJS.NodeJS.LTS' }
    $nodeMajor = [int]((& node --version) -replace '^v(\d+).*', '$1')
    if ($nodeMajor -lt 18) { throw "Node.js 18 or later is needed (found $(& node --version)). winget upgrade OpenJS.NodeJS.LTS" }

    $modules = Join-Path $web 'node_modules'
    $stamp = Join-Path $modules '.package-lock.json'
    $lock = Join-Path $web 'package-lock.json'
    if ($Clean -and (Test-Path $modules)) { Remove-Item $modules -Recurse -Force }
    if (-not (Test-Path $stamp) -or (Get-Item -Force $lock).LastWriteTimeUtc -gt (Get-Item -Force $stamp).LastWriteTimeUtc) {
        Write-Step 'Installing the page''s packages (npm ci)'
        Invoke-Npm @('ci', '--no-audit', '--no-fund')
    }
}

if (-not $SkipBuild -and -not $Dev) {
    $sources = @('src', 'public', 'index.html', 'package-lock.json', 'vite.config.ts', 'tsconfig.json') |
        ForEach-Object { Join-Path $web $_ }
    $built = Join-Path $dist 'index.html'
    if (-not (Test-Path $built) -or (Get-Newest $sources) -gt (Get-Item -Force $built).LastWriteTimeUtc) {
        Write-Step 'Building the page (npm run build)'
        Invoke-Npm @('run', 'build')
    } else {
        Write-Step 'The page is up to date'
    }
}

# --- the assistant -----------------------------------------------------------

if (-not $SkipBuild) {
    & (Join-Path $root 'b.ps1') -Preset $Preset -Clean:$Clean -NoTests
}
if (-not (Test-Path $exe)) { throw "$exe not found. Run without -SkipBuild." }

$usesAnthropic = ($AppArgs -join ' ') -match '--llm[= ]anthropic'
if ($usesAnthropic -and -not $env:ANTHROPIC_API_KEY) {
    throw 'ANTHROPIC_API_KEY is not set. In PowerShell: $env:ANTHROPIC_API_KEY = "sk-ant-..."'
}
if (Test-PortBusy $Port) {
    throw "Port $Port is already in use (another hey-computer --serve?). Use -Port to pick another."
}

$serveArgs = @($(if ($Voice) { '--serve' } else { '--web-only' }), '--web-port', "$Port") + $AppArgs
Write-Step "$exe $($serveArgs -join ' ')"
# Start-Process joins its arguments with spaces, so quote any that hold one.
$serveArgs = $serveArgs | ForEach-Object { if ($_ -match '\s' -and $_ -notmatch '^".*"$') { '"' + $_ + '"' } else { $_ } }

if ($Dev) {
    # The assistant in the background, Vite in the foreground; Ctrl+C stops both.
    $backend = Start-Process -FilePath $exe -ArgumentList $serveArgs -NoNewWindow -PassThru
    try {
        Wait-Backend $backend
        Write-Step 'Starting the Vite dev server on http://127.0.0.1:5173/ (edits reload the page)'
        $env:HC_WEB_PORT = "$Port"
        Open-Browser 'http://127.0.0.1:5173/'
        Invoke-Npm @('run', 'dev')
    } finally {
        if (-not $backend.HasExited) { Stop-Process -Id $backend.Id -ErrorAction SilentlyContinue }
    }
    exit 0
}

$app = Start-Process -FilePath $exe -ArgumentList $serveArgs -NoNewWindow -PassThru
try {
    Wait-Backend $app
    Write-Host "The page is at $url  (Ctrl+C here to stop)" -ForegroundColor Green
    Open-Browser $url
    $app.WaitForExit()
    exit $app.ExitCode
} finally {
    if (-not $app.HasExited) { Stop-Process -Id $app.Id -ErrorAction SilentlyContinue }
}
