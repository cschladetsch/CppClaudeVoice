<#
.SYNOPSIS
    Bootstraps CppComputerVoice on a new machine: toolchain, Ollama and its
    models, your settings files, the build, the tests, the speech models,
    and optionally starting with Windows.

.DESCRIPTION
    Every step checks first and only does what is missing, so it is safe to
    run again: after a git pull, to add a model, or to turn autostart on.

    Steps, in order (names for -Only and -Skip):
      prereqs    Git, CMake, Ninja, LLVM (clang), Python 3, and on Windows the
                 Visual Studio 2022 C++ Build Tools (winget); apt or brew elsewhere
      store      the shared model folder, ~/.models: this app's speech and
                 picture models, CppLocalLlmCodeAssist's, and Ollama's
                 (OLLAMA_MODELS), so no model is downloaded twice
      ollama     Ollama itself, started if it isn't running
      models     ollama pull of the chat model (and -RefineModel, -Vision)
      config     hey-computer.json and actions.json from the examples, plus
                 any -WakeWord, -Location, -Voice, ... you pass
      build      b.ps1 (CMake configure + build into .\bin)
      test       bt.ps1 -SkipBuild (every GoogleTest suite)
      speech     hey-computer --download-only (whisper + Piper, about 250 MB)
      autostart  only with -Autostart: start hey-computer when you sign in
      shortcut   only with -DesktopShortcut: a desktop shortcut

    Runs on Windows PowerShell 5.1 and pwsh 7 (Windows, Linux, macOS).

.PARAMETER Only
    Run just these steps, e.g. -Only config,build.
.PARAMETER Skip
    Run everything except these steps, e.g. -Skip prereqs,test.
.PARAMETER Preset
    CMake preset for the build (default clang). See b.ps1.
.PARAMETER Clean
    Full rebuild.
.PARAMETER Llm
    deepseek (default, local) or anthropic (needs ANTHROPIC_API_KEY at run time).
.PARAMETER Model
    Ollama chat model to pull and use (default deepseek-r1:8b).
.PARAMETER RefineModel
    A smaller Ollama model for tidying up what it heard, e.g. qwen2.5:3b.
.PARAMETER Vision
    Also pull the vision model for "what's on my screen" (qwen2.5vl:7b, ~6 GB).
.PARAMETER WakeWord
    One or more wake words, e.g. -WakeWord 'computer','ok jarvis'.
.PARAMETER Location
    Weather home, e.g. 'Melbourne' (default: from your IP address).
.PARAMETER Voice
    Piper voice, e.g. en_US-amy-medium.
.PARAMETER Persona
    default or adult.
.PARAMETER ModelHome
    The shared model folder (default ~/.models). Anything else is saved as
    DEEPSEEK_MODEL_HOME.
