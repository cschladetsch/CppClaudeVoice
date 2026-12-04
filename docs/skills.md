# Skills

Skills are the things it does itself, instantly and locally, without asking
the LLM. Every request is offered to them in priority order (lowest number
first); the first one that recognises it answers, and only what none of them
claims goes on to the [tidy-up model and the LLM](architecture.md#routing-a-request).
`hey-computer --list-skills` prints the live list, plugins included.

- [How a request finds its skill](#how-a-request-finds-its-skill)
- [Every skill](#every-skill)
- [Follow-ups](#follow-ups)
- [Routines](#routines)
- [Focus sessions](#focus-sessions)
- [Shutting down safely](#shutting-down-safely)
- [Translation and foreign voices](#translation-and-foreign-voices)
- [Pictures](#pictures)
- [Turning skills on and off](#turning-skills-on-and-off)
- [Adding a skill](#adding-a-skill)

## How a request finds its skill

```mermaid
flowchart TD
    Q["request"] --> A10["10 actions<br/>your actions.json phrases"]
    A10 -->|no| A12["12-30 quick and exact<br/>dictation, help, translate, calc,<br/>focus, alarm, timer"]
    A12 -->|no| A35["35-56 information<br/>notes, clock, network, sysinfo, calendar,<br/>email, home, weather, news, stocks,<br/>power, sleep, display"]
    A35 -->|no| A60["60-64 sound and text<br/>volume, spotify, media, read, clipboard"]
    A60 -->|no| A70["70 plugins<br/>(dice by default)"]
    A70 -->|no| A75["75-90 broad matchers last<br/>screen, image, dev, windows,<br/>findfile, open"]
    A75 -->|no| Next["follow-up merge, then the skill router<br/>(tool calls), then refine, then LLM"]
    A10 & A12 & A35 & A60 & A70 & A75 -->|claimed| Reply["speak the reply"]
```

The order matters where phrases overlap: your own `actions.json` phrases
beat everything; "play some jazz" reaches Spotify (61) before the media keys
(62), which keep bare "play" and "pause"; "open" (90) is last because "open
…" matches almost anything.

Slow work (a picture, a clipboard summary, a build) runs on a background
thread. The skill answers at once ("Drawing that now") and announces the
result when it is ready, through `ISkill::Poll`.

## Every skill

| Prio | Name | Try saying | Settings |
|---:|---|---|---|
| 10 | `actions` | your own phrases from `actions.json` | [`actions.json`](configuration.md#your-own-actions-actionsjson) |
| 12 | `dictation` | "type this: see you at eight", "type hello world", "press enter" | |
| 20 | `help` | "help", "what can you do" (every enabled skill, by group), "help with timers", "what can I say about music" (example phrases) | |
| 22 | `translate` | "how do you say thank you in Japanese", "translate where is the station into French", "what's goodbye in Spanish" | `voices.<lang>` |
| 25 | `calc` | "what's 17 times 23", "15 percent of 80", "square root of 2", "convert 5 miles to kilometres", "100 fahrenheit in celsius" | |
| 28 | `focus` | "focus for 25 minutes", "start a pomodoro", "how long is left", "stop focusing" | `focus.minutes`, `.break`, `.mute`, `.pause-notifications` |
| 29 | `alarm` | "set an alarm for 7 am", "wake me up at 6:30", "remind me at 5 pm to call Mum", "what alarms do I have", "cancel my alarms" | |
| 30 | `timer` | "set a timer for 10 minutes", "remind me in 20 minutes to check the oven", "how much time is left", "cancel the timer" | |
| 33 | `model` | "switch the model to dolphin", "switch the input model to qwen", "switch the image model to juggernaut", "use the adult persona", "what model are you using", "list the models" | [models.md](models.md) |
| 34 | `memory` | "remember that my car is on level 3", "what do you remember", "forget about my car", "forget everything"; then just ask "where did I park?" | `--state-dir` |
| 35 | `notes` | "note that the plumber comes Tuesday", "take a note: buy milk", "read my notes" | `--notes-file` |
| 40 | `clock` | "what time is it", "what's the date", "what day is it" | |
| 44 | `network` | "am I online", "what Wi-Fi am I on", "turn Wi-Fi off", "run a speed test", "what's my public IP" | |
| 45 | `sysinfo` | "how much battery is left", "what's the CPU usage", "how much memory am I using", "how much disk space is free", "system status" | |
| 47 | `calendar` | "what's on today", "what's on my calendar tomorrow", "do I have any meetings on Friday", "what's my next meeting" | `calendar.ics-url` or `google.*` ([accounts](accounts.md)) |
| 48 | `email` | "do I have any new email", "read my latest email", "any emails from GitHub" | `google.*` ([accounts](accounts.md)) |
| 49 | `home` | "turn on the kitchen lights", "dim the lamp to 30 percent", "activate movie night", "is the porch light on", "what's the bedroom temperature" | `home-assistant.url`, `.token` ([accounts](accounts.md)) |
| 50 | `weather` | "what's the weather", "will it rain tomorrow", "weather in Paris on Friday", "do I need an umbrella" | `location`, `units` |
| 52 | `news` | "what's the news", "headlines", "news about the Ashes", "tech news" | `news.region` (AU), `.count` (5), `.feed` |
| 53 | `stocks` | "how's the ASX today", "how's the market", "what's Apple's share price", "what's bitcoin at" | `stocks.default` (`^AXJO`) |
| 54 | `power` | "lock the computer", "shut down", "restart" (both confirmed first), "sleep in 30 minutes", "cancel the shutdown" | |
| 55 | `sleep` | "sleep", "go to sleep", "put the computer to sleep" | |
| 56 | `display` | "set the brightness to 40", "brighter", "dim the screen", "dark mode", "extend the displays", "second screen only", "night light on" (opens its settings) | |
| 60 | `volume` | "set the volume to 3", "volume 40 percent", "louder", "mute", "unmute", "what's the volume" | |
| 61 | `spotify` | "play some jazz", "play my Discover Weekly", "play So What by Miles Davis", "play the album Kind of Blue" | `spotify.*` ([accounts](accounts.md)) |
| 62 | `media` | "play", "pause", "stop playing music", "turn the music off", "next song", "previous track", "what's playing" | |
| 63 | `read` | "read this" (the selected text), "read this page" (the article in your browser) | |
| 64 | `clipboard` | "read my clipboard", "summarise my clipboard" | |
| 70 | `dice` (plugin) | "roll a die", "roll two dice", "flip a coin" | |
| 75 | `screen` | "take a screenshot", "what's on my screen", "read the error on my screen" | `--vision-model` (qwen2.5vl:7b) |
| 80 | `image` | "draw a cat on a skateboard", "make me a picture of a lighthouse at night" | [`image-*`](#pictures) |
| 84 | `dev` | "run the build", "run the tests", "git status", "what's failing in CI", "open the repo in VS Code" | `dev.repo`, `.build`, `.test`, `.github-repo`, `.repos.<name>` |
| 85 | `windows` | "minimise everything", "show the desktop", "switch to Chrome", "close Notepad" | |
| 86 | `findfile` | "find the file budget", "where is my resume file" | |
| 90 | `open` | "open Explorer", "open my downloads folder", "start Notepad", "go to YouTube", "search for C++ coroutines" | |

Not skills but built in: "stop" / "never mind" stops a reply, "new
conversation" clears the LLM's history, and the [routines](#routines) and
[follow-ups](#follow-ups) below.

Some notes that the table can't hold:

- **Memory and notes differ.** A note goes to a markdown file for you to
  read. Something you ask it to *remember* goes to the LLM with every
  question from then on (in `memory.json` in the state folder, so it lasts
  across restarts), so "where did I park?" or "what am I allergic to?" is
  answered from it. "Remember to ..." is still a reminder, for the timer or
  alarm.

- **Mute** mutes every other program, including ones that start later, but
  never the assistant itself; "unmute" restores exactly what it muted, and
  quitting restores them too.
- **Close** asks the app to close as if you clicked its X, so unsaved work
  still prompts. It never closes the assistant.
- **Dev** works on this repository unless `dev.repo` says otherwise. "git
  status for voice" uses `dev.repos.voice`. CI needs the GitHub CLI signed in
  (`gh auth login`), and the GitHub repo comes from `dev.github-repo` or the
  git remote.
- **Open** only launches from a fixed allowlist, without a shell. The only
  spoken text that can reach a command line is a URL-encoded search query or
  a validated domain name.
- **Display:** brightness works on DDC/CI monitors and laptop panels. Windows
  has no API for night light, so "night light on" opens its settings page.
- **Read aloud** copies the selection with Ctrl+C. "Read this page" fetches the browser's address and
  reads the article's paragraphs. "Computer, stop" stops either.
- **News** uses Google News for `news.region` with no key, or your own RSS
  or Atom feed in `news.feed`. **Stocks** uses Yahoo Finance, also keyless;
  names like "the ASX", "the Dow", "Apple" and "bitcoin" are mapped to their
  symbols, and a bare ticker ("MSFT", "CBA.AX") works too.
- On macOS and Linux the Windows-only desktop skills (media keys, windows,
  display, Wi-Fi, typing, screenshots) say that they only work on Windows.
  System figures, opening things and everything web-based work everywhere.

## Follow-ups

Within five minutes of a skill answering, a short follow-up that starts with
"and", "what about" or "how about" is merged into the last request and tried
on the skills again. The console shows what it became.

```mermaid
flowchart LR
    P["last skill request<br/>'what's the weather in melbourne'"] --> M{"MergeFollowUp"}
    F["follow-up<br/>'and tomorrow?'"] --> M
    M -->|"a day word: replace the old day"| D["'what's the weather in melbourne tomorrow'"]
    M -->|"'in/for/at ...': replace the old place"| L["'what about in Paris?' gives<br/>'what's the weather in paris'"]
    M -->|"over 6 words, or no lead-in"| N["not a follow-up:<br/>routed as a new question"]
    D --> S["skills"]
    L --> S
```

```
You: what's the weather in melbourne
Computer: 17 degrees with overcast skies ...
You: and tomorrow
  (understood as: what's the weather in melbourne tomorrow)
Computer: Light drizzle, high of 15, low of 10 ...
```

## Routines

A routine is one phrase that runs several requests through the skills and
speaks the answers together. Two are built in:

| Say | Runs |
|---|---|
| "good morning", "morning briefing", "brief me" | what time is it, what's the weather today, what's on my calendar today (if a calendar is connected), what's the news |
| "good night" | what's on my calendar tomorrow (if connected), what's the weather tomorrow |

```mermaid
sequenceDiagram
    actor U as You
    participant A as Assistant
    participant K as SkillSet
    participant P as Speech
    U->>A: "Computer, good morning"
    A->>A: RoutineSteps(config, "good morning")
    loop each step
        A->>K: Handle("what time is it")
        K-->>A: "It's 7:02 AM."
    end
    Note over A: steps no skill answers are skipped
    A->>P: "Good morning. It's 7:02 AM. 17 degrees ... Here are the headlines ..."
```

Add your own, or replace the built-in ones, under `routines` in
`hey-computer.json`. Each step is anything you could say after the wake
word, including your own `actions.json` phrases:

```json
"routines": {
  "good morning": ["what time is it", "what's the weather today", "how's the asx today", "what's the news"],
  "start work":   ["focus for 50 minutes", "open the repo in vs code", "what's failing in ci"],
  "movie time":   ["activate movie night", "set the volume to 6", "turn on dark mode"]
}
```

## Focus sessions

```mermaid
stateDiagram-v2
    [*] --> Off
    Off --> Focusing: "focus for 25 minutes" / "start a pomodoro"
    Focusing --> Break: time's up (announced)
    Break --> Off: break over (announced)
    Focusing --> Off: "stop focusing"
    Break --> Off: "stop focusing"
    note right of Focusing
        other apps muted (focus.mute)
        notifications paused (focus.pause-notifications)
    end note
```

Sound and notifications come back when the focus time ends, before the
break starts, and "how long is left" works in either phase. The lengths default to `focus.minutes` (25) and
`focus.break` (5).

## Shutting down safely

"Shut down" and "restart" never act on one sentence. A mishearing could
lose your work, so they ask first:

```mermaid
sequenceDiagram
    actor U as You
    participant P as PowerSkill
    U->>P: "Computer, shut down"
    P-->>U: "Shut down the computer? Say yes to confirm."
    alt "Computer, yes" within 30 seconds
        U->>P: "yes"
        P->>P: ShutDown(restart=false)
    else "no"
        P-->>U: "Okay, I won't shut down."
    else anything else, or 30 s pass
        P-->>P: the question lapses
    end
```

"Shut down in an hour" asks the same question, then warns a minute before
("Say cancel the shutdown to stop it"). "Sleep in 30 minutes" needs no yes,
since sleeping loses nothing. "Cancel the shutdown" stops either.

## Translation and foreign voices

"How do you say thank you in Japanese" asks the local model for the
translation and its romanisation, and the reply carries it as
`[[ja:ありがとうございます|arigato gozaimasu]]`. The console shows
"ありがとうございます (arigato gozaimasu)", and the speech engine says that
part in a voice for the language, downloaded the first time it's needed
(French in `fr_FR-siwis-medium`, for example).

There are default Piper voices for 20 languages: Arabic, Catalan, Chinese,
Czech, Danish, Dutch, Finnish, French, German, Greek, Italian, Norwegian,
Polish, Portuguese, Russian, Spanish, Swedish, Turkish, Ukrainian and
Vietnamese. Piper has no Japanese or Korean voice, so for those (and any
other language without one) the romanised text is said in the usual voice.
Add or override a voice, or turn one off:

```json
"voices": {"ja": "ja_JP-hi_fi_captain-medium", "fr": "none"}
```

## Pictures

"Computer, draw a fox in the snow" makes the picture locally and for free,
saves it to `~/Pictures/HeyComputer/` (named by date and subject), opens it,
and says "Here's your picture of a fox in the snow" when it's done. You can
carry on talking while it draws; it makes one picture at a time.

```mermaid
flowchart LR
    S["ImageSkill<br/>(worker thread)"] --> B{"--image-backend"}
    B -->|"auto: server answers?"| A["AUTOMATIC1111 / Forge<br/>POST /sdapi/v1/txt2img<br/>at --image-url"]
    B -->|"auto: no server, or sdcpp"| SD["stable-diffusion.cpp sd-cli<br/>SD-Turbo q8_0 GGUF, 1 step"]
    SD -.->|first use| GH["latest GitHub release<br/>vulkan build, cpu fallback"]
    SD -.->|first use| HF["huggingface.co<br/>Green-Sky/SD-Turbo-GGUF (2 GB)"]
    A --> PNG["~/Pictures/HeyComputer/<br/>2026-11-28_181502-a-fox-in-the-snow.png"]
    SD --> PNG
```

- **Default: [stable-diffusion.cpp](https://github.com/leejet/stable-diffusion.cpp).**
  On first use the app fetches the latest release and the SD-Turbo model into
  the model store, saying so while it downloads. SD-Turbo needs one sampling
  step, so a 512×512 picture takes a few seconds on a GPU and well under a
  minute on a CPU. On Windows it tries the Vulkan build and falls back to the
  CPU build; `--image-build cuda12` (or `cpu`, `rocm`) picks one. Each run's
  output goes to `last-run.log` next to `sd-cli`, and its last lines are copied
  into the app's log when it fails. A build that fails is skipped until the
  next start.
- **AUTOMATIC1111, Forge or SD.Next:** if one is running at `--image-url`
  (started with `--api`), `auto` uses it with whatever checkpoint it has
  loaded. `--image-backend sdcpp` or `a1111` forces one.
- Any SD 1.x/2.x/SDXL checkpoint works with sd.cpp:
  `--image-model D:\models\juggernaut.safetensors --image-steps 25`.

| Option (or settings key) | Default |
|---|---|
| `--image-backend` | `auto` |
| `--image-url` | `http://127.0.0.1:7860` |
| `--image-model` | SD-Turbo q8_0 GGUF from Hugging Face |
| `--image-build` | `auto` |
| `--image-steps`, `--image-size` | `1`, `512` |
| `--image-dir` | `~/Pictures/HeyComputer` |
| `--no-open-image` (`"open-image": false`) | pictures open when ready |

## Turning skills on and off

```json
"disable-skills": ["open", "dictation"]
```

or `--skills timer,clock,weather` to enable only those, `--disable-skills
open`, and `--no-skills` to send everything to the LLM. Names are the
second column above. A skill whose account isn't set up stays on and says
what's missing when asked ("Spotify isn't set up. Add your Spotify app keys
to hey-computer.json, then run hey-computer --login spotify.").

## Adding a skill

**Built in.** Add one file under `src/skills/` (and its header under
`include/skills/` if tests need it). It implements `ISkill` and registers
itself; nothing else needs editing, and CMake picks up new files on the next
configure.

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

`SkillContext` hands a skill the `Config`, an HTTP fetcher (`fetch` for
GETs, `web` for any method and headers) and a clock. Desktop skills take
`SystemDesktop()`. The tests replace each of these with a fake. Read your own settings with
`Setting(c.config, "joke.style", "dad")`, `SettingInt`, `SettingFlag` or
`SettingList`, and they come from a `"joke": {...}` object in
`hey-computer.json` with no parsing code (see
[configuration.md](configuration.md#skill-settings)).

```mermaid
sequenceDiagram
    participant R as SkillRegistry
    participant M as main
    participant S as SkillSet
    participant K as JokeSkill
    Note over R: static init: HC_REGISTER_SKILL adds a SkillInfo
    M->>R: All()
    loop each enabled SkillInfo
        M->>K: make(SkillContext)
        M->>S: Add(skill, priority)
    end
    M->>S: Add(plugins, their priorities)
    S->>K: Handle(request), in priority order
```

**As a plugin.** Build a DLL or shared object against the C header; see
[plugins.md](plugins.md).
