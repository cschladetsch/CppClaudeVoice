# CppComputerVoice

An always-on, Alexa-style voice assistant in C++23. Say **"Computer"**
(or any wake phrases you choose), then ask a question or give a command:
*"what's the weather"*, *"set a timer for ten minutes"*, *"open Explorer"*,
or anything else. Built-in skills answer live requests themselves (time,
date, weather from Open-Meteo, timers and reminders, volume, opening apps,
folders and websites, web search), skills are pluggable (one file each, or a
DLL through a C ABI), and your own phrases in `actions.json` run
PowerShell commands you write. Everything else goes to the LLM. By default
everything runs locally with free, open models: answers come from DeepSeek on
your own Ollama server, the same setup CppLocalLlmCodeAssist uses.
`--llm anthropic` sends questions to Anthropic through the Anthropic API instead.

![Demo: wake reply, weather, a timer, time, volume, a plugin and a DeepSeek answer](docs/demo.gif)

*A real session on Windows in `--text` mode (the same pipeline as voice, minus
the microphone; the "You:" echo lines are trimmed): skills answer instantly, the dice come from a C plugin, and
only the last question reaches DeepSeek. Regenerate with
`python3 docs/render_demo.py docs/demo.txt docs/demo.gif`.*

```mermaid
flowchart LR
    Mic["Microphone<br/>(miniaudio, 16 kHz)"] --> VAD["Segmenter<br/>energy VAD"]
    VAD -->|utterance| Wake["whisper tiny.en<br/>first 2.5 s"]
    Wake -->|"'Computer …'"| STT["whisper base.en<br/>full utterance"]
    Wake -->|"bare 'Computer'"| Chime["chime, wait for question"] --> STT
    STT -->|text| Skills{"SkillSet<br/>actions.json, help, timer, clock,<br/>weather, volume, plugins, open"}
    Skills -->|handled| TTS
    Skills -->|no skill matched| LLM{"--llm"}
    LLM -->|"deepseek (default)"| Ollama["Ollama /api/chat<br/>deepseek-r1:8b"]
    LLM -->|anthropic| API["Anthropic Messages API<br/>anthropic-opus-5-5"]
    Ollama -->|reply| TTS["Piper TTS<br/>sentence pipeline"]
    API -->|reply| TTS
    TTS --> Spk["Speaker"]
    Store[("CppLmmModelStore<br/>~/.local/share/deepseek/models")] -.-> Wake & STT & TTS
```