.PARAMETER OllamaUrl
    Ollama server (default http://127.0.0.1:11434). A remote one skips
    installing Ollama locally.
.PARAMETER GitHubCli
    Also install the GitHub CLI (for "what's failing in CI").
.PARAMETER Autostart
    Start hey-computer when you sign in (Windows Startup folder, a Linux
    autostart entry, or a macOS LaunchAgent).
.PARAMETER RemoveAutostart
    Undo -Autostart, then exit.
.PARAMETER DesktopShortcut
    Put a hey-computer shortcut on the desktop (Windows).
.PARAMETER ForceConfig
    Overwrite hey-computer.json from the example (the old one is kept as
    hey-computer.json.bak). Without it, an existing file is only updated
    with the options you pass.
.PARAMETER Prebuilt
    Download the newest release's hey-computer (and the built web page)
    instead of building it: no compiler, no Visual Studio Build Tools, no
    test run. Windows and Linux x64.
.PARAMETER DryRun
    Say what would be done, change nothing.
.PARAMETER Yes
    Don't ask before installing system packages.

.EXAMPLE
    ./install.ps1
    Everything, with the defaults.
.EXAMPLE
    ./install.ps1 -Location Melbourne -WakeWord computer -RefineModel qwen2.5:3b -Autostart
.EXAMPLE
    ./install.ps1 -Only config -Voice en_US-amy-medium
    Just change a setting.
.EXAMPLE
    ./install.ps1 -Skip prereqs,ollama,models -Clean
    Rebuild and retest on a machine that's already set up.
.EXAMPLE
    ./install.ps1 -Prebuilt -Location Melbourne
    Everything except the toolchain and the build: uses the newest release.
.EXAMPLE
    ./install.ps1 -DryRun
#>
[CmdletBinding()]
param(
    [string[]]$Only,
    [string[]]$Skip = @(),
    [ValidateSet('clang', 'clang-cl', 'vs2022', 'release', 'cuda')]
    [string]$Preset = 'clang',
    [switch]$Clean,
    [ValidateSet('deepseek', 'anthropic')]
    [string]$Llm,
    [string]$Model = 'deepseek-r1:8b',
    [string]$RefineModel,
    [switch]$Vision,
    [string[]]$WakeWord,
    [string]$Location,
    [string]$Voice,
    [ValidateSet('default', 'adult')]
    [string]$Persona,
    [string]$ModelHome = (Join-Path $HOME '.models'),
    [string]$OllamaUrl = 'http://127.0.0.1:11434',
    [switch]$GitHubCli,
    [switch]$Autostart,
    [switch]$RemoveAutostart,
    [switch]$DesktopShortcut,
    [switch]$ForceConfig,
    [switch]$Prebuilt,
    [switch]$DryRun,
    [switch]$Yes
)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'  # Invoke-WebRequest is far faster without the bar

$Root = $PSScriptRoot
$Bound = $PSBoundParameters  # inside functions $PSBoundParameters is the function's own

# "-Only a,b" arrives as one string under pwsh -File; accept both forms.
function Split-List([string[]]$Items) { @($Items | ForEach-Object { $_ -split ',' } | ForEach-Object { $_.Trim() } | Where-Object { $_ }) }
# A function returning nothing gives $null, and @('x') + $null is @('x', $null): keep these real arrays.
$Only = @(Split-List $Only | Where-Object { $_ })
$Skip = @(Split-List $Skip | Where-Object { $_ })
$WakeWord = @(Split-List $WakeWord | Where-Object { $_ })
$StepNames = @('prereqs', 'store', 'ollama', 'models', 'config', 'build', 'test', 'speech', 'autostart', 'shortcut')
foreach ($s in @($Only) + @($Skip)) {
    if ($StepNames -notcontains $s) { throw "Unknown step '$s'. Steps: $($StepNames -join ', ')" }
}
$OnWindows = ($env:OS -eq 'Windows_NT')
$OnMac = (-not $OnWindows) -and ((uname) -eq 'Darwin')
$ExeName = if ($OnWindows) { 'hey-computer.exe' } else { 'hey-computer' }
$Exe = Join-Path (Join-Path $Root 'bin') $ExeName
$VisionModel = 'qwen2.5vl:7b'
$OllamaIsLocal = $OllamaUrl -match '://(127\.0\.0\.1|localhost)(:|/|$)'
$Done = New-Object System.Collections.Generic.List[string]
$Notes = New-Object System.Collections.Generic.List[string]

# --- helpers -----------------------------------------------------------------

function Write-Step([string]$Message) { Write-Host "`n==> $Message" -ForegroundColor Cyan }
function Write-Info([string]$Message) { Write-Host "    $Message" }
function Write-Warn([string]$Message) { Write-Host "    $Message" -ForegroundColor Yellow }
function Test-Command([string]$Name) { [bool](Get-Command $Name -ErrorAction SilentlyContinue) }

# Runs an action, or only describes it with -DryRun.
function Invoke-Action([string]$Description, [scriptblock]$Action) {
    if ($DryRun) { Write-Host "    would: $Description" -ForegroundColor DarkGray; return }
    Write-Info $Description
    & $Action
}

function Invoke-Native([string]$Exe, [string[]]$Arguments) {
    & $Exe @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Exe $($Arguments -join ' ') failed with exit code $LASTEXITCODE" }
}

function Confirm-Install([string]$What) {
    if ($Yes -or $DryRun) { return $true }
    $answer = Read-Host "    Install $What? [Y/n]"
    return ($answer -eq '' -or $answer -match '^[Yy]')
}

function Test-Step([string]$Name) {
    if ($Only.Count) { return $Only -contains $Name }
    if ($Skip -contains $Name) { return $false }
    if ($Name -eq 'autostart') { return [bool]$Autostart }
    if ($Name -eq 'shortcut') { return [bool]$DesktopShortcut }
    return $true
}

# Picks up PATH changes an installer just made, without a new terminal.
function Update-SessionPath {
    if (-not $OnWindows) { return }
    $machine = [Environment]::GetEnvironmentVariable('Path', 'Machine')
    $user = [Environment]::GetEnvironmentVariable('Path', 'User')
    $env:Path = "$machine;$user"
    foreach ($extra in @("$env:ProgramFiles\LLVM\bin", "$env:LOCALAPPDATA\Programs\Ollama")) {
        if ((Test-Path $extra) -and ($env:Path -notlike "*$extra*")) { $env:Path = "$extra;$env:Path" }
    }
}

function Test-OllamaUp {
    try {
        $null = Invoke-RestMethod -Uri "$OllamaUrl/api/tags" -TimeoutSec 3
        return $true
    } catch { return $false }
}

function Test-AppRunning {
    $name = [IO.Path]::GetFileNameWithoutExtension($ExeName)
    return [bool](Get-Process -Name $name -ErrorAction SilentlyContinue)
}

# --- prereqs -----------------------------------------------------------------

function Install-WingetPackage([string]$Id, [string]$Label, [string[]]$Extra = @()) {
    $listed = winget list --id $Id --exact --accept-source-agreements 2>$null | Out-String
    if ($listed -match [regex]::Escape($Id)) { Write-Info "$Label is installed"; return }
    if (-not (Confirm-Install $Label)) { $Notes.Add("Skipped $Label; the build may fail without it."); return }
    Invoke-Action "winget install $Id" {
        $wingetArgs = @('install', '--id', $Id, '--exact', '--silent', '--accept-package-agreements', '--accept-source-agreements') + $Extra
        & winget @wingetArgs
        # 0 = installed; -1978335189 = already installed / no newer version.
        if ($LASTEXITCODE -ne 0 -and $LASTEXITCODE -ne -1978335189) { throw "winget install $Id failed ($LASTEXITCODE)" }
    }
}

function Test-VcTools {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path $vswhere)) { return $false }
    $path = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    return [bool]$path
}

