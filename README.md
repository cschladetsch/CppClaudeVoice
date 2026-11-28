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