| Stage | Choice | Why |
|---|---|---|
| Audio I/O | [miniaudio](https://miniaud.io) 0.11.26 | Single file, WASAPI/CoreAudio/ALSA/Pulse, resamples to 16 kHz for us |
| Voice activity | `Segmenter` (in-tree) | Adaptive-noise-floor energy gate with pre-roll and hangover; cheap enough to run forever |
| Wake word | whisper.cpp `tiny.en` + fuzzy matcher | No training or vendor keys; tolerant of "hey compuer", "hey compute her", "heycomputer" |
| Skills | `ISkill` + self-registering built-ins + C-ABI plugins | Local models have no tool calling; rules are instant, predictable and testable |
| Volume | Windows Core Audio `IAudioEndpointVolume` (pactl / osascript elsewhere) | The real master volume of the default output device |
| Weather | [Open-Meteo](https://open-meteo.com) forecast + geocoding, location from geojs.io / ipwho.is | Free, no API key or sign-up |
| Speech to text | [whisper.cpp](https://github.com/ggml-org/whisper.cpp) v1.9.6, `base.en` | Accurate, fully local, CPU or GPU |
| LLM (default) | DeepSeek `deepseek-r1:8b` via [Ollama](https://ollama.com) `/api/chat`, reasoning off | Local and free; same server and model naming as CppLocalLlmCodeAssist |
| LLM (`--llm anthropic`) | Anthropic Messages API, `anthropic-opus-5-5`, effort `low` | Raw HTTPS + nlohmann::json (there is no official C++ SDK) |
| Text to speech | [Piper](https://github.com/rhasspy/piper) `en_GB-jenny_dioco-medium`, a soft female voice, slightly lower and slower (espeak-ng fallback) | Natural local neural voice; release binary downloaded automatically |
| Model storage | [CppLmmModelStore](https://github.com/cschladetsch/CppLocalLlmCodeAssist/tree/main/external/CppLmmModelStore) from CppLocalLlmCodeAssist | One shared store for all your local-model tools |
| HTTPS | WinHTTP on Windows, libcurl elsewhere | No OpenSSL build on Windows; uses the OS cert store and proxy |

## Architecture

### One question, end to end

```mermaid
sequenceDiagram
    autonumber
    actor U as You
    participant M as Microphone
    participant S as Segmenter
    participant W as Wake whisper (tiny.en)
    participant T as STT whisper (base.en)
    participant L as ChatBackend
    participant P as Speech (Piper)

    U->>M: "Computer, how far is the moon?"
    M->>S: 16 kHz PCM, every 100 ms
    S-->>S: speech onset, pre-roll, hangover
    S->>W: utterance (first 2.5 s)
    W-->>S: "Computer, how far..."
    Note over W: WakeWordMatcher finds the phrase
    S->>T: whole utterance
    Note over T: SkillSet gets first refusal (weather, timers, open ...)
    T-->>L: "how far is the moon?" (no skill matched)
    alt --llm deepseek (default)
        L->>L: POST Ollama /api/chat (deepseek-r1:8b)
    else --llm anthropic
        L->>L: POST Anthropic /v1/messages (anthropic-opus-5-5)
    end
    L-->>P: reply text
    P->>U: spoken reply, sentence by sentence
    Note over M,S: mic audio captured while thinking or speaking is discarded
```

### Listener states

```mermaid
stateDiagram-v2
    [*] --> Idle
    Idle --> Idle: utterance without wake phrase
    Idle --> Continue: "Computer" + question
    Continue --> Answering: quiet for --question-silence-ms
    Continue --> Answering: more speech after a pause (appended)
    Idle --> AwaitQuestion: bare "Computer" (chime + "Yes?")
    Idle --> Idle: timer fires (announced)
    AwaitQuestion --> Answering: next utterance (ends after --question-silence-ms)
    AwaitQuestion --> Idle: command timeout (falling chime)
    Answering --> Idle: reply spoken, or "Computer, stop" while speaking
    Answering --> Continue: "Computer" + question while speaking (barge-in)
    Answering --> AwaitQuestion: bare "Computer" while speaking
    Answering --> AwaitQuestion: reply spoken and --follow-up
    Answering --> Idle: "new conversation" clears history
```

The wake phrase ends after a short silence (`--silence-ms`, 800 ms) so the
"Yes?" comes quickly. A question ends only after a longer one
(`--question-silence-ms`, 1500 ms), so you can stop to think mid-sentence:
"Computer, what's the ... weather in Paris" is one question. Raise it if
you still get cut off.

You can interrupt it while it talks: "Computer, stop" (or "never mind",
"shut up", "that's enough") stops the reply, and "Computer" with a new
question stops it and asks that instead.

`--listen-file talk.wav -v` runs a recording through the same pipeline
instead of the microphone and prints what each utterance was heard as,
which is the quickest way to see why a wake phrase was missed.

### Speech pipeline

Rendering and playback overlap, so you hear the first sentence while the
rest is still being synthesised.

```mermaid
sequenceDiagram
    participant A as Assistant
    participant R as Render thread
    participant E as Piper / espeak-ng
    participant Q as Ready queue
    participant D as Speaker (miniaudio)

    A->>R: Say(reply) split into sentences
    loop each sentence
        R->>E: sentence -> sN.wav
        E-->>R: wav written
        R->>Q: push sN.wav
    end
    loop until queue drained
        Q-->>A: pop next wav
        A->>D: play (blocking)
    end
```

### Core types

```mermaid
classDiagram
    class Assistant {
        +Run(stop)
        +RunText(stop)
        -OnUtterance(pcm)
        -Answer(question)
    }
    class ChatBackend {
        <<interface>>
        +Ask(text) expected~ChatReply~
        +Reset()
        +Turns() size_t
        +Name() string
    }
    class OllamaClient {
        +ListModels()
        +StripThinking(text)$
    }
    class AnthropicClient {
        +SupportsServerFallbacks(model)$
    }
    class Speech {
        <<abstract>>
        +Say(text)
        #Render(sentence, wav)*
    }
    class PiperSpeech
    class EspeakSpeech
    class SilentSpeech
    class Microphone {
        +Open(device)$
        +Read(timeout)
        +Flush()
    }
    class Segmenter {
        +Push(pcm) utterances
        +Reset()
    }
    class Transcriber {
        +Load(model, threads)$
        +Transcribe(pcm, prompt)
    }
    class WakeWordMatcher {
        +WakeWordMatcher(phrase)
        +Find(transcript) optional~Match~
    }
    class SkillSet {
        +Add(skill, priority)
        +Handle(request) optional~string~
        +Poll() announcements
    }
    class ISkill {
        <<interface>>
        +Name()
        +Handle(request)
        +Poll()
    }
    class SkillRegistry {
        +Add(SkillInfo)$
        +All()$
    }
    class PluginSkill {
        HeyPlugin* api
        void* instance
    }
    class ModelManager {
        +EnsureWhisper(name)
        +EnsurePiperVoice(voice)
        +EnsurePiperExecutable()
    }

    ChatBackend <|.. OllamaClient
    ChatBackend <|.. AnthropicClient
    Speech <|-- PiperSpeech
    Speech <|-- EspeakSpeech
    Speech <|-- SilentSpeech
    Assistant --> ChatBackend
    Assistant --> Speech
    Assistant --> Microphone
    Assistant --> Segmenter
    Assistant --> Transcriber : wake + stt
    Assistant --> WakeWordMatcher : WakePhrases
    Assistant --> SkillSet
    SkillSet o-- ISkill
    SkillRegistry ..> ISkill : factories
    ISkill <|.. CustomActionSkill
    ISkill <|.. HelpSkill
    ISkill <|.. TimerSkill
    ISkill <|.. ClockSkill
    ISkill <|.. WeatherSkill
    ISkill <|.. VolumeSkill
    ISkill <|.. OpenSkill
    ISkill <|.. PluginSkill
    ModelManager ..> Transcriber : model paths
    ModelManager ..> PiperSpeech : voice + binary
```

### Build targets and dependencies

```mermaid
flowchart TB
    exe["hey-computer<br/>(bin/)"] --> skills
    tests["hc_tests<br/>(bin/)"] --> skills
    tests --> gtest["GTest::gtest_main"]
    tests -.->|loads| dice["dice plugin<br/>(bin/plugins/)"]
    exe -.->|loads at startup| dice
    skills["hc_skills<br/>OBJECT library<br/>src/skills/*.cpp"] --> core
    core["hc_core<br/>static library"] --> ms["ModelStore::ModelStore"]
    core --> whisper["whisper + ggml"]
    core --> ma["hc_miniaudio"]
    core --> json["nlohmann_json"]
    core --> spd["spdlog"]
    core --> net{"WIN32?"}
    net -->|yes| winhttp["winhttp.lib"]
    net -->|no| curl["CURL::libcurl"]
    ms --> json
    ms --> spd

    subgraph cpplocal["CppLocalLlmCodeAssist (FetchContent, pinned commit)"]
        ms
        spd
        gtest
    end
    subgraph fetched["Fetched from GitHub"]
        whisper
        ma
        json
    end
```

## Build

Prerequisites: CMake 3.25+, Git, Python 3 (CppLmmModelStore's CMake requires
it), and a C++23 compiler (Clang 19+, GCC 13+ or VS 2022 17.8+), and Ninja. On Linux and
macOS also libcurl (`sudo apt install libcurl4-openssl-dev`). All other
dependencies are fetched by CMake into `build/<preset>/_deps` on the first
configure. Every executable (`hey-computer`, `hc_tests`) is written to `bin/` at
the repo root, whichever preset built it. Third-party code is compiled with
warnings off and its headers are treated as system headers, so warnings you
see are from this project.

```bash
# clang++ (Windows, Linux, macOS) - needs Ninja and LLVM on PATH
cmake --preset clang
cmake --build --preset clang
ctest --preset clang
```

Or use the PowerShell scripts (Windows PowerShell 5.1 or pwsh 7, any OS):

| Script | Does |
|---|---|
| `./b.ps1 [-Preset clang] [-Clean] [-NoTests]` | Configure and build app + tests; executables go to `.\bin` |
| `./bt.ps1 [-Preset clang] [-SkipBuild] [-Filter 'Weather*']` | `b.ps1`, then every GoogleTest suite via CTest (or `hc_tests --gtest_filter`) |
| `./r.ps1 [-Preset clang] [-SkipBuild] [app args...]` | `b.ps1`, then run `hey-computer`; extra args go to the app, e.g. `./r.ps1 -v --text` |

Other presets: `clang-cl` (Windows, LLVM's MSVC-style driver), `vs2022`
(cl.exe), `release` (whatever CMake picks), `cuda`. On Windows, clang++ uses
the MSVC STL and Windows SDK, so Visual Studio 2022 (or its Build Tools) must
be installed; clang finds it automatically. Two known toolchain traps: clang
before 19 can't use libstdc++'s `<expected>` on Linux, and (per
CppLocalLlmCodeAssist's `t.ps1`) LLVM 21.1.1 clang++ can run out of memory
on the MSVC C++23 STL headers; switch to `--preset clang-cl` or another LLVM
version if you hit that.

Use `--preset cuda` (or `-DGGML_CUDA=ON`, `-DGGML_VULKAN=ON`, `-DGGML_METAL=ON`)
for GPU whisper. `HC_BUILD_TESTS=OFF` skips the tests.

## Run

```bash
ollama pull deepseek-r1:8b               # once; Ollama must be running (ollama serve)
bin/hey-computer --download-only           # optional: fetch ~250 MB of speech models up front
bin/hey-computer                           # or ./r.ps1

# Anthropic instead of DeepSeek:
export ANTHROPIC_API_KEY=sk-ant-...      # PowerShell: $env:ANTHROPIC_API_KEY="sk-ant-..."
bin/hey-computer --llm anthropic              # or ./r.ps1 --llm anthropic
```

Then: *"Computer, what's the tallest mountain in Africa?"* in one breath, or
*"Computer"*, wait for the rising chime, and ask. A falling chime means it
gave up waiting. Say *"new conversation"* to clear history; history also
resets after 10 idle minutes.

Useful options (`hey-computer --help` for all):

| Option | Effect |
|---|---|
| `--wake-word "ok jarvis"` | Any one to three words, matched by sound; repeat (or use `\|`) for several (default `computer`) |
| `--acks "Yes?\|Go ahead."`, `--no-chime` | What a bare wake word answers with (`none` = chime only) |
| `--skills timer,clock`, `--disable-skills open`, `--list-skills` | Choose skills |
| `--plugins DIR` | Plugin directory (default `bin/plugins`) |
| `--config FILE` | Options file (default `hey-computer.json` in the repo root) |
| `--persona adult` | Frank, uncensored answers with swearing allowed, for adults who opt in (default: `default`) |
| `--system "..."`, `--system-file FILE` | Your own system prompt (beats `--persona`) |
| `--location "Sydney"` / `--location "-33.87,151.21"` | Weather home (default: from your IP address) |
| `--units metric\|imperial` | Weather units (default: imperial in the US, metric elsewhere) |
| `--actions FILE` | Custom actions file (default `actions.json` in the repo root) |
| `--no-skills` | Send everything to the LLM |
| `--list-devices`, `--device N` | Pick a microphone |
| `--stt-model small.en` | More accurate transcription (any ggml whisper model name) |
| `--wake-model base.en` | Use the same model for both stages (loaded once) |
| `--vad-threshold 0.02` | Fixed speech threshold if the adaptive one misbehaves in a noisy room |
| `--set focus.minutes=50` | Any skill setting (see [Connecting accounts](#connecting-accounts)) |
| `--login spotify`, `--login google` | One-time browser sign-in; prints the refresh token for `hey-computer.json` |
| `--no-refine`, `--refine-model qwen2.5:3b` | Act on exactly what whisper heard, or tidy it with a smaller, faster model (see [Tidying up what it heard](#tidying-up-what-it-heard)) |
| `--follow-up` | After a reply, take one more question without the wake word |
| `--ollama-model deepseek-r1:14b` | A bigger DeepSeek (any pulled Ollama model works) |
| `--think` | Let deepseek-r1 reason before answering: better on hard questions, much slower to start speaking |
| `--llm anthropic`, `--effort medium` | Use Anthropic; deeper answers at higher effort |
| `--voice en_US-amy-medium` | Another [Piper voice](https://huggingface.co/rhasspy/piper-voices) (default `en_GB-jenny_dioco-medium`, female); it downloads on first use |
| `--voice-speed 0.9`, `--voice-pitch 0.9` | Slower and deeper (defaults 0.95 and 0.94; 1 = the voice as recorded) |
| `--tts espeak` / `--tts none` | Robotic but tiny / print only |
| `--text` | Type questions instead of speaking (no mic or whisper needed) |
| `--ollama-url http://host:11434` | Use Ollama on another machine |
| `-v` | Debug logs: transcripts, noise floor, whisper output |

### Settings file: `hey-computer.json`

Everything above can live in `hey-computer.json` in the repository root (next
to `bin/`; or `--config FILE`), so you don't retype it. It and `actions.json`
are your own settings, so `.gitignore` keeps them out of commits. A copy left
in your home folder from older versions still works, with a warning to move it. Keys are the long
options without the dashes, lists repeat the option, and the command line
wins. Start from [`hey-computer.example.json`](hey-computer.example.json):

```json
{
  "wake-word": ["computer"],
  "voice": "en_GB-jenny_dioco-medium",
  "voice-speed": 0.95,
  "voice-pitch": 0.94,
  "refine": true,
  "acks": ["Yes?", "I'm listening.", "Go ahead.", "What's up?"],
  "chime": true,
  "location": "Sydney",
  "disable-skills": ["open"],
  "focus": {"minutes": 50, "break": 10},
  "home-assistant": {"url": "http://homeassistant.local:8123", "token": "..."}
}
```

An object holds a skill's own settings: `"focus": {"minutes": 50}` is the
same as `--set focus.minutes=50`. Empty strings count as unset, so the
example file's blanks are harmless. [Connecting accounts](#connecting-accounts)
lists them all.

### Tidying up what it heard

Whisper mishears, and people say "um, can you, like, make it a bit quieter".
When no skill understands the words exactly as heard, a local model tidies
them up first: it fixes obvious mishearings, drops fillers and false starts,
and rewrites loose commands into the wording the skills know. Then the skills
get a second try, and only after that does the LLM answer. The console
shows what it made of it:

```
You: um, can you, like, skip this one, I don't like it
  (understood as: next song)
Computer: Skipping.
```

Exact commands skip this step and cost nothing extra. Questions *about*
things stay questions ("how do I shut down Linux?" is never turned into a
shutdown), and if the model answers instead of rewriting, or Ollama is
unreachable, the original words are used. It uses your `ollama-model`
(already loaded, so no model swap); set `"refine-model": "qwen2.5:3b"` for a
faster small model if you have the VRAM for both, or `"refine": false` to
turn it off.

### Wake word

The wake word is **"Computer"**. Change it with `"wake-word"` in
`hey-computer.json` (or `--wake-word`). It takes one to three words, or a list
for several at once:

```json
{ "wake-word": ["computer"] }
{ "wake-word": ["hey computer"] }
{ "wake-word": ["computer", "ok jarvis"] }
```

Names are matched by sound, so whisper's mishearings ("commuter", "compute
her") still count. A one-word wake word must start what you say, or follow a
greeting ("hey computer"), a filler ("um, computer") or the end of a
sentence. So *"Computer, lights"* wakes it and *"my computer is slow"*
doesn't. A two- or three-word phrase such as `"hey computer"` needs its first
word, which makes it the stricter choice in a talkative room.

### Personas and the system prompt

The default prompt answers general questions factually, including health,
anatomy and sex, without moralising. `--persona adult` (or `"persona":
"adult"` in the settings file) switches to a frank, uncensored prompt where
explicit topics and swearing are fine. Both keep one rule: the model must
never claim to have opened something or invent live data. `--system` /
`--system-file` replace the prompt entirely. The prompt can only steer the
model: deepseek-r1 has its own safety training and may still refuse some
things; for fewer refusals, pull an uncensored or "abliterated" model in
Ollama and pass it with `--ollama-model`.

### Wake phrases

Any one to three words work: a greeting ("hey", "hi", "ok", ...) and a name.
Whisper mishears names, so the name is matched by *sound*: each word is
reduced to a rough consonant skeleton ("computer", "compuer" and "come pewter"
all become `kmptr`), compared with an edit distance, and allowed to span up
to three words. That works for any name you pick ("hey friday" matches "hey
fry day"), not only ones with hand-made alias lists. A bare wake phrase is
answered with a random, never-repeated "Yes?", "I'm listening.", "Go
ahead."... rendered ahead of time, so there is no synthesis delay.

## Skills: things it does itself

Every request is offered to the skills first, in priority order
(`--list-skills` shows it); the first one that recognises it answers, and
only what none of them claims reaches the LLM. The model is also told it cannot act or see live data, so it says so
instead of pretending ("Opening File Explorer now" while nothing happens).

```mermaid
flowchart TD
    Q["request after the wake word"] --> R{"'new conversation'?"}
    R -->|yes| Reset["clear history"]
    R -->|no| C{"actions.json phrase?"}
    C -->|yes| PS["powershell -Command (your command)<br/>spoken {text} in $env:HEY_TEXT"]
    C -->|no| H{"help / timer / clock /<br/>weather / volume?"}
    H -->|timer| T["TimerSkill<br/>announces when due"]
    H -->|clock| K["local time and date"]
    H -->|weather| W["geocode place or IP location<br/>-> Open-Meteo forecast"]
    H -->|volume| V["IAudioEndpointVolume<br/>default output device"]
    H -->|no| P{"plugin claims it?<br/>(bin/plugins/*.dll)"}
    P -->|yes| PR["plugin's reply"]
    P -->|no| I{"draw / make a picture of ...?"}
    I -->|yes| IM["ImageSkill<br/>worker thread -> PNG, opens it,<br/>announces when ready"]
    I -->|no| O{"open / launch / go to /<br/>search for ...?"}
    O -->|allowlisted| L["CreateProcessW, no shell<br/>explorer.exe, notepad.exe, https URL"]
    O -->|unknown thing| Sorry["Sorry, I don't know how to open X"]
    O -->|no| LLM["DeepSeek or Anthropic"]
```

| Skill | Try saying |
|---|---|
| Help | "what can you do" |
| Timers and reminders | "set a timer for 10 minutes", "a 90 second timer", "remind me in 20 minutes to check the oven", "how much time is left", "cancel the timer" |
| Clock | "what time is it", "what's the date", "what day is it" |
| Weather | "what's the weather", "will it rain tomorrow", "weather in Paris on Friday", "how cold is it outside", "do I need an umbrella" |
| Volume | "set the volume to 3" (out of 10), "volume 40 percent", "louder", "turn it down a lot", "what's the volume" |
| Mute | "mute" (or "mute everything", "silence") mutes every other program, including ones that start later, but not the assistant; "unmute" restores exactly what it muted. Quitting also restores them. (macOS/Linux: the master mute) |
| Sleep | "sleep", "go to sleep", "put the computer to sleep": answers, then sleeps the PC (not hibernate) |
| Power | "lock the computer"; "shut down" and "restart" ask first ("Say yes to confirm"; answer "Computer, yes" within 30 seconds); "sleep in 30 minutes", "shut down in an hour" (one-minute warning), "cancel the shutdown" |
| Alarms | "set an alarm for 7 am", "wake me up at 6:30", "remind me at 5 pm to call Mum", "remind me to take the bins out at 8 tonight", "what alarms do I have", "cancel my alarms". Spoken and shown as a Windows notification when due |
| Sums and units | "what's 17 times 23", "15 percent of 80", "square root of 2", "2 to the power of 10", "convert 5 miles to kilometres", "how many cups in a litre", "100 fahrenheit in celsius", "100 km/h in mph". Worked out exactly, locally |
| Notes | "note that the plumber comes Tuesday", "take a note: buy milk", "read my notes", "how many notes do I have". Dated bullets in `~/Documents/HeyComputer/notes.md` (`--notes-file`) |
| Media | "play", "pause", "next song", "previous track" (media keys, any player); "what's playing" (Windows media controls: Spotify, browsers, ...) |
| Clipboard | "read my clipboard", "summarise my clipboard" (by the local DeepSeek; spoken when ready) |
| Windows | "minimise everything", "show the desktop", "switch to Chrome", "close Notepad" (asks the app to close, so unsaved work still prompts) |
| Find files | "find the file budget", "find files named invoice", "where is my resume file": an Explorer search under your home folder |
| System | "how much battery is left", "what's the CPU usage", "how much memory am I using", "how much disk space is free", "what's my IP address", "system status" |
| Dictation | "type this: see you at eight", "type hello world", "press enter": types into the focused window |
| Screen | "take a screenshot" (saved to the pictures folder); "what's on my screen", "read the error on my screen" (a local vision model: `ollama pull qwen2.5vl:7b`, or `--vision-model`) |
| Follow-ups | Right after a skill answers: "and tomorrow?", "what about in Paris?", "how about Friday?" (the console shows "understood as: what's the weather in melbourne tomorrow") |
| Routines | "good morning": the time, today's weather, your calendar (if connected) and the headlines; "good night": tomorrow's calendar and weather. Make your own under `routines` |
| Focus | "focus for 25 minutes", "start a pomodoro", "how long is left", "stop focusing": mutes other apps and pauses notifications, says when time's up, then when the break is over (`focus`: `minutes`, `break`, `mute`, `pause-notifications`) |
| Translate | "how do you say thank you in Japanese", "translate where is the station into French", "what's goodbye in Spanish": the local model translates, and the answer is spoken in a voice for that language (Piper voices for 20 languages, downloaded on first use; others are sounded out in the usual voice) |
| Dev | "run the build", "run the tests" (says pass or fail and the last error when done), "git status", "what's failing in CI" (GitHub Actions via `gh`), "open the repo in VS Code". The repo is this one unless `dev.repo` says otherwise |
| Display | "set the brightness to 40", "brighter", "dim the screen" (DDC/CI monitors and laptop panels), "turn on dark mode", "light mode", "extend the displays", "duplicate the screen", "second screen only". "Night light on" opens its settings: Windows has no API for it |
| Network | "am I online", "what Wi-Fi am I on", "turn Wi-Fi off/on", "run a speed test", "what's my public IP" |
| Read aloud | "read this" (the text selected in the window in front), "read this page" (the article open in your browser). "Computer, stop" stops it |
| News | "what's the news", "headlines", "news about the Ashes", "tech news" (Google News for `news.region`, default AU, or your own RSS `news.feed`) |
| Stocks | "how's the ASX today", "how's the market", "what's Apple's share price", "what's bitcoin at" (Yahoo Finance; `stocks.default` is the market) |
| Spotify | "play some jazz", "play my Discover Weekly", "play So What by Miles Davis", "play songs by Taylor Swift", "play the album Kind of Blue" (bare "play"/"pause" stay with the media keys) |
| Home Assistant | "turn on the kitchen lights", "turn the lounge lamp off", "dim the lamp to 30 percent", "activate movie night", "is the porch light on", "what's the bedroom temperature" |
| Calendar | "what's on today", "what's on my calendar tomorrow", "do I have any meetings on Friday", "what's my next meeting" |
| Email | "do I have any new email", "read my latest email", "any emails from GitHub" (Gmail, read-only) |
| Dice (sample plugin) | "roll a die", "roll two dice", "flip a coin" |
| Pictures | "draw a cat on a skateboard", "make me a picture of a lighthouse at night", "generate an image of Mount Fuji in the snow" (see [Pictures](#pictures)) |
| Open | "open Explorer", "open my downloads folder", "start Notepad", "open calculator", "open task manager", "go to YouTube", "open example dot com" |
| Web search | "search for C++ coroutines", "look up the Mariana Trench" |

Built-in actions come from a fixed allowlist and are launched without a
shell; the only spoken text that can reach a command line is a URL-encoded
search query or a validated domain name.

### Connecting accounts

News, stocks, translation, focus, display, network and read-aloud need
nothing set up. The rest need an account, all under their own key in
`hey-computer.json`:

| Skill | What to put in `hey-computer.json` | Where it comes from |
|---|---|---|
| Home Assistant | `"home-assistant": {"url": "http://homeassistant.local:8123", "token": "..."}` | Home Assistant > your profile > Security > Long-lived access tokens > Create token |
| Calendar (any) | `"calendar": {"ics-url": ["https://calendar.google.com/calendar/ical/.../basic.ics"]}` | Google Calendar > Settings > your calendar > "Secret address in iCal format"; Outlook.com > Settings > Shared calendars > Publish; iCloud > Share calendar > Public. Several links are fine |
| Calendar and Gmail (Google) | `"google": {"client-id": "...", "client-secret": "...", "refresh-token": "..."}` | See below |
| Spotify | `"spotify": {"client-id": "...", "client-secret": "...", "refresh-token": "..."}` | See below. Starting music needs Spotify Premium; without keys "play ..." opens a Spotify search |
| Dev | `"dev": {"repo": "C:\\code\\app", "build": ".\\bt.ps1", "test": "ctest --test-dir build", "github-repo": "me/app"}`, plus `"repos": {"voice": "C:\\..."}` for "git status for voice" | CI needs the [GitHub CLI](https://cli.github.com) signed in: `gh auth login` |
| Other voices | `"voices": {"ja": "ja_JP-hi_fi_captain-medium", "fr": "none"}` | Any [Piper voice](https://huggingface.co/rhasspy/piper-voices); `none` sounds the language out in the usual voice |

**Spotify keys.** At [developer.spotify.com/dashboard](https://developer.spotify.com/dashboard),
create an app, tick Web API, and add the redirect URI `http://127.0.0.1:8888/callback`.
Put its client id and secret under `spotify`, then run `bin\hey-computer --login spotify`:
your browser opens, you agree, and it prints the `refresh-token` line to add.

**Google keys.** In the [Google Cloud console](https://console.cloud.google.com), create a
project, enable the Google Calendar API and the Gmail API, set up the OAuth consent screen
(External, add yourself as a test user, then Publish so the sign-in doesn't expire after a
week), and create an OAuth client ID of type Desktop app. Put its id and secret under
`google`, then run `bin\hey-computer --login google`. It asks for read-only access to your
calendar and mail; Google will warn that the app is unverified, which is expected for an
app only you use.

Refresh tokens are as good as a password for those accounts: `hey-computer.json` is
gitignored, so keep it that way.

### Pictures

"Computer, draw a fox in the snow" makes the picture locally and for
free, saves it to `~/Pictures/HeyComputer/` (named by date and subject), opens
it, and says "Here's your picture of a fox in the snow" when it's done. You
can carry on talking while it draws; it makes one picture at a time.

```mermaid
flowchart LR
    S["ImageSkill<br/>(worker thread)"] --> B{"--image-backend"}
    B -->|"auto: server answers?"| A["AUTOMATIC1111 / Forge<br/>POST /sdapi/v1/txt2img<br/>at --image-url"]
    B -->|"auto: no server, or sdcpp"| SD["stable-diffusion.cpp sd-cli<br/>SD-Turbo q8_0 GGUF, 1 step"]
    SD -.->|first use| GH["latest GitHub release<br/>vulkan build, avx2 fallback"]
    SD -.->|first use| HF["huggingface.co<br/>Green-Sky/SD-Turbo-GGUF (2 GB)"]
    A --> PNG["~/Pictures/HeyComputer/<br/>2026-11-28_181502-a-fox-in-the-snow.png"]
    SD --> PNG
```

- **Default: [stable-diffusion.cpp](https://github.com/leejet/stable-diffusion.cpp)**, the ggml
  C++ port of Stable Diffusion. On first use the app fetches the latest release
  into the model store (`<model home>/stable-diffusion.cpp/<build>/`) and the
  SD-Turbo model (`<model home>/sd-models/`), saying so while it downloads.
  SD-Turbo needs one sampling step, so a 512×512 picture takes a few seconds
  on a GPU and well under a minute on a CPU. On Windows it tries the Vulkan
  build (any NVIDIA, AMD or Intel GPU) and falls back to the AVX2 CPU build;
  `--image-build cuda12` (or `avx512`, ...) picks one.
- **AUTOMATIC1111, Forge or SD.Next**: if one is running at `--image-url`
  (default `http://127.0.0.1:7860`, started with `--api`), `auto` uses it
  instead, with whatever checkpoint it has loaded. `--image-backend sdcpp` or
  `a1111` forces one.
- Any SD 1.x/2.x/SDXL checkpoint works with sd.cpp: `--image-model D:\models\juggernaut.safetensors --image-steps 25`
  (more than four steps turns classifier-free guidance on). Nothing filters
  prompts or pictures; it's your machine.

| Option (or `hey-computer.json` key) | Default |
|---|---|
| `--image-backend` | `auto` |
| `--image-url` | `http://127.0.0.1:7860` |
| `--image-model` | SD-Turbo q8_0 GGUF from Hugging Face |
| `--image-build` | `auto` |
| `--image-steps`, `--image-size` | `1`, `512` |
| `--image-dir` | `~/Pictures/HeyComputer` |
| `--no-open-image` (`"open-image": false`) | pictures open when ready |

### Adding a skill

**Built in.** Add one file under `src/skills/` (and its header under
`include/skills/`). It implements `ISkill` and registers itself; nothing else
needs editing, and CMake picks up new files on the next configure:

```cpp
// src/skills/JokeSkill.cpp
#include "Skill.hpp"
#include "Utterance.hpp"

namespace hc {
namespace {

class JokeSkill final : public ISkill {
public:
    std::string_view Name() const override { return "joke"; }
    std::optional<std::string> Handle(std::string_view request) override {
        if (NormalizeRequest(request) != "tell me a dad joke") return std::nullopt;
        return "I'm reading a book on anti-gravity. It's impossible to put down.";
    }
};

HC_REGISTER_SKILL({.name = "joke",
                   .description = "\"tell me a dad joke\"",
                   .priority = 45,
                   .make = [](const SkillContext&) { return std::make_unique<JokeSkill>(); }});

}  // namespace
}  // namespace hc
```

`SkillContext` hands a skill the `Config`, an HTTP fetcher and a clock, all
of which the tests replace with fakes. Skills are compiled into an OBJECT
library (`hc_skills`) that links straight into each executable, so the
linker can't drop a registration that nothing references.

**As a plugin.** Build a DLL / `.so` / `.dylib` against the C header
[`include/HeyPlugin.h`](include/HeyPlugin.h) and drop it in `bin/plugins`
(or `--plugins DIR`). Only plain C types cross the boundary (strings are
borrowed, replies go back through a callback), so plugins can be written in
C, C++ with any compiler, Rust or Zig, and don't need to match the app's
runtime. [`plugins/dice/dice.c`](plugins/dice/dice.c) is a complete example
in about 90 lines of C; `hc_add_plugin()` in `plugins/CMakeLists.txt` builds
more.

```mermaid
sequenceDiagram
    participant H as hey-computer
    participant D as dice.dll
    H->>D: LoadLibrary / dlopen
    H->>D: hey_plugin_entry()
    D-->>H: const HeyPlugin* (abi_version, name, priority, callbacks)
    H->>D: create(&host)  (log callback, config JSON)
    D-->>H: instance
    loop each request no earlier skill claimed
        H->>D: handle(instance, "roll two dice", emit, ctx)
        D-->>H: emit(ctx, "You rolled a 3 and a 5, 8 in total.") and return 1
    end
    H->>D: destroy(instance), then FreeLibrary
```

### Your own actions: `actions.json`

Map any phrase to any PowerShell command in `actions.json` in the repository
root (`--actions FILE` to use another path). Your phrases are checked
before the built-in skills, so you can override them. The file is re-read
whenever it changes; a broken edit is logged and the last good version stays
in use. Start from [`actions.example.json`](actions.example.json):

```json
{
  "actions": [
    {
      "phrases": ["lock the computer", "lock the screen"],
      "command": "rundll32.exe user32.dll,LockWorkStation",
      "say": "Locking the computer."
    },
    {
      "phrases": ["play {text} on youtube"],
      "command": "Start-Process (\"https://www.youtube.com/results?search_query=\" + [uri]::EscapeDataString($env:HEY_TEXT))",
      "say": "Searching YouTube for {text}."
    },
    {
      "phrase": "show my ip address",
      "command": "Get-NetIPAddress -AddressFamily IPv4 | Format-Table InterfaceAlias, IPAddress",
      "console": true
    }
  ]
}
```

| Field | Meaning |
|---|---|
| `phrase` / `phrases` | What you say after the wake word. Case, punctuation and lead-ins ("please", "can you") are ignored. One `{text}` captures the words in that spot. |
| `command` | PowerShell, run as `powershell.exe -NoProfile -ExecutionPolicy Bypass -Command <command>` (`pwsh` on Linux/macOS). |
| `say` | Spoken after launching (default "Done."); `{text}` is substituted. |
| `console` | `true` opens a PowerShell window that stays open, for commands whose output you want to read. Default: hidden. |

These commands are arbitrary by design and run as you, so treat the file like
a script. Captured speech is passed only as `$env:HEY_TEXT`, never pasted into
the command, so a mis-heard phrase cannot inject code; quote it in your
command as data.

## Model storage

```mermaid
flowchart LR
    App["hey-computer"] --> MM["ModelManager"]
    MM --> MS["deepseek::ModelStore<br/>EnsureModelDir()"]
    MS --> Home{"model home"}
    Home -->|DEEPSEEK_MODEL_HOME| H1["that directory"]
    Home -->|XDG_DATA_HOME| H2["$XDG_DATA_HOME/deepseek/models"]
    Home -->|"HOME (or USERPROFILE)"| H3["~/.local/share/deepseek/models"]
    MM -->|missing files| DL["HttpDownload<br/>(.part, then rename)"]
    DL --> HF["huggingface.co<br/>whisper + Piper voices"]
    DL --> GH["github.com<br/>Piper and stable-diffusion.cpp releases,<br/>unpacked with tar"]
    App -.->|"DeepSeek weights"| Ollama["Ollama's own store<br/>(ollama pull)"]
```

Models are resolved through `deepseek::ModelStore`, so they live alongside the
models used by CppLocalLlmCodeAssist:

```
<model home>/whisper/ggml-tiny.en.bin
<model home>/whisper/ggml-base.en.bin
<model home>/piper-voices/en_GB-jenny_dioco-medium.onnx(.json)
<model home>/piper-2023.11.14-2/piper/piper[.exe]
<model home>/stable-diffusion.cpp/vulkan/.../sd-cli[.exe]   (first picture)
<model home>/sd-models/sd_turbo-f16-q8_0.gguf             (first picture)
```

`<model home>` is `DEEPSEEK_MODEL_HOME`, else `$XDG_DATA_HOME/deepseek/models`,
else `~/.local/share/deepseek/models`. On native Windows (no `HOME`) it maps to
`%USERPROFILE%\.local\share\deepseek\models`; `--model-home DIR` overrides it.
The store comes from your repo at a pinned commit (`HC_CPPLLM_TAG`); point
`FETCHCONTENT_SOURCE_DIR_CPPLOCALLLMCODEASSIST` at a working copy to develop
against local changes.

## DeepSeek request

```json
{
  "model": "deepseek-r1:8b",
  "messages": [{"role": "system", "content": "<voice prompt>"}, ...],
  "stream": false,
  "think": false,
  "options": {"num_ctx": 8192}
}
```

POSTed to `http://127.0.0.1:11434/api/chat`. `think: false` stops deepseek-r1
from producing a reasoning trace, so replies start quickly; any inline
`<think>…</think>` text is stripped before speaking anyway. Models without a
reasoning mode reject `think`, so the client drops the field and retries.
At startup the app checks `/api/tags` and tells you to `ollama pull` the
model if it is missing. As in CppLocalLlmCodeAssist, Ollama keeps its own
weights; the shared ModelStore is only consulted for information.

## Anthropic request (`--llm anthropic`)

```json
{
  "model": "anthropic-opus-5-5",
  "max_tokens": 16000,
  "system": "<voice-assistant prompt: plain spoken sentences, brief>",
  "messages": [ ... ],
  "output_config": { "effort": "low" },
  "fallbacks": "default"
}
```

Sent with `anthropic-version: 2026-10-21` and `anthropic-beta:
server-side-fallback-2026-07-01`, so a safety-classifier refusal is retried on
a fallback model server-side (`--no-fallbacks` turns that off; it is also
omitted automatically for models that don't support it). Thinking is left at
the model's adaptive default, and assistant turns are stored verbatim
(including thinking blocks) as the API requires for multi-turn history.

## Layout

```
include/          all headers (hc_core's public include directory)
  HeyPlugin.h     C ABI for skill plugins
  skills/         one header per built-in skill
src/
  main.cpp        wiring, options file, signal handling
  Assistant.cpp   Idle → (Continue | AwaitQuestion) → Answer state machine, wake replies, timer announcements
  Skill.cpp       ISkill registry, SkillSet, enable/disable
  Plugins.cpp     loads plugin DLLs / shared objects
  skills/         one file per built-in skill, each self-registering:
                  CustomActionSkill (actions.json), Help, Dictation, Calc, Alarm, Timer, Notes, Clock,
                  SystemInfo, Weather, Power, Sleep, Volume, Media, Clipboard, Screen, Image, Windows,
                  FileSearch, Open; Background.cpp runs slow model calls off the listening loop
  ImageGen.cpp    picture backends: stable-diffusion.cpp (fetched on first use) and A1111/Forge
  Actions.cpp     allowlisted open/launch/search router used by OpenSkill
  Volume.cpp      master volume: Core Audio on Windows, pactl/osascript elsewhere
  Desktop.cpp     what the desktop skills drive; DesktopWin.cpp: media keys, GSMTC, clipboard,
                  SendInput typing, window switching, GDI+ screenshots, toasts, power, system figures
  EchoCancel.cpp  Windows Voice Capture DSP: the microphone minus the PC's own output
  BargeIn.cpp     listens for the wake phrase while it talks, to interrupt replies
  Paths.cpp       exe dir and repo root, where hey-computer.json and actions.json live
  Acknowledger.cpp  random, never-repeating "Yes?" replies
  Utterance.cpp   text normalisation and spoken-number parsing shared by the skills
  WakeWord.cpp    wake phrases: sound-alike matching, several phrases, reset-command detection
  Segmenter.cpp   energy VAD
  Stt.cpp         whisper.cpp wrapper
  Ollama.cpp      DeepSeek via Ollama /api/chat (default)
  Anthropic.cpp      Anthropic Messages API client (--llm anthropic)
  Tts.cpp         Speech base (sentence pipelining, prepared phrases), Piper and espeak-ng
  Audio.cpp       miniaudio capture queue, playback, chimes
  Models.cpp      downloads on top of CppLmmModelStore
  Http*.cpp       WinHTTP / libcurl transports
  Process.cpp     spawn without a shell (CreateProcessW / posix_spawnp), optionally capturing stdout
  Config.cpp      CLI and options-file parsing
plugins/          sample C plugin (dice) and hc_add_plugin()
tests/            GoogleTest suites, one file per component (262 tests, all offline),
                  including the plugin loader against the real dice plugin
docs/             demo GIF, its transcript and the script that renders it
actions.example.json     sample actions.json (copy to the repo root; git-ignored)
hey-computer.example.json  sample hey-computer.json (copy to the repo root; git-ignored)
b.ps1 bt.ps1 r.ps1  build / build+test / build+run
```

## Notes and limits

- Wake spotting runs whisper on every utterance's first 2.5 s, which costs
  roughly 50–150 ms of CPU per utterance with `tiny.en`. It only runs when the
  VAD hears something, but a TV in the room will keep it busy.
- **Echo cancellation (Windows):** the microphone goes through the Windows
  Voice Capture DSP, the echo canceller Windows uses for calls, so it doesn't
  hear what the PC plays: its own replies, music or video. It needs the default
  microphone (`--device` turns it off), `--no-echo-cancel` turns it off, and
  `--echo-test` plays tones and reports how much of them the microphone hears
  with and without it.
- While it is thinking, the microphone is ignored. While it is speaking, it
  listens for the wake phrase only: "Computer, stop" cuts the reply off,
  and "Computer, what about tomorrow?" cuts it off and asks the new question
  (`--no-barge-in` turns this off). There's no echo cancellation, so instead of
  waiting for silence it transcribes the last 3 s every 0.75 s and looks for
  the wake phrase, which costs some CPU while it talks. On a laptop with
  speakers near the microphone, speak up a little.
- Piper's 2023.11.14-2 macOS binaries are known to be flaky; use
  `--tts espeak` or `--piper-exe` with your own build if it fails there.
