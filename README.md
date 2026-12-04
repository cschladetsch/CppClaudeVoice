# CppComputerVoiceControl

An always-on, Alexa-style voice assistant in C++23. Say **"Computer"** (or
any wake phrase you choose), then ask a question or give a command: *"what's
the weather"*, *"set a timer for ten minutes"*, *"turn on the kitchen
lights"*, *"good morning"*, or anything else.

Over thirty built-in skills do things themselves, instantly and locally:
timers and alarms, weather, news and stocks, your calendar and email, Home
Assistant, Spotify, media, volume, the display, Wi-Fi, windows, dictation,
screenshots, pictures, translation, builds and CI. You can add phrases of your
own that run PowerShell, skill plugins in any language with a C ABI, and
routines that chain them together. Everything else goes to an LLM: by
default DeepSeek on your own Ollama server, free and local, or a hosted model such as
Anthropic's with `--llm anthropic`.

![Demo: wake reply, weather, a timer, time, volume, a plugin and a DeepSeek answer](docs/demo.gif)

*A real session on Windows in `--text` mode (the same pipeline as voice,
minus the microphone): skills answer instantly, the dice come from a C
plugin, and only the last question reaches DeepSeek. Regenerate with
`python3 docs/render_demo.py docs/demo.txt docs/demo.gif`.*

```mermaid
flowchart LR
    Mic["Microphone<br/>(echo cancelled)"] --> VAD["Segmenter<br/>energy VAD"]
    VAD -->|utterance| Wake["whisper tiny.en<br/>'Computer ...'?"]
    Wake --> STT["whisper base.en<br/>the question"]
    STT --> Skills{"routines, skills,<br/>follow-ups, plugins"}
    Skills -->|handled| TTS
    Skills -->|"no match"| Refine["local model<br/>tidies the words"]
    Refine -->|"now a skill matches"| TTS
    Refine -->|"still no match"| LLM{"--llm"}
    LLM -->|"deepseek (default)"| Ollama["Ollama<br/>deepseek-r1:8b"]
    LLM -->|anthropic| API["Anthropic API<br/>(--model)"]
    Ollama --> TTS["Piper TTS<br/>sentence by sentence"]
    API --> TTS
    TTS --> Spk["Speaker"]
```

## Documentation