function Install-Prereqs {
    Write-Step 'Toolchain'
    if ($OnWindows) {
        if (-not (Test-Command 'winget')) {
            throw 'winget not found. Install "App Installer" from the Microsoft Store, then run this again.'
        }
        Install-WingetPackage 'Git.Git' 'Git'
        Install-WingetPackage 'Kitware.CMake' 'CMake'
        Install-WingetPackage 'Ninja-build.Ninja' 'Ninja'
        Install-WingetPackage 'LLVM.LLVM' 'LLVM (clang)'
        Install-WingetPackage 'Python.Python.3.12' 'Python 3'
        if ($GitHubCli) { Install-WingetPackage 'GitHub.cli' 'GitHub CLI' }
        if (Test-VcTools) {
            Write-Info 'Visual Studio C++ tools are installed'
        } elseif (Confirm-Install 'Visual Studio 2022 Build Tools (C++ workload, about 3 GB)') {
            Install-WingetPackage 'Microsoft.VisualStudio.2022.BuildTools' 'Visual Studio 2022 Build Tools' @(
                '--override', '--wait --passive --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended')
        }
        Update-SessionPath
        if (-not $DryRun -and -not (Test-Command 'clang++') -and $Preset -eq 'clang') {
            $Notes.Add('clang++ is not on PATH yet. Add C:\Program Files\LLVM\bin to PATH, or open a new terminal.')
        }
    } elseif ($OnMac) {
        if (-not (Test-Command 'brew')) { throw 'Homebrew not found: see https://brew.sh' }
        $want = @('git', 'cmake', 'ninja', 'llvm', 'python@3.12', 'curl')
        if ($GitHubCli) { $want += 'gh' }
        $missing = @($want | Where-Object { -not (brew list --formula $_ 2>$null) })
        if ($missing.Count -eq 0) { Write-Info 'everything is installed' }
        elseif (Confirm-Install ($missing -join ', ')) { Invoke-Action "brew install $($missing -join ' ')" { Invoke-Native 'brew' (@('install') + $missing) } }
        $Notes.Add('On macOS, put Homebrew LLVM first on PATH: export PATH="$(brew --prefix llvm)/bin:$PATH"')
    } elseif (Test-Command 'apt-get') {
        $want = @('git', 'cmake', 'ninja-build', 'clang', 'python3', 'libcurl4-openssl-dev', 'curl', 'zstd')
        if ($GitHubCli) { $want += 'gh' }
        $missing = @($want | Where-Object { -not (dpkg -s $_ 2>$null | Select-String -Quiet 'Status: install ok installed') })
        if ($missing.Count -eq 0) { Write-Info 'everything is installed' }
        elseif (Confirm-Install ($missing -join ', ')) {
            Invoke-Action "sudo apt-get install $($missing -join ' ')" {
                Invoke-Native 'sudo' @('apt-get', 'update')
                Invoke-Native 'sudo' (@('apt-get', 'install', '-y') + $missing)
            }
        }
        $Notes.Add('The clang preset needs clang 19 or newer; check with clang++ --version.')
    } else {
        Write-Warn 'Unknown package manager: install git, cmake, ninja, clang 19+, python3 and libcurl yourself.'
    }
    $Done.Add('toolchain')
}

