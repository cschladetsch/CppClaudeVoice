# Architecture

How a spoken request becomes an answer: the audio path, the listener state
machine, how a request is routed between skills, the tidy-up model and the
LLM, and how replies are spoken. For the skills themselves see
[skills.md](skills.md); for settings see [configuration.md](configuration.md);
for the web page and its API see [web.md](web.md).

- [The big picture](#the-big-picture)
- [Audio in: echo cancellation, the VAD and wake spotting](#audio-in)
- [Listener states](#listener-states)
- [Interrupting a reply (barge-in)](#interrupting-a-reply-barge-in)
- [Routing a request](#routing-a-request)
- [Tidying up what it heard](#tidying-up-what-it-heard)
- [Speech out](#speech-out)
- [Core types](#core-types)
- [Build targets and dependencies](#build-targets-and-dependencies)
- [What it keeps between runs](#what-it-keeps-between-runs)
- [Model storage](#model-storage)
- [LLM requests](#llm-requests)

## The big picture

```mermaid
flowchart LR
    Mic["Microphone"] --> AEC["Echo canceller<br/>(Windows Voice Capture DSP)"]
    AEC --> VAD["Segmenter<br/>energy VAD"]
    VAD -->|utterance| Silero["Silero VAD<br/>a voice?"]
    Silero -->|voice| Wake["whisper tiny.en<br/>wake phrase?"]
    Wake -->|yes| STT["whisper base.en<br/>the question"]
    STT --> Route{"routing"}
    Route -->|"routine, skill,<br/>or follow-up"| Skills["SkillSet<br/>32 skills + plugins"]
    Route -->|"nothing matched"| Refine["SkillRouter (tool calls)<br/>or Refiner (tidies the words)"]
    Refine -->|"a skill"| Skills
    Refine -->|"still nothing"| LLM["DeepSeek on Ollama<br/>or Anthropic API"]
    Skills --> TTS["Piper TTS<br/>sentence by sentence"]
    LLM -->|"streamed as it's written"| TTS
    TTS --> Spk["Speaker"]
    Spk -. "cancelled out of" .-> AEC
    TTS -. "while speaking" .-> Barge["BargeInListener<br/>'Computer, stop'"]
```

### One question, end to end

```mermaid
sequenceDiagram
    autonumber
    actor U as You
    participant M as Microphone + AEC
    participant S as Segmenter
    participant W as Wake whisper (tiny.en)
    participant T as STT whisper (base.en)
    participant K as SkillSet
    participant R as Refiner
    participant L as ChatBackend
    participant P as Speech (Piper)

    U->>M: "Computer, um, how far is the moon?"
    M->>S: 16 kHz PCM, every 100 ms
    S-->>S: speech onset, pre-roll, hangover
    S-->>S: Silero: is it a voice?
    S->>W: utterance (first 2.5 s)
    Note over W: WakeWordMatcher finds "Computer"
    S->>T: whole utterance
    T->>K: "um how far is the moon"
    K-->>T: no skill claims it
    T->>R: tidy it up
    R-->>K: "how far is the moon?" (still no skill)
    K->>L: ask the LLM
    alt --llm deepseek (default)
        L->>L: POST Ollama /api/chat (deepseek-r1:8b)
    else --llm anthropic
        L->>L: POST Anthropic /v1/messages
    end
    L-->>P: reply text, streamed as it's written
    P->>U: first sentence spoken while the rest arrives
```

## Audio in

On Windows the default microphone goes through the **Voice Capture DSP**
(`CLSID_CWMAudioAEC`), the echo canceller Windows uses for calls. It
subtracts whatever the default speaker is playing (the assistant's own
replies, music, a video) from the microphone, so it can still hear you over
them. `--echo-test` plays tones and reports how much of them reaches the
microphone with and without it (about 37 dB less on a desktop with
speakers). It needs the default microphone: `--device N` or
`--no-echo-cancel` use the raw one, as do macOS and Linux.

```mermaid
flowchart TB
    subgraph win["Windows, default microphone"]
        RawMic["Mic capture"] --> DSP["Voice Capture DSP<br/>AEC + noise suppression"]
        Loop["Speaker loopback<br/>(what the PC plays)"] --> DSP
    end
    Other["Plain miniaudio capture<br/>(--device N, --no-echo-cancel,<br/>macOS, Linux)"]
    DSP --> Src["AudioSource<br/>16 kHz mono float"]
    Other --> Src
    Src --> Seg["Segmenter<br/>adaptive noise floor,<br/>pre-roll, hangover"]
    Seg -->|"utterance ends after<br/>--silence-ms (800) idle,<br/>--question-silence-ms (1500) mid-question"| Utt["utterance PCM"]
    Utt --> Vad{"Silero VAD<br/>a voice in it?"}
    Vad -->|"no: noise, music, a door"| Drop
    Vad -->|yes| Wake["tiny.en on the first 2.5 s<br/>WakeWordMatcher (by sound)"]
    Wake -->|"wake phrase found"| Base["base.en on the whole utterance"]
    Wake -->|"no wake phrase"| Drop["ignored"]
```

The energy segmenter passes on anything loud: the TV, music, a door, typing.
Before whisper is asked about it, the **Silero** voice detector (a 1 MB
model that whisper.cpp runs, `ggml-silero-v6.2.0.bin` in the shared model
folder) checks for a voice: at least about 160 ms of 32 ms frames with a
speech probability of `--silero-threshold` (0.5) or more. That costs about
a millisecond per second of audio, where `tiny.en` costs hundreds, and it
cuts false wakes. A question already under way is never dropped this way.
`--no-silero` turns it off; if the model can't be downloaded or loaded, the
app says so and carries on without it.

The wake phrase is matched by sound rather than spelling: each word is
reduced to a rough consonant skeleton ("computer", "compuer" and "come
pewter" all become `kmptr`), compared with an edit distance, and allowed to
span up to three words. A one-word wake word has to start what you say, or
follow a greeting ("hey computer"), a filler ("um, computer") or the end of a
sentence, so *"my computer is slow"* doesn't wake it.

`--listen-file talk.wav -v` runs a recording through this same path instead
of the microphone and prints what each utterance was heard as.
`--save-utterances DIR` keeps every utterance it hears as a WAV; those make
good cases for the audio regression tests in [tests/audio](../tests/audio/README.md),
which play real recordings through this whole path and check the questions
that come out.

## Listener states

```mermaid
stateDiagram-v2
    [*] --> Idle
    Idle --> Idle: utterance without wake phrase
    Idle --> Continue: "Computer" + question
    Continue --> Answering: quiet for --question-silence-ms
    Continue --> Continue: more speech after a pause (appended)
    Idle --> AwaitQuestion: bare "Computer" (chime + "Yes?")
    Idle --> Idle: timer or alarm due (announced)
    AwaitQuestion --> Answering: next utterance
    AwaitQuestion --> Idle: --command-timeout (falling chime)
    Answering --> Idle: reply spoken, or "Computer, stop"
    Answering --> Continue: "Computer" + new question while speaking
    Answering --> AwaitQuestion: bare "Computer" while speaking
    Answering --> AwaitQuestion: reply spoken (follow-up window)
    AwaitQuestion --> Idle: "thanks", or --follow-up-seconds of quiet
```

After a reply it keeps listening for `--follow-up-seconds` (10) without the
wake word, and every answer in that window extends it, so a conversation
just carries on. All questions, spoken, typed or from the web page, belong
to one conversation: the LLM is sent the last `--history-turns` (20)
exchanges, skill answers included ("what's the weather?" then "should I take
an umbrella?" reaches the LLM with the forecast), until "new conversation"
or `--conversation-timeout` minutes of quiet. A short follow-up such as
"why?" or "and what about Paris?" skips the tidy-up model, which would only
be guessing without the context.

The wake phrase ends after a short silence so the "Yes?" comes quickly; a
question ends only after a longer one, so you can stop to think
mid-sentence. Anything the microphone picked up while it was thinking or
talking is discarded, except a barge-in.

## Interrupting a reply (barge-in)

While it talks, the main loop is blocked in `Speech::Say`, so a
`BargeInListener` thread takes the microphone. Every 0.75 s it transcribes
the last 3 s with the wake model and looks for the wake phrase. With echo
cancellation on it hears you, not itself.

```mermaid
sequenceDiagram
    participant A as Assistant::Say
    participant B as BargeInListener (jthread)
    participant P as Speech
    actor U as You

    A->>B: start (mic, wake model, phrases)
    A->>P: Say(reply)
    loop every 750 ms while speaking
        B->>B: RMS of the last 3 s above threshold?
        B->>B: tiny.en transcribe, WakeWordMatcher
    end
    U->>B: "Computer, what about tomorrow?"
    B->>P: Interrupt()
    P-->>A: Say returns early
    A->>B: stop and join
    alt only "stop", "never mind", "that's enough"
        A->>A: back to Idle
    else bare "Computer"
        A->>A: AwaitQuestion (chime)
    else wake phrase + question
        A->>A: Continue with the heard audio, then Answer
    end
```

`--no-barge-in` turns it off.

## Routing a request

`Assistant::Answer` gives every request to the cheapest thing that can
answer it, in this order:

```mermaid
flowchart TD
    Q["question (after the wake phrase)"] --> Stop{"stop / never mind?"}
    Stop -->|yes| Idle["back to Idle"]
    Stop -->|no| Reset{"new conversation?"}
    Reset -->|yes| Clear["clear LLM history"]
    Reset -->|no| Routine{"a routine?<br/>good morning, good night,<br/>your own under routines"}
    Routine -->|yes| Steps["run each step through the skills,<br/>speak the answers together"]
    Routine -->|no| Skills{"a skill claims it?<br/>(priority order)"}
    Skills -->|yes| Speak["speak the skill's reply<br/>remember it for follow-ups"]
    Skills -->|no| Follow{"'and ...', 'what about ...'<br/>within 5 min of a skill answer?"}
    Follow -->|"merged, and a skill claims it"| Speak
    Follow -->|no| Router{"skill router?<br/>(model with tool calls)"}
    Router -->|"calls skills"| Speak
    Router -->|"no calls"| LLM
    Router -->|"off or no tool calling"| Ref{"refine on?"}
    Ref -->|"tidied words"| Again{"routine or skill now?"}
    Again -->|yes| Speak
    Again -->|no| LLM["ask the LLM, with remembered facts<br/>(history clears after 10 idle min)"]
    Ref -->|"off, unchanged or failed"| LLM
    LLM --> SpeakL["speak the LLM's reply"]
```

Follow-ups and routines are described in [skills.md](skills.md#follow-ups).

## Tidying up what it heard

Whisper mishears, and people say "um, can you, like, make it a bit
quieter". When no skill understands the words exactly as heard, the
`Refiner` asks a local model to fix obvious mishearings, drop fillers and
false starts, and rewrite loose commands into the wording the skills know.
The skills then get a second try. The console shows the rewrite:

```
You: um, can you, like, skip this one, I don't like it
  (understood as: next song)
Computer: Skipping.
```

```mermaid
flowchart LR
    H["heard:<br/>'whats the whether in melbourne'"] --> S1{"skills,<br/>as heard"}
    S1 -->|claimed| Done["answer"]
    S1 -->|none| M["Ollama<br/>refine-model (default ollama-model)<br/>keep_alive 30m"]
    M --> Acc{"Refiner::Accept<br/>a rewrite, not an answer?"}
    Acc -->|yes| T["'what's the weather in melbourne?'"]
    Acc -->|no| Orig["keep the original words"]
    T --> S2{"skills again"}
    S2 -->|claimed| Done
    S2 -->|none| LLM["LLM gets the tidied words"]
    Orig --> LLM
```

Exact commands skip this step and cost nothing. Questions *about* things stay
questions ("how do I shut down Linux?" never becomes a shutdown). If the
model answers instead of rewriting, or Ollama is unreachable, the original
words are used; after three failures in a row the refiner turns itself off for the
session. `"refine-model": "qwen2.5:3b"` uses a faster small model, and
`"refine": false` turns it off. Since December 2026 a question the router sends
on to the chat model passes through it too, so the chat model always gets the
tidied words; the page's Input list switches its model or turns it off while the
app runs ([models.md](models.md)).

### Routing with tool calls

When the tidy-up model can call tools (qwen3, qwen2.5 and llama3.x can
through Ollama; deepseek-r1 can't), the `SkillRouter` goes first: every
enabled skill and plugin is offered as a tool taking a plain-words command,
with the skill's description (and its quoted example phrases) as the tool's
description. The model answers with the calls to make, so *"could you make
it a touch louder and then pause"* runs the volume skill with "turn it up"
and the media skill with "pause", and both replies are spoken. No calls
means a question for the LLM, which gets the words as heard. A model
without tool calling answers Ollama's "does not support tools" the first
time, and the router steps aside for the session so the Refiner's rewrite
above is used instead. `--no-skill-router` keeps the rewrite only.

```mermaid
flowchart LR
    H["no skill understood it"] --> R{"SkillRouter<br/>(tool calling)"}
    R -->|"volume('turn it up'), media('pause')"| S["run each skill in turn"]
    R -->|"no calls"| LLM["LLM"]
    R -->|"no tool calling / Ollama down"| Ref["Refiner rewrite, then skills or LLM"]
```

At startup `WarmUpModels` sends an empty request for each Ollama model the
app uses (the DeepSeek chat model and the refine model) with `keep_alive: 30m`, so the
first question doesn't wait for a cold model to load.

## Speech out

LLM replies are streamed (Ollama's NDJSON, the Anthropic API's server-sent
events) straight into speech, so you hear the first sentence while the model
is still writing the second. `Speech::SayStreamed` runs three stages: the
writer (the LLM call) adds text to a `SpeechFeed`, which passes on each
finished sentence; a render thread turns sentences into WAVs; and the
calling thread plays them in order. Rendering and playback overlap too, so
you hear one sentence while the next is being synthesised. Interrupting
(barge-in, "stop", the page's Stop button) cancels the feed, which stops
the model mid-reply; what it had said stays in the conversation. Skill
answers go through the same path in one piece. Replies can carry foreign-language parts
as `[[fr:merci beaucoup|mehr-see boh-koo]]`. Those parts are spoken in a
Piper voice for that language when there is one (else the romanised text in
the usual voice), and shown on the console as "merci beaucoup (mehr-see
boh-koo)".

```mermaid
sequenceDiagram
    participant A as Assistant
    participant R as Render thread
    participant E as Piper / espeak-ng
    participant Q as Ready queue
    participant D as Speaker (miniaudio)

    A->>R: SpeechFeed: each finished sentence as the LLM writes it,<br/>then SplitVoices and sentences
    loop each sentence or foreign part
        R->>E: render in the main voice, or ForeignVoice(lang)
        E-->>R: sN.wav
        R->>Q: push sN.wav
    end
    loop until the queue is drained or Interrupt()
        Q-->>A: pop next wav
        A->>D: play
    end
```

The voice's speed and pitch (`--voice-speed`, `--voice-pitch`) are applied
by Piper's length scale and by relabelling the WAV's sample rate. Bare wake
replies ("Yes?", "Go ahead.") are rendered at startup, so they play with no
delay.

## Core types

```mermaid
classDiagram
    class Assistant {
        +Run(stop)
        +RunText(stop)
        -Answer(question)
        -RunRoutine(request)
        -Say(text)
    }
    class ChatBackend {
        <<interface>>
        +Ask(text) expected~ChatReply~
        +Reset()
        +Name() string
    }
    class OllamaClient
    class AnthropicClient
    class Refiner {
        +Refine(heard) optional~string~
        +Accept(heard, answer)$
    }
    class Speech {
        <<abstract>>
        +Say(text)
        +SayPrepared(text)
        +Interrupt()
        #Render(sentence, wav)*
    }
    class PiperSpeech
    class EspeakSpeech
    class SilentSpeech
    class AudioSource {
        <<interface>>
        +Read(timeout)
        +Flush()
    }
    class Microphone
    class EchoCancelledMicrophone
    class Segmenter {
        +Push(pcm) utterances
    }
    class BargeInListener {
        +Listen(stop) optional~Heard~
    }
    class WakePhrases {
        +Find(transcript)
    }
    class SkillSet {
        +Handle(request) optional~string~
        +Poll() announcements
    }
    class ISkill {
        <<interface>>
        +Name()
        +Handle(request)
        +Poll()
    }
    class SkillContext {
        Config config
        FetchFn fetch
        WebFn web
        ClockSource clock
    }
    class Desktop {
        <<interface>>
        media, windows, clipboard,
        display, Wi-Fi, power ...
    }
    class OAuthToken {
        +Get() access token
        +Configured()
    }
    class PluginSkill

    ChatBackend <|.. OllamaClient
    ChatBackend <|.. AnthropicClient
    Speech <|-- PiperSpeech
    Speech <|-- EspeakSpeech
    Speech <|-- SilentSpeech
    AudioSource <|.. Microphone
    AudioSource <|.. EchoCancelledMicrophone
    Assistant --> ChatBackend
    Assistant --> Refiner
    Assistant --> Speech
    Assistant --> AudioSource
    Assistant --> Segmenter
    Assistant --> WakePhrases
    Assistant --> SkillSet
    Assistant ..> BargeInListener : while speaking
    SkillSet o-- ISkill
    ISkill <|.. PluginSkill
    ISkill ..> SkillContext : made with
    ISkill ..> Desktop : SystemDesktop()
    ISkill ..> OAuthToken : Spotify, Google
```

`Desktop` has one real implementation per platform
(`src/DesktopWin.cpp` on Windows, `src/Desktop.cpp` elsewhere) and a
`FakeDesktop` in the tests, so every desktop skill is tested without
touching the machine. `WebFn` is faked the same way for the web skills.

## Build targets and dependencies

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
    net -->|yes| win["winhttp, dxva2, advapi32,<br/>gdiplus, ole32 ..."]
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

Skills are an OBJECT library linked straight into each executable, so the
linker can't drop a self-registration that nothing references.

## What it keeps between runs

Small JSON files in the state dir (`%LOCALAPPDATA%\HeyComputer` on Windows,
`~/.local/state/hey-computer` elsewhere, or `--state-dir`), each written to
a temporary file and renamed, so a crash never leaves half a file:

| File | Holds |
|---|---|
| `timers.json`, `alarms.json` | Running timers and alarms. One that came due while the app was off goes off at start-up, unless it's more than 12 hours stale |
| `memory.json` | Facts from "remember that ...". They're added to the system prompt of every LLM question, for both backends, under "Things the user asked you to remember" |
| `remote.json` | The secret token for `--remote` (the phone link) |
| `utterances/` | The last 50 things the microphone picked up (`--keep-utterances`), each a WAV and a `.json`: Silero's verdict and score, what whisper heard, whether it took it as meant for it, the question. Written by `UtteranceLog`; the oldest go as new ones come |
| `audio-tests/` | Your own audio regression cases, made from those on the web page (Sounds, Train) |

The conversation itself isn't kept: it clears after 10 idle minutes, and
on restart.

## Model storage

```mermaid
flowchart LR
    App["hey-computer"] --> MM["ModelManager"]
    MM --> MS["deepseek::ModelStore<br/>EnsureModelDir()"]
    MS --> Home{"model home"}
    Home -->|"DEEPSEEK_MODEL_HOME set"| H1["that directory"]
    Home -->|"otherwise"| H2["~/.models<br/>(an older ~/.local/share/deepseek/models<br/>is used if it's the only one)"]
    MM -->|missing files| DL["HttpDownload<br/>(.part, then rename)"]
    DL --> HF["huggingface.co<br/>whisper, Piper voices, SD-Turbo"]
    DL --> GH["github.com<br/>Piper and stable-diffusion.cpp releases"]
    App -.->|"DeepSeek weights"| Ollama["Ollama<br/>(ollama pull, OLLAMA_MODELS=~/.models)"]
```

```
<model home>/whisper/ggml-tiny.en.bin
<model home>/whisper/ggml-base.en.bin
<model home>/piper-voices/en_GB-jenny_dioco-medium.onnx(.json)
<model home>/piper-voices/fr_FR-siwis-medium.onnx           (first French reply)
<model home>/piper-2023.11.14-2/piper/piper[.exe]
<model home>/stable-diffusion.cpp/vulkan/.../sd-cli[.exe]  (first picture)
<model home>/sd-models/sd_turbo-f16-q8_0.gguf              (first picture)
```

All of your AI projects share one model folder, **`~/.models`**, through
CppLmmModelStore from CppLocalLlmCodeAssist: this app's whisper, Piper and
Stable Diffusion files, CppLocalLlmCodeAssist's memory, and Ollama's own
models when `OLLAMA_MODELS` points there (`install.ps1` sets that up). A
model downloaded by one app is never downloaded again by another.

`--model-home DIR` (or `DEEPSEEK_MODEL_HOME`) overrides it. The store comes from
CppLocalLlmCodeAssist at a pinned commit (`HC_CPPLLM_TAG`); point
`FETCHCONTENT_SOURCE_DIR_CPPLOCALLLMCODEASSIST` at a working copy to develop
against local changes.

## LLM requests

**DeepSeek** (default), POSTed to `http://127.0.0.1:11434/api/chat`:

```json
{
  "model": "deepseek-r1:8b",
  "messages": [{"role": "system", "content": "<voice prompt>"}, ...],
  "stream": true,
  "think": false,
  "keep_alive": "30m",
  "options": {"num_ctx": 8192}
}
```

Spoken and web replies are streamed (`"stream": true`, one JSON object per
line) so speech starts with the first sentence; the Refiner, the skill
router (with `"tools"`) and skills that ask the model something send
`"stream": false`. `think: false` stops deepseek-r1 producing a reasoning trace, so replies
start quickly; any inline `<think>…</think>` is stripped anyway. Models
without a reasoning mode reject `think`, so the client drops it and retries.
At startup the app checks `/api/tags` and tells you to `ollama pull` a
missing model.

**Anthropic API** (`--llm anthropic`, needs `ANTHROPIC_API_KEY`):

```json
{
  "model": "<--model>",
  "max_tokens": 16000,
  "system": "<voice prompt: plain spoken sentences, brief>",
  "messages": [ ... ],
  "output_config": { "effort": "low" },
  "stream": true,                 // server-sent events, for spoken replies
  "fallbacks": "default"          // only with --fallbacks
}
```

Sent with `anthropic-version: 2026-10-21` and the
`server-side-fallback-2026-07-01` beta, so a refusal is retried on a
fallback model server-side when `--fallbacks` is on. Assistant turns
are stored verbatim, thinking blocks included, as multi-turn history
requires.

Both backends get the same system prompt rule: the model can't act or see
live data, so it says so instead of pretending ("Opening File Explorer now"
while nothing happens). `--persona adult` swaps in a frank, uncensored
prompt; `--system` / `--system-file` replace it entirely.
