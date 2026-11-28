# CppComputerVoice

An always-on voice assistant in C++23. Say **"Hey Computer"**, ask a question,
and hear the answer. By default everything runs locally with free, open
models: the answer comes from DeepSeek on your own Ollama server, the same
setup CppLocalLlmCodeAssist uses. `--llm anthropic` sends questions to Anthropic
through the Anthropic API instead.

```mermaid
flowchart LR
    Mic["Microphone<br/>(miniaudio, 16 kHz)"] --> VAD["Segmenter<br/>energy VAD"]
    VAD -->|utterance| Wake["whisper tiny.en<br/>first 2.5 s"]
    Wake -->|"'Hey Computer …'"| STT["whisper base.en<br/>full utterance"]
    Wake -->|"bare 'Hey Computer'"| Chime["chime, wait for question"] --> STT
    STT -->|text| LLM{"--llm"}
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
| Wake word | whisper.cpp `tiny.en` + fuzzy matcher | No training or vendor keys; tolerant of "hey cloud", "hey clod", "heyanthropic" |
| Speech to text | [whisper.cpp](https://github.com/ggml-org/whisper.cpp) v1.9.6, `base.en` | Accurate, fully local, CPU or GPU |
| LLM (default) | DeepSeek `deepseek-r1:8b` via [Ollama](https://ollama.com) `/api/chat`, reasoning off | Local and free; same server and model naming as CppLocalLlmCodeAssist |
| LLM (`--llm anthropic`) | Anthropic Messages API, `anthropic-opus-5-5`, effort `low` | Raw HTTPS + nlohmann::json (there is no official C++ SDK) |
| Text to speech | [Piper](https://github.com/rhasspy/piper) `en_US-lessac-medium` (espeak-ng fallback) | Natural local neural voice; release binary downloaded automatically |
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

    U->>M: "Hey Computer, how far is the moon?"
    M->>S: 16 kHz PCM, every 100 ms
    S-->>S: speech onset, pre-roll, hangover
    S->>W: utterance (first 2.5 s)
    W-->>S: "Hey Computer, how far..."
    Note over W: WakeWordMatcher finds the phrase
    S->>T: whole utterance
    T-->>L: "how far is the moon?"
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
    Idle --> Answering: "Hey Computer" + question
    Idle --> AwaitQuestion: bare "Hey Computer" (rising chime)
    AwaitQuestion --> Answering: next utterance
    AwaitQuestion --> Idle: command timeout (falling chime)
    Answering --> Idle: reply spoken
    Answering --> AwaitQuestion: reply spoken and --follow-up
    Answering --> Idle: "new conversation" clears history
```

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
        +Find(transcript) optional~Match~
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
    Assistant --> WakeWordMatcher
    ModelManager ..> Transcriber : model paths
    ModelManager ..> PiperSpeech : voice + binary
```

### Build targets and dependencies

```mermaid
flowchart TB
    exe["hey-computer<br/>(bin/)"] --> core
    tests["hc_tests<br/>(bin/)"] --> core
    tests --> gtest["GTest::gtest_main"]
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
| `./bt.ps1 [-Preset clang] [-SkipBuild] [-Filter 'WakeWord*']` | `b.ps1`, then every GoogleTest suite via CTest (or `hc_tests --gtest_filter`) |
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

Then: *"Hey Computer, what's the tallest mountain in Africa?"* in one breath, or
*"Hey Computer"*, wait for the rising chime, and ask. A falling chime means it
gave up waiting. Say *"new conversation"* to clear history; history also
resets after 10 idle minutes.

Useful options (`hey-computer --help` for all):

| Option | Effect |
|---|---|
| `--list-devices`, `--device N` | Pick a microphone |
| `--stt-model small.en` | More accurate transcription (any ggml whisper model name) |
| `--wake-model base.en` | Use the same model for both stages (loaded once) |
| `--vad-threshold 0.02` | Fixed speech threshold if the adaptive one misbehaves in a noisy room |
| `--follow-up` | After a reply, take one more question without the wake word |
| `--ollama-model deepseek-r1:14b` | A bigger DeepSeek (any pulled Ollama model works) |
| `--think` | Let deepseek-r1 reason before answering: better on hard questions, much slower to start speaking |
| `--llm anthropic`, `--effort medium` | Use Anthropic; deeper answers at higher effort |
| `--tts espeak` / `--tts none` | Robotic but tiny / print only |
| `--text` | Type questions instead of speaking (no mic or whisper needed) |
| `--ollama-url http://host:11434` | Use Ollama on another machine |
| `-v` | Debug logs: transcripts, noise floor, whisper output |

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
    DL --> GH["github.com<br/>Piper release, unpacked with tar"]
    App -.->|"DeepSeek weights"| Ollama["Ollama's own store<br/>(ollama pull)"]
```

Models are resolved through `deepseek::ModelStore`, so they live alongside the
models used by CppLocalLlmCodeAssist:

```
<model home>/whisper/ggml-tiny.en.bin
<model home>/whisper/ggml-base.en.bin
<model home>/piper-voices/en_US-lessac-medium.onnx(.json)
<model home>/piper-2023.11.14-2/piper/piper[.exe]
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
src/
  main.cpp        wiring, signal handling
  Assistant.*     Idle → AwaitQuestion → Answer state machine
  Segmenter.*     energy VAD
  WakeWord.*      fuzzy "Hey Computer" matcher, reset-command detection
  Stt.*           whisper.cpp wrapper
  ChatBackend.hpp interface both LLM clients implement
  Ollama.*        DeepSeek via Ollama /api/chat (default)
  Anthropic.*        Anthropic Messages API client (--llm anthropic)
  Tts.*           Speech base (sentence pipelining), Piper and espeak-ng engines
  Audio.*         miniaudio capture queue, playback, chimes
  Models.*        downloads on top of CppLmmModelStore
  Http*.cpp       WinHTTP / libcurl transports
  Process.*       spawn without a shell (CreateProcessW / posix_spawnp)
  Config.*        CLI parsing
tests/            GoogleTest suites, one file per component (87 tests, all offline):
                  WakeWord, Segmenter, Ollama and Anthropic (request/response/rollback), Tts
                  (sentence pipeline with a fake engine), Audio (WAV decode,
                  chimes), Models (ModelStore paths), Http, Process, Config, Stt
b.ps1 bt.ps1 r.ps1  build / build+test / build+run
```

## Notes and limits

- Wake spotting runs whisper on every utterance's first 2.5 s, which costs
  roughly 50–150 ms of CPU per utterance with `tiny.en`. It only runs when the
  VAD hears something, but a TV in the room will keep it busy.
- The microphone is ignored while Anthropic is thinking or speaking, so the
  assistant doesn't hear itself; you can't interrupt a reply by voice yet.
- Piper's 2023.11.14-2 macOS binaries are known to be flaky; use
  `--tts espeak` or `--piper-exe` with your own build if it fails there.