# --- store -------------------------------------------------------------------

# Saves an environment variable for future sessions too (the user's own
# environment on Windows; a line in ~/.profile elsewhere).
function Set-PersistentEnv([string]$Name, [string]$Value) {
    Set-Item -Path "env:$Name" -Value $Value
    if ($OnWindows) {
        [Environment]::SetEnvironmentVariable($Name, $Value, 'User')
    } else {
        $profileFile = Join-Path $HOME '.profile'
        $line = "export $Name='$Value'"
        $existing = if (Test-Path $profileFile) { @(Get-Content $profileFile) } else { @() }
        if ($existing -notcontains $line) { Add-Content -Path $profileFile -Value $line }
    }
}

# This session's value, else (Windows) the one saved for new sessions.
function Get-SavedEnv([string]$Name) {
    $value = [Environment]::GetEnvironmentVariable($Name)
    if (-not $value -and $OnWindows) { $value = [Environment]::GetEnvironmentVariable($Name, 'User') }
    return $value
}

function Test-SamePath([string]$A, [string]$B) {
    if (-not $A -or -not $B) { return $false }
    $a = [IO.Path]::GetFullPath($A).TrimEnd('\', '/')
    $b = [IO.Path]::GetFullPath($B).TrimEnd('\', '/')
    return [string]::Equals($a, $b, [StringComparison]::OrdinalIgnoreCase)
}

function Install-Store {
    Write-Step "Shared model folder ($ModelHome)"
    $defaultHome = Join-Path $HOME '.models'
    if (Test-Path $ModelHome) { Write-Info 'exists' }
    else { Invoke-Action "create $ModelHome" { New-Item -ItemType Directory -Force -Path $ModelHome | Out-Null } }

    # This app and CppLocalLlmCodeAssist find ~/.models by themselves; any
    # other folder has to be named.
    $current = Get-SavedEnv 'DEEPSEEK_MODEL_HOME'
    if (Test-SamePath $current $ModelHome) {
        Write-Info 'DEEPSEEK_MODEL_HOME already points here'
    } elseif ($current -and -not $Bound.ContainsKey('ModelHome')) {
        Write-Warn "DEEPSEEK_MODEL_HOME is $current; keeping it (pass -ModelHome to change it)"
    } elseif ($current -or -not (Test-SamePath $ModelHome $defaultHome)) {
        Invoke-Action "set DEEPSEEK_MODEL_HOME=$ModelHome" { Set-PersistentEnv 'DEEPSEEK_MODEL_HOME' $ModelHome }
    } else {
        Write-Info 'the apps find ~/.models by themselves'
    }

    # Ollama keeps its own store (~/.ollama/models) unless OLLAMA_MODELS says otherwise.
    $ollamaModels = Get-SavedEnv 'OLLAMA_MODELS'
    $oldOllama = Join-Path (Join-Path $HOME '.ollama') 'models'
    if (Test-SamePath $ollamaModels $ModelHome) {
        Write-Info 'OLLAMA_MODELS already points here'
    } elseif ($ollamaModels) {
        Write-Warn "OLLAMA_MODELS is $ollamaModels; keeping it, so Ollama's models stay there"
    } elseif (Test-Path (Join-Path $oldOllama 'manifests')) {
        # Pointing Ollama elsewhere now would hide the models it already has.
        Write-Warn "Ollama's models are in $oldOllama. To share them: quit Ollama, move its blobs and manifests folders into $ModelHome, then set OLLAMA_MODELS=$ModelHome."
        $Notes.Add("Ollama still keeps its models in $oldOllama (see the model folder step).")
    } else {
        Invoke-Action "set OLLAMA_MODELS=$ModelHome" {
            Set-PersistentEnv 'OLLAMA_MODELS' $ModelHome
            if (Test-OllamaUp) { $Notes.Add('Restart Ollama (quit it from the tray, or stop ollama serve) so it uses the shared model folder.') }
            if (-not $OnWindows -and -not $OnMac) { $Notes.Add("If Ollama runs as a systemd service, add Environment=OLLAMA_MODELS=$ModelHome to it (sudo systemctl edit ollama).") }
        }
    }
    $Done.Add('model folder')
}

# --- ollama ------------------------------------------------------------------

function Install-Ollama {
    Write-Step 'Ollama'
    if (-not $OllamaIsLocal) {
        Write-Info "using the server at $OllamaUrl"
        if (-not $DryRun -and -not (Test-OllamaUp)) { throw "Ollama at $OllamaUrl doesn't answer." }
        $Done.Add('ollama (remote)')
        return
    }
    Update-SessionPath
    if (Test-Command 'ollama') {
        Write-Info 'Ollama is installed'
    } elseif ($OnWindows) {
        Install-WingetPackage 'Ollama.Ollama' 'Ollama'
        Update-SessionPath
    } elseif ($OnMac) {
        if (Confirm-Install 'Ollama') { Invoke-Action 'brew install ollama' { Invoke-Native 'brew' @('install', 'ollama') } }
    } elseif (Confirm-Install 'Ollama (ollama.com/install.sh)') {
        Invoke-Action 'curl -fsSL https://ollama.com/install.sh | sh' { & sh -c 'curl -fsSL https://ollama.com/install.sh | sh'; if ($LASTEXITCODE) { throw 'Ollama install failed' } }
    }

    if (Test-OllamaUp) {
        Write-Info 'Ollama is running'
    } else {
        Invoke-Action 'start ollama serve in the background' {
            if (-not (Test-Command 'ollama')) { throw 'ollama is not on PATH yet; open a new terminal and run this again.' }
            if ($OnWindows) { Start-Process ollama -ArgumentList 'serve' -WindowStyle Hidden }
            else { Start-Process ollama -ArgumentList 'serve' -RedirectStandardOutput ([IO.Path]::GetTempFileName()) }
            $deadline = (Get-Date).AddSeconds(30)
            while (-not (Test-OllamaUp)) {
                if ((Get-Date) -gt $deadline) { throw "Ollama didn't start within 30 seconds." }
                Start-Sleep -Milliseconds 500
            }
        }
    }
    $Done.Add('ollama')
}

function Install-Models {
    Write-Step 'Ollama models'
    if ($Llm -eq 'anthropic') { Write-Info "the chat model isn't needed with -Llm anthropic, but the tidy-up and translation use it" }
    $models = @($Model)
    if ($RefineModel) { $models += $RefineModel }
    if ($Vision) { $models += $VisionModel }
    $have = @()
    if (-not $DryRun) {
        if ($Llm -eq 'anthropic' -and -not (Test-OllamaUp)) {
            Write-Info "Ollama isn't running; skipped (set \"refine\": false, or run Ollama for the tidy-up and translation)"
            return
        }
        if (-not (Test-OllamaUp)) { throw "Ollama at $OllamaUrl isn't running; run the ollama step first." }
        $have = @((Invoke-RestMethod -Uri "$OllamaUrl/api/tags").models | ForEach-Object { $_.name })
    }
    foreach ($m in ($models | Select-Object -Unique)) {
        $tag = if ($m -match ':') { $m } else { "$m`:latest" }
        if ($have -contains $tag) { Write-Info "$m is pulled"; continue }
        Invoke-Action "pull $m (this can take a while)" {
            if ($OllamaIsLocal -and (Test-Command 'ollama')) { Invoke-Native 'ollama' @('pull', $m) }
            else {
                # A remote server (or no CLI on PATH yet): ask the server to pull.
                $null = Invoke-RestMethod -Method Post -Uri "$OllamaUrl/api/pull" -ContentType 'application/json' `
                    -Body (@{ model = $m; stream = $false } | ConvertTo-Json) -TimeoutSec 7200
            }
        }
    }
    if (-not $Vision) { $Notes.Add("For ""what's on my screen"", run: ollama pull $VisionModel (or ./install.ps1 -Only models -Vision)") }
    $Done.Add("models ($($models -join ', '))")
}

# --- config ------------------------------------------------------------------

function Set-JsonValue($Object, [string]$Name, $Value) {
    if ($Object.PSObject.Properties[$Name]) { $Object.$Name = $Value }
    else { $Object | Add-Member -NotePropertyName $Name -NotePropertyValue $Value }
}

function Install-Config {
    Write-Step 'Settings'
    $configFile = Join-Path $Root 'hey-computer.json'
    $example = Join-Path $Root 'hey-computer.example.json'
    if ((Test-Path $configFile) -and -not $ForceConfig) {
        Write-Info 'hey-computer.json exists; keeping it'
    } else {
        Invoke-Action 'hey-computer.json from hey-computer.example.json' {
            if (Test-Path $configFile) { Copy-Item $configFile "$configFile.bak" -Force; Write-Info 'old file kept as hey-computer.json.bak' }
            Copy-Item $example $configFile
        }
    }
    $actions = Join-Path $Root 'actions.json'
    if (Test-Path $actions) { Write-Info 'actions.json exists; keeping it' }
    else { Invoke-Action 'actions.json from actions.example.json' { Copy-Item (Join-Path $Root 'actions.example.json') $actions } }

    $changes = [ordered]@{}
    if ($WakeWord.Count) { $changes['wake-word'] = @($WakeWord) }
    if ($Bound.ContainsKey('Location')) { $changes['location'] = $Location }
    if ($Voice) { $changes['voice'] = $Voice }
    if ($Persona) { $changes['persona'] = $Persona }
    if ($Llm) { $changes['llm'] = $Llm }
    if ($Bound.ContainsKey('Model')) { $changes['ollama-model'] = $Model }
    if ($RefineModel) { $changes['refine-model'] = $RefineModel }
    if ($Bound.ContainsKey('OllamaUrl')) { $changes['ollama-url'] = $OllamaUrl }
    if ($changes.Count -gt 0) {
        $summary = ($changes.GetEnumerator() | ForEach-Object { "$($_.Key) = $($_.Value -join ', ')" }) -join '; '
        Invoke-Action "set $summary" {
            $json = Get-Content $configFile -Raw | ConvertFrom-Json
            foreach ($c in $changes.GetEnumerator()) { Set-JsonValue $json $c.Key $c.Value }
            # UTF-8 without a BOM, which Windows PowerShell's Set-Content can't do.
            $text = $json | ConvertTo-Json -Depth 20
            # Windows PowerShell escapes ' < > & as \u0027 ...; valid JSON, but hard to read and edit.
            $text = $text -replace '\\u0027', "'" -replace '\\u003c', '<' -replace '\\u003e', '>' -replace '\\u0026', '&'
            [IO.File]::WriteAllText($configFile, $text, (New-Object Text.UTF8Encoding $false))
        }
    }
    if ($Llm -eq 'anthropic' -and -not $DryRun -and (Test-Path $configFile)) {
        $cfg = Get-Content $configFile -Raw | ConvertFrom-Json
        if (-not $cfg.model) { Write-Warn 'with "llm": "anthropic", also set "model" in hey-computer.json to the Anthropic model ID to use' }
    }
    $Done.Add('settings')
}

# --- build, test, speech -----------------------------------------------------

function Invoke-Build {
    Write-Step "Build ($Preset)"
    if (Test-AppRunning) { throw "$ExeName is running, which locks the old build. Close it, then run this again." }
    Update-SessionPath
    Invoke-Action "b.ps1 -Preset $Preset$(if ($Clean) { ' -Clean' })" {
        & (Join-Path $Root 'b.ps1') -Preset $Preset -Clean:$Clean
    }
    $Done.Add('build')
}

function Install-Prebuilt {
    Write-Step 'Prebuilt release'
    if (Test-AppRunning) { throw "$ExeName is running, which locks the old build. Close it, then run this again." }
    $platform = if ($OnWindows) { 'windows-x64' }
                elseif (-not $OnMac -and [Runtime.InteropServices.RuntimeInformation]::OSArchitecture -eq 'X64') { 'linux-x64' }
                else { throw 'There is no prebuilt release for this platform; leave out -Prebuilt to build it.' }
    Invoke-Action "download the newest release ($platform) into bin/ and web/dist/" {
        $headers = @{ 'User-Agent' = 'hey-computer-install'; 'Accept' = 'application/vnd.github+json' }
        $release = Invoke-RestMethod 'https://api.github.com/repos/cschladetsch/CppComputerVoice/releases/latest' -Headers $headers
        $asset = $release.assets | Where-Object { $_.name -like "*-$platform.zip" } | Select-Object -First 1
        if (-not $asset) { throw "release $($release.tag_name) has no $platform package" }
        $zip = Join-Path ([IO.Path]::GetTempPath()) $asset.name
        $unpacked = Join-Path ([IO.Path]::GetTempPath()) ([IO.Path]::GetFileNameWithoutExtension($asset.name))
        Invoke-WebRequest $asset.browser_download_url -OutFile $zip -Headers $headers
        if (Test-Path $unpacked) { Remove-Item -Recurse -Force $unpacked }
        Expand-Archive $zip -DestinationPath $unpacked -Force
        # Only the built parts: the scripts, docs and examples come from this checkout.
        Copy-Item -Recurse -Force (Join-Path $unpacked 'bin') $Root
        New-Item -ItemType Directory -Force (Join-Path $Root 'web') | Out-Null
        Copy-Item -Recurse -Force (Join-Path $unpacked 'web/dist') (Join-Path $Root 'web')
        if (-not $OnWindows) { & chmod +x (Join-Path $Root 'bin/hey-computer') }
        Remove-Item -Force $zip
        Remove-Item -Recurse -Force $unpacked
        Write-Info "installed $($release.tag_name)"
    }
    $Done.Add('prebuilt release')
}

function Invoke-Tests {
    Write-Step 'Tests'
    Invoke-Action "bt.ps1 -SkipBuild -Preset $Preset" {
        & (Join-Path $Root 'bt.ps1') -Preset $Preset -SkipBuild
        if ($LASTEXITCODE) { throw "tests failed ($LASTEXITCODE)" }
    }
    $Done.Add('tests')
}

function Install-Speech {
    Write-Step 'Speech models (whisper, Piper)'
    Invoke-Action "$ExeName --download-only" {
        if (-not (Test-Path $Exe)) { throw "$Exe not found; run the build step first." }
        Invoke-Native $Exe @('--download-only')
    }
    $Done.Add('speech models')
}

# --- autostart and shortcuts -------------------------------------------------

function New-WindowsShortcut([string]$Path, [string]$Description, [int]$WindowStyle) {
    $shell = New-Object -ComObject WScript.Shell
    $link = $shell.CreateShortcut($Path)
    $link.TargetPath = $Exe
    $link.WorkingDirectory = $Root
    $link.Description = $Description
    $link.WindowStyle = $WindowStyle  # 1 normal, 7 minimised
    $link.Save()
}

function Get-AutostartPath {
    if ($OnWindows) { return Join-Path ([Environment]::GetFolderPath('Startup')) 'Hey Computer.lnk' }
    if ($OnMac) { return Join-Path $HOME 'Library/LaunchAgents/com.cppcomputervoice.hey-computer.plist' }
    return Join-Path $HOME '.config/autostart/hey-computer.desktop'
}

function Install-Autostart {
    Write-Step 'Start when you sign in'
    $path = Get-AutostartPath
    Invoke-Action "create $path" {
        if ($OnWindows) {
            New-WindowsShortcut $path 'Hey Computer voice assistant' 7
        } elseif ($OnMac) {
            $log = Join-Path $HOME 'Library/Logs/hey-computer.log'
            @"
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>Label</key><string>com.cppcomputervoice.hey-computer</string>
  <key>ProgramArguments</key><array><string>$Exe</string></array>
  <key>WorkingDirectory</key><string>$Root</string>
  <key>RunAtLoad</key><true/>
  <key>StandardOutPath</key><string>$log</string>
  <key>StandardErrorPath</key><string>$log</string>
</dict></plist>
"@ | Set-Content -Path $path -Encoding UTF8
        } else {
            New-Item -ItemType Directory -Force -Path (Split-Path $path) | Out-Null
            @"
[Desktop Entry]
Type=Application
Name=Hey Computer
Comment=CppComputerVoice voice assistant
Exec=$Exe
Path=$Root
Terminal=false
X-GNOME-Autostart-enabled=true
"@ | Set-Content -Path $path -Encoding UTF8
        }
    }
    $Done.Add('autostart')
}

function Remove-Autostart {
    $path = Get-AutostartPath
    if (Test-Path $path) { Invoke-Action "remove $path" { Remove-Item $path -Force } }
    else { Write-Info 'autostart is not set up' }
}

function Install-Shortcut {
    Write-Step 'Desktop shortcut'
    if (-not $OnWindows) { Write-Info 'only on Windows'; return }
    $path = Join-Path ([Environment]::GetFolderPath('Desktop')) 'Hey Computer.lnk'
    Invoke-Action "create $path" { New-WindowsShortcut $path 'Hey Computer voice assistant' 1 }
    $Done.Add('desktop shortcut')
}

# --- main --------------------------------------------------------------------

if ($RemoveAutostart) { Remove-Autostart; exit 0 }

Write-Host "CppComputerVoice install in $Root$(if ($DryRun) { ' (dry run: nothing will change)' })" -ForegroundColor Green
$started = Get-Date
try {
    if ($Prebuilt) {
        if ((Test-Step 'prereqs') -and -not $Only) { Write-Step 'Toolchain'; Write-Info 'not needed with -Prebuilt' }
    } elseif (Test-Step 'prereqs') { Install-Prereqs }
    if (Test-Step 'store') { Install-Store }
    if ((Test-Step 'ollama') -and $Llm -ne 'anthropic') { Install-Ollama }
    elseif (Test-Step 'ollama') { Write-Step 'Ollama'; Write-Info 'skipped with -Llm anthropic (the tidy-up model then needs Ollama elsewhere, or "refine": false)' }
    if (Test-Step 'models') { Install-Models }
    if (Test-Step 'config') { Install-Config }
    if ($Prebuilt -and (Test-Step 'build')) { Install-Prebuilt }
    elseif (Test-Step 'build') { Invoke-Build }
    if ((Test-Step 'test') -and -not $Prebuilt) { Invoke-Tests }
    if (Test-Step 'speech') { Install-Speech }
    if (Test-Step 'autostart') { Install-Autostart }
    if (Test-Step 'shortcut') { Install-Shortcut }
} catch {
    Write-Host "`nInstall stopped: $($_.Exception.Message)" -ForegroundColor Red
    if ($Done.Count) { Write-Host "Done before that: $($Done -join ', ')." }
    Write-Host 'Fix that and run ./install.ps1 again; finished steps are skipped quickly.'
    exit 1
}

$minutes = [math]::Round(((Get-Date) - $started).TotalMinutes, 1)
if ($DryRun) { Write-Host "`nWould do: $($Done -join ', ')." -ForegroundColor Green }
else { Write-Host "`nDone in $minutes min: $($Done -join ', ')." -ForegroundColor Green }
foreach ($n in $Notes) { Write-Warn $n }
Write-Host @"

Next:
  ./r.ps1 -SkipBuild            start it, then say "Computer, what can you do?"
  ./r.ps1 -SkipBuild --text     type instead of talking
  docs/accounts.md              connect Home Assistant, your calendar, Gmail and Spotify
"@