| Read | For |
|---|---|
| [docs/skills.md](docs/skills.md) | Every skill and what to say to it, follow-ups, routines, focus, translation, pictures, writing your own skill |
| [docs/configuration.md](docs/configuration.md) | `hey-computer.json` and every option, skill settings, `actions.json` |
| [docs/accounts.md](docs/accounts.md) | Connecting Home Assistant, calendars, Gmail, Spotify and GitHub, and how `--login` works |
| [docs/architecture.md](docs/architecture.md) | How it works: echo cancellation, wake spotting, listener states, barge-in, request routing, the tidy-up model, speech, core types, the build, model storage |
| [docs/web.md](docs/web.md) | The web page: `./web.ps1`, the live transcript, the HTTP API and how it's kept to this PC |
| [docs/plugins.md](docs/plugins.md) | The C plugin ABI, with C and Rust examples |
| [Resource use](#resource-use-and-running-all-the-time) | How much CPU and memory it takes, leaving it on, starting it at sign-in |

## Stack

| Stage | Choice | Why |
|---|---|---|
| Audio I/O | [miniaudio](https://miniaud.io) 0.11.26 | Single file, WASAPI/CoreAudio/ALSA/Pulse, resamples to 16 kHz |
| Echo cancellation | Windows Voice Capture DSP | It hears you over its own replies, music and video |
| Voice activity | `Segmenter` (in-tree) | Adaptive-noise-floor energy gate with pre-roll and hangover; cheap enough to run forever |
| Wake word | whisper.cpp `tiny.en` + sound-alike matcher | No training or vendor keys; tolerant of "compuer", "come pewter" |
| Speech to text | [whisper.cpp](https://github.com/ggml-org/whisper.cpp) v1.9.6, `base.en` | Accurate, fully local, CPU or GPU |
| Skills | `ISkill` + self-registering built-ins + C-ABI plugins | Local models have no tool calling; rules are instant, predictable and testable |
| Tidy-up | The local Ollama model, only when no skill matched | Fixes mishearings and loose wording without slowing exact commands |
| LLM (default) | DeepSeek `deepseek-r1:8b` via [Ollama](https://ollama.com), reasoning off | Local and free; same server and model naming as CppLocalLlmCodeAssist |
| LLM (`--llm anthropic`) | Anthropic Messages API, the model you name with `--model`, effort `low` | Raw HTTPS + nlohmann::json (there is no official C++ SDK) |
| Text to speech | [Piper](https://github.com/rhasspy/piper) `en_GB-jenny_dioco-medium`, plus voices for 20 other languages | Natural local neural voices, downloaded automatically |
| Web data | Open-Meteo, Google News, Yahoo Finance | Free, no API key or sign-up |
| Model storage | `~/.models`, through [CppLmmModelStore](https://github.com/cschladetsch/CppLocalLlmCodeAssist/tree/main/external/CppLmmModelStore) | One folder for every model of every AI project, Ollama's included, so nothing downloads twice |
| HTTPS | WinHTTP on Windows, libcurl elsewhere | No OpenSSL build on Windows; uses the OS cert store and proxy |

## Install

One script sets up everything on a new machine: the toolchain, Ollama and
its model, your settings files, the build, the tests and the speech models.
Each step checks first and does only what's missing, so it's safe to run
again after a `git pull`.

```powershell
git clone https://github.com/cschladetsch/CppComputerVoice
cd CppComputerVoice
./install.ps1 -Location Melbourne                  # everything, with defaults
./install.ps1 -RefineModel qwen2.5:3b -Vision -Autostart -DesktopShortcut
./install.ps1 -Prebuilt -Location Melbourne        # no compiler: the newest release's build
./install.ps1 -DryRun                              # show what it would do
```

```mermaid
flowchart LR
    P["prereqs<br/>winget / apt / brew:<br/>Git, CMake, Ninja, LLVM,<br/>Python, VS Build Tools"] --> St["store<br/>~/.models for every model,<br/>OLLAMA_MODELS too"]
    St --> O["ollama<br/>install, start"]
    O --> M["models<br/>ollama pull"]
    M --> C["config<br/>hey-computer.json,<br/>actions.json"]
    C --> B["build<br/>b.ps1"]
    B --> T["test<br/>bt.ps1"]
    T --> S["speech<br/>whisper + Piper"]
    S -.->|"-Autostart"| A["start at sign-in"]
    S -.->|"-DesktopShortcut"| D["desktop shortcut"]
```

| Option | Does |
|---|---|
| `-Only config,build`, `-Skip prereqs,test` | Run only some steps, or all but some (`prereqs`, `store`, `ollama`, `models`, `config`, `build`, `test`, `speech`, `autostart`, `shortcut`) |
| `-Location`, `-WakeWord`, `-Voice`, `-Persona`, `-Llm` | Written into `hey-computer.json` (created from the example if missing; `-ForceConfig` starts it afresh and keeps a `.bak`) |
| `-Model deepseek-r1:14b`, `-RefineModel qwen2.5:3b`, `-Vision` | Ollama models to pull and use; `-Vision` adds `qwen2.5vl:7b` for "what's on my screen" |
| `-ModelHome D:\models` | The shared model folder (default `~/.models`, which every app finds by itself; anything else is saved as `DEEPSEEK_MODEL_HOME`). Ollama is pointed at it with `OLLAMA_MODELS` unless it already has models elsewhere |
| `-OllamaUrl http://box:11434` | Use Ollama on another machine (nothing is installed locally; models are pulled there) |
| `-Preset clang-cl`, `-Clean` | Build preset, full rebuild |
| `-Prebuilt` | Download the newest [release](https://github.com/cschladetsch/CppComputerVoice/releases) (Windows or Linux x64) instead of building: no Visual Studio Build Tools, no LLVM, no test run |
| `-GitHubCli` | Also install `gh`, for "what's failing in CI" |
| `-Autostart`, `-RemoveAutostart` | Start when you sign in (Windows Startup folder, Linux autostart entry, macOS LaunchAgent), or undo it |
| `-DesktopShortcut` | A desktop shortcut (Windows) |
| `-Yes`, `-DryRun` | Don't ask before installing packages; change nothing and say what would happen |

If Windows refuses to run scripts, use `powershell -ExecutionPolicy Bypass
-File install.ps1` (or `Set-ExecutionPolicy -Scope CurrentUser RemoteSigned`
once). `Get-Help ./install.ps1 -Detailed` has the rest. On Windows the Visual
Studio Build Tools download is about 3 GB and deepseek-r1:8b about 5 GB, so
the first run takes a while. If `hey-computer` is running, close it first: it
locks the old build.

## Build by hand

`install.ps1` does this for you. To do it yourself, you need CMake 3.25+,
Git, Python 3 (CppLmmModelStore's CMake needs it), Ninja and a C++23 compiler (Clang 19+, GCC 13+ or VS 2022 17.8+). On
Linux and macOS also libcurl (`sudo apt install libcurl4-openssl-dev`).
Everything else is fetched by CMake into `build/<preset>/_deps` on the first
configure. Executables (`hey-computer`, `hc_tests`) go to `bin/` at the repo
root, whichever preset built them.

```bash
cmake --preset clang
cmake --build --preset clang
ctest --preset clang
```

Then pull the model once (`ollama pull deepseek-r1:8b`, with `ollama serve`
running) and optionally fetch the ~250 MB of speech models up front with
`bin/hey-computer --download-only`; otherwise they download on first run.

Or use the PowerShell scripts (Windows PowerShell 5.1 or pwsh 7, any OS):

| Script | Does |
|---|---|
| `./b.ps1 [-Preset clang] [-Clean] [-NoTests]` | Configure and build app + tests into `.\bin` |
| `./bt.ps1 [-Preset clang] [-SkipBuild] [-Filter 'Weather*']` | `b.ps1`, then every GoogleTest suite |
| `./r.ps1 [-Preset clang] [-SkipBuild] [app args...]` | `b.ps1`, then run `hey-computer`, e.g. `./r.ps1 -v --text` |

Other presets: `clang-cl` (LLVM's MSVC-style driver), `vs2022` (cl.exe),
`release`, and `cuda` for GPU whisper (or `-DGGML_CUDA=ON`, `-DGGML_VULKAN=ON`,
`-DGGML_METAL=ON`). On Windows, clang++ uses the MSVC STL and Windows SDK, so
Visual Studio 2022 or its Build Tools must be installed. Two toolchain traps:
clang before 19 can't use libstdc++'s `<expected>` on Linux, and LLVM 21.1.1
clang++ can run out of memory on the MSVC C++23 STL headers (use
`--preset clang-cl` or another LLVM version). `HC_BUILD_TESTS=OFF` skips the
tests.

The 262 tests (260 on Windows) run offline: the desktop, the web and the
clock are faked, and the plugin loader is tested against the real dice
plugin.

## Run

```bash
bin/hey-computer                           # or ./r.ps1 -SkipBuild; Ollama must be running

# Anthropic API instead of DeepSeek:
export ANTHROPIC_API_KEY=sk-ant-...      # PowerShell: $env:ANTHROPIC_API_KEY="sk-ant-..."
bin/hey-computer --llm anthropic --model MODEL_ID   # or "model" in hey-computer.json
```

Then: *"Computer, what's the tallest mountain in Africa?"* in one breath, or
*"Computer"*, wait for the chime, and ask. Interrupt a reply with
*"Computer, stop"* or a new question. After a reply it keeps listening for
10 seconds, so just carry on (*"and when was he born?"*, *"why?"*) without
the wake word; *"thanks"* or silence ends it. Spoken, typed and web-page
questions all share one conversation. Say *"new conversation"* to clear it;
it also clears after 10 idle minutes.

Your settings are in `hey-computer.json` in the repo root (`install.ps1`
makes it from [`hey-computer.example.json`](hey-computer.example.json)). It's gitignored, as is `actions.json`,
so your keys and phrases stay out of commits. See
[configuration.md](docs/configuration.md) for every option, and
[accounts.md](docs/accounts.md) to connect Home Assistant, your calendar,
Gmail and Spotify.

### The web page

```powershell
./web.ps1            # build and start it, then open http://127.0.0.1:8766/
./web.ps1 -Voice     # and keep listening on the microphone; the page shows what you say live
./web.ps1 --remote   # and let your phone use it over Wi-Fi: scan the QR code under Health
```

A React page in [`web/`](web) with the assistant as its backend: type or
dictate questions, read the replies, have the PC say them if you like, stop
it talking, start a new conversation, and browse the skills. It needs
Node.js 18+ (`winget install OpenJS.NodeJS.LTS`). The API only answers this
PC. See [web.md](docs/web.md).

The options you'll most likely want:

| Option | Effect |
|---|---|
| `--wake-word "ok jarvis"` | Any one to three words, matched by sound (default `computer`) |
| `--location "Melbourne"` | Weather home (default: from your IP address) |
| `--voice en_US-amy-medium` | Another [Piper voice](https://huggingface.co/rhasspy/piper-voices) |
| `--ollama-model deepseek-r1:14b` | A bigger model (any pulled Ollama model works) |
| `--refine-model qwen2.5:3b` | A faster model for tidying up what it heard |
| `--persona adult` | Frank, uncensored answers, swearing allowed, for adults who opt in |
| `--disable-skills open,dictation`, `--list-skills` | Choose skills |
| `--text`, `--tts none` | Type instead of talking; print instead of speaking |
| `--serve`, `--web-only` | Also serve the [web page](docs/web.md); serve only the page |
| `--listen-file talk.wav -v` | Run a recording through the pipeline to see what it heard |
| `-v` | Debug logs |

## Layout

```
include/            all headers (hc_core's public include directory)
  HeyPlugin.h       C ABI for skill plugins
  skills/           one header per built-in skill
src/
  main.cpp          wiring, options file, --login, signal handling
  Assistant.cpp     listener state machine, request routing, follow-ups, routines, barge-in
  Refiner.cpp       tidies what whisper heard when no skill matched; warms up Ollama models
  Skill.cpp         ISkill registry, SkillSet, enable/disable, skill settings
  Plugins.cpp       loads plugin DLLs / shared objects
  skills/           one self-registering file per skill (32 skills)
  Desktop.cpp       what the desktop skills drive; DesktopWin.cpp is the Windows side (media keys,
                    media info, clipboard, typing, windows, screenshots, toasts, power, brightness,
                    themes, projection, Wi-Fi, system figures)
  OAuth.cpp         refresh-token access for Spotify and Google, and the --login loopback sign-in
  SpokenText.cpp    numbers, times and lists as they should be said; HTML and RSS to plain text
  EchoCancel.cpp    Windows Voice Capture DSP: the microphone minus the PC's own output
  BargeIn.cpp       listens for the wake phrase while it talks
  WakeWord.cpp      wake phrases: sound-alike matching, stop and reset commands
  Segmenter.cpp     energy VAD
  Stt.cpp           whisper.cpp wrapper
  Ollama.cpp        DeepSeek via Ollama /api/chat (default)
  Anthropic.cpp        Anthropic Messages API client (--llm anthropic)
  Tts.cpp           Speech base (sentence pipelining, foreign-language parts), Piper and espeak-ng
  Audio.cpp         miniaudio capture, playback, chimes
  ImageGen.cpp      picture backends: stable-diffusion.cpp and A1111/Forge
  Actions.cpp       allowlisted open/launch/search router used by OpenSkill
  Volume.cpp        master volume and per-app mute
  Models.cpp        downloads on top of CppLmmModelStore
  Http*.cpp         WinHTTP / libcurl transports
  Process.cpp       spawn without a shell, optionally capturing stdout
  WebServer.cpp     the web page's HTTP API and live event stream (--serve)
  Config.cpp        command line and hey-computer.json
  Paths.cpp         exe dir and repo root
  Utterance.cpp     text normalisation and spoken-number parsing shared by the skills
plugins/            sample C plugin (dice) and hc_add_plugin()
tests/              GoogleTest suites, one file per component, all offline
web/                the React page (Vite + TypeScript); web.ps1 builds and serves it
docs/               these docs, the demo GIF, its transcript and its renderer
actions.example.json       sample actions.json (copy to the repo root)
hey-computer.example.json  sample hey-computer.json (copy to the repo root)
install.ps1         bootstrap everything (see Install)
b.ps1 bt.ps1 r.ps1  build / build + test / build + run
web.ps1             build + run with the web page
```

## Resource use and running all the time

It's built to stay on. The figures below are rough, from a Windows PC
running whisper on the CPU (no GPU found); check Task Manager for
`hey-computer.exe` and `ollama.exe` to see yours.

| Process | Memory | CPU |
|---|---|---|
| `hey-computer` | About 400 to 500 MB, mostly the two whisper models (`tiny.en` for the wake word, `base.en` for the question) | Near zero while the room is quiet: it only watches the microphone level. A second or two of work each time it hears speech, and some while it talks if barge-in is on |
| Piper | A short-lived process for each sentence it speaks, gone when it finishes | Brief bursts while speaking |
| Ollama with `deepseek-r1:8b` | About 5 to 6 GB while the model is loaded | Heavy while it answers, idle otherwise |

Ollama holds the model in memory for 30 minutes after it was last used
(the app sends `keep_alive: 30m` so follow-up questions don't wait for a
reload), then frees it. The app also loads the model once when it starts,
so expect the 5 to 6 GB for the first half hour after sign-in. A smaller
`--refine-model` such as `qwen2.5:3b` adds its own few GB while it's
loaded. With `--llm anthropic` and `--no-refine`, Ollama isn't used at all.

To start it when you sign in to Windows:

```powershell
./install.ps1 -Only autostart -Autostart   # adds "Hey Computer" to your Startup folder, minimised
./install.ps1 -RemoveAutostart             # undo
```

This starts at sign-in, not at boot before anyone logs on: it needs your
microphone, speakers and desktop. On Windows a dot in the notification area
shows it's running (green listening, grey muted); right-click it to mute the
microphone, open the web page or quit (`--no-tray` hides it). On Linux it writes an autostart entry and
on macOS a LaunchAgent. The Ollama installer normally starts Ollama at
sign-in too; if yours doesn't, start it from the Start menu.

## Notes and limits

- Wake spotting runs whisper on the first 2.5 s of every utterance, roughly
  50 to 150 ms of CPU each with `tiny.en`. It only runs when the Silero
  voice detector hears a voice, so music and noise cost almost nothing, but
  a TV with people talking still keeps it busy.
- Echo cancellation needs Windows and the default microphone. On macOS and
  Linux, or with `--device`, the microphone hears the speakers, so barge-in
  works best with headphones or the volume down.
- While it's speaking, barge-in transcribes the last 3 s every 0.75 s,
  which costs some CPU while it talks (`--no-barge-in` turns it off).
- The desktop skills (media keys, windows, display, Wi-Fi, typing,
  screenshots) are Windows only. Elsewhere they say so; web skills, system
  figures and opening things work everywhere.
- Translation goes through the local model, so it takes as long as a short
  LLM answer (about 30 s with deepseek-r1:8b on HomeDesk).
- Piper's 2023.11.14-2 macOS binaries are known to be flaky; use
  `--tts espeak` or `--piper-exe` with your own build if it fails there.
