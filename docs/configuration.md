# Configuration

Two files in the repository root (next to `bin/`) hold your own settings.
Both are gitignored, so nothing personal is committed:

| File | Holds | Start from |
|---|---|---|
| `hey-computer.json` | every command-line option, plus each skill's settings and account keys | [`hey-computer.example.json`](../hey-computer.example.json) |
| `actions.json` | your own phrases, each running a PowerShell command | [`actions.example.json`](../actions.example.json) |

`--config FILE` and `--actions FILE` point at other copies. A copy left in
your home folder by an older version still works, with a warning to move it.

- [How settings are read](#how-settings-are-read)
- [Options reference](#options-reference)
- [Skill settings](#skill-settings)
- [Routines and voices](#routines-and-voices)
- [Your own actions: `actions.json`](#your-own-actions-actionsjson)

## How settings are read

```mermaid
flowchart LR
    D["built-in defaults"] --> F["hey-computer.json<br/>(repo root, or --config)"]
    F -->|"each key becomes an option:<br/>'voice': 'x' becomes --voice x<br/>lists repeat it, true/false are switches<br/>objects become --set a.b=v"| A["option list"]
    C["command line"] -->|"parsed last, so it wins"| A
    A --> P["ParseArgs"]
    P --> Cfg["Config<br/>typed fields + settings map"]
    Cfg --> Skills["skills read Setting(config, 'focus.minutes')"]
```

- Keys are the long options without the dashes: `"ollama-model":
  "deepseek-r1:14b"` is `--ollama-model deepseek-r1:14b`.
- A list repeats the option: `"wake-word": ["computer", "ok jarvis"]`.
- `true` turns a switch on; `false` turns on its `no-` form where there is
  one (`"chime": false` is `--no-chime`, `"refine": false` is `--no-refine`).
- An object is a skill's own settings, flattened to dotted keys:
  `"focus": {"minutes": 50}` is `--set focus.minutes=50`, and nested objects
  nest further (`"dev": {"repos": {"voice": "C:\\code\\voice"}}` is
  `dev.repos.voice`). A list inside an object is joined with `|`.
- Keys that start with `_` are comments and skipped.
- An empty string counts as unset, so the example file's blanks are harmless.

```json
{
  "wake-word": ["computer"],
  "voice": "en_GB-jenny_dioco-medium",
  "voice-speed": 0.95,
  "persona": "default",
  "location": "Melbourne",
  "disable-skills": ["dictation"],
  "focus": {"minutes": 50, "break": 10},
  "home-assistant": {"url": "http://homeassistant.local:8123", "token": "eyJ..."}
}
```

## Options reference

`hey-computer --help` prints all of them. Each works on the command line or as
a `hey-computer.json` key. On the command line they go to `bin/hey-computer`
or `./r.ps1` (which builds first); `b.ps1` and `bt.ps1` only build and test.

**Language model**

| Option | Default | Effect |
|---|---|---|
| `llm` | `deepseek` | `deepseek` (local, Ollama) or `anthropic` (needs `ANTHROPIC_API_KEY`) |
| `persona` | `default` | `adult`: frank, uncensored, swearing allowed, for adults who opt in. Also set by the page's Persona list and "use the adult persona" ([models.md](models.md)) |
| `system`, `system-file` | | Replace the system prompt entirely |
| `conversation-timeout` | `10` | Idle minutes before the conversation starts afresh |
| `history-turns` | `20` | Earlier exchanges (skill answers included) sent with each question; `0` = all |
| `ollama-model` | `deepseek-r1:8b` | Any pulled Ollama model |
| `ollama-url` | `http://127.0.0.1:11434` | Ollama on another machine |
| `ollama-ctx` | `8192` | Context window in tokens |
| `think` | off | Let deepseek-r1 reason first: better on hard questions, slower to start |
| `model` | none | Anthropic only, and required with it: the model ID to use |
| `effort`, `max-tokens` | `low`, `16000` | Anthropic only |
| `fallbacks` | off | Anthropic only: ask for server-side refusal fallbacks (on models that support them) |
| `refine` / `no-refine` | on | The input model: a second LLM every request passes through before the chat model, tidying mis-heard or loose requests ([how](architecture.md#tidying-up-what-it-heard)). Also the page's Input list ([models.md](models.md)) |
| `skill-router` / `no-skill-router` | on | Let that model pick the skills itself with tool calls, when it can (`"refine-model": "qwen2.5:3b"` can; deepseek-r1 can't) ([how](architecture.md#routing-with-tool-calls)) |
| `refine-model` | the `ollama-model` | A smaller, faster model for that, e.g. `qwen2.5:3b` |

**Wake word, listening and skills**

| Option | Default | Effect |
|---|---|---|
| `wake-word` | `computer` | One to three words, matched by sound; a list for several |
| `acks` | "Yes?", "I'm listening.", ... | Replies to a bare wake word (`none` = chime only) |
| `chime` / `no-chime` | on | Rising chime on wake, falling on timeout |
| `ready` / `no-ready` | `I am ready` | Said aloud once startup finishes and it starts listening (`false` or `""` = silent) |
| `silence-ms` | `800` | Silence that ends the wake phrase |
| `question-silence-ms` | `1500` | Silence that ends a question (raise it if you get cut off) |
| `command-timeout` | `8` | Seconds to wait for a question after a bare wake word |
| `follow-up` / `no-follow-up` | on | After a reply, keep listening without the wake word ("and tomorrow?"); "thanks" or silence ends it |
| `follow-up-seconds` | `10` | How long it keeps listening after a reply |
| `tray` / `no-tray` | on (Windows) | A dot in the notification area: green listening, grey muted; right-click to mute, open the web page or quit |
| `barge-in` / `no-barge-in` | on | "Computer, stop" while it talks |
| `echo-cancel` / `no-echo-cancel` | on (Windows) | Cancel what the PC plays out of the microphone |
| `device`, `list-devices` | default mic | Pick a microphone (turns echo cancellation off) |
| `vad-threshold` | adaptive | Fixed RMS speech threshold for a noisy room, e.g. `0.02` |
| `silero` / `no-silero` | on | Check each burst of sound for a voice (Silero VAD) before whisper hears it ([how](architecture.md#audio-in)) |
| `silero-threshold` | `0.5` | Silero speech probability that counts as a voice; lower it if quiet speech is missed |
| `wake-model`, `stt-model` | `tiny.en`, `base.en` | Whisper models; `small.en` is more accurate |
| `threads` | auto | Whisper threads |
| `skills`, `disable-skills`, `no-skills` | all on | Choose skills ([names](skills.md#every-skill)) |
| `plugins` | `bin/plugins` | Plugin directory |
| `actions` | `actions.json` in the repo root | Your own phrases |
| `location`, `units` | from your IP, `auto` | Weather home (`"Sydney"` or `"-33.87,151.21"`), `metric`/`imperial` |
| `notes-file` | `~/Documents/HeyComputer/notes.md` | Where notes go |
| `state-dir` | `%LOCALAPPDATA%\HeyComputer` (`~/.local/state/hey-computer` elsewhere) | Where timers, alarms and remembered facts are kept, so they survive a restart. One missed while the app was off goes off when it starts again, unless it's over 12 hours old |
| `keep-utterances` | `50` | Keep the last N things it heard as WAVs in the state dir's `utterances` folder, for the web page's Sounds and Train panels and your own [audio tests](testing.md#audio-regression-tests). They never leave this PC; `0` keeps none |
| `vision-model` | `qwen2.5vl:7b` | Ollama model for "what's on my screen" |
| `image-*`, `open-image` | | [Pictures](skills.md#pictures) |

**Web page** ([web.md](web.md))

| Option | Default | Effect |
|---|---|---|
| `serve` | off | Serve the web page alongside voice or `--text` mode |
| `web-only` | off | Serve only the page: no microphone or console (what `./web.ps1` runs) |
| `web-port` | `8766` | Its port (`0` picks a free one) |
| `web-host` | `127.0.0.1` | Its address; anything but loopback lets your network use the assistant with no sign-in (use `remote` instead) |
| `remote` | off | Use the page from a phone on your network, with a secret link (QR code under Phone on the PC's page). Turns on `serve` |
| `remote-token` | made once, kept in the state dir | The secret the phone's link carries |
| `web-root` | `web/dist` | Where the built page is |

**Speech**

| Option | Default | Effect |
|---|---|---|
| `tts` | `piper` | `piper`, `espeak` (robotic but tiny) or `none` (print only) |
| `voice` | `en_GB-jenny_dioco-medium` | Any [Piper voice](https://huggingface.co/rhasspy/piper-voices); downloads on first use |
| `voice-speed`, `voice-pitch` | `0.95`, `0.94` | Slower and deeper below 1 |
| `piper-exe` | downloaded | Your own Piper build |
| `espeak-voice` | `en-us+f3` | espeak-ng voice |

**Other (command line only)**

| Option | Effect |
|---|---|
| `--set KEY=VALUE` | One skill setting, as below |
| `--login spotify\|google` | One-time browser sign-in that prints a refresh token ([accounts](accounts.md)) |
| `--text` | Type questions instead of speaking |
| `--listen-file FILE` | Run a recording through the pipeline (with `-v`, shows what was heard) |
| `--save-utterances DIR` | Keep every utterance in DIR instead of the last `keep-utterances` in the state dir |
| `--echo-test` | Measure echo cancellation, then exit |
| `--download-only` | Fetch all speech models, then exit |
| `--model-home DIR` | Model folder (default `DEEPSEEK_MODEL_HOME`, else `~/.models`, shared with your other AI projects) |
| `--list-skills` | List skills and plugins, then exit |
| `-v` | Debug logs |

## Skill settings

Each object in `hey-computer.json` belongs to one skill. All are optional
unless the skill needs an account; [accounts.md](accounts.md) says where each
key comes from.

| Object | Keys (default) |
|---|---|
| `focus` | `minutes` (25), `break` (5), `mute` (true), `pause-notifications` (true) |
| `news` | `region` (AU), `count` (5), `feed` (an RSS or Atom URL instead of Google News) |
| `stocks` | `default` (`^AXJO`: the symbol "how's the market" means) |
| `dev` | `repo` (this repo), `build`, `test`, `github-repo` (from the git remote), `repos: {name: path}` |
| `home-assistant` | `url`, `token` |
| `calendar` | `ics-url`: one link or a list |
| `google` | `client-id`, `client-secret`, `refresh-token` (Calendar and Gmail) |
| `spotify` | `client-id`, `client-secret`, `refresh-token` |
| `voices` | `<language code>`: a Piper voice, or `none` |
| `routines` | `<phrase>`: a list of requests |

In your own skill, read them with `Setting(config, "news.region", "AU")`,
`SettingInt`, `SettingFlag`, `SettingList` (splits on `|`) or
`SettingsUnder(config, "routines")` for every key under a prefix.

## Routines and voices

```json
"routines": {
  "good morning": ["what time is it", "what's the weather today", "what's the news"],
  "start work":   ["focus for 50 minutes", "open the repo in vs code"]
},
"voices": {"ja": "none", "fr": "fr_FR-upmc-medium"}
```

A routine with the same name as a built-in one replaces it. See
[skills.md](skills.md#routines).

## Your own actions: `actions.json`

Map any phrase to any PowerShell command. Your phrases are checked before
the built-in skills, so you can override them. The file is re-read whenever
it changes; a broken edit is logged and the last good version stays in use.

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
| `command` | PowerShell, run as `powershell.exe -NoProfile -ExecutionPolicy Bypass -Command <command>` (`pwsh` on Linux and macOS). |
| `say` | Spoken after launching (default "Done."); `{text}` is substituted. |
| `console` | `true` opens a PowerShell window that stays open, for output you want to read. Default: hidden. |

```mermaid
sequenceDiagram
    actor U as You
    participant C as CustomActionSkill
    participant P as powershell.exe
    U->>C: "play lo-fi beats on youtube"
    C->>C: match "play {text} on youtube", text = "lo-fi beats"
    C->>P: -Command "<your command>" with HEY_TEXT=lo-fi beats in its environment
    C-->>U: "Searching YouTube for lo-fi beats."
```

These commands run as you, so treat the file like a script. Captured speech
is passed only as `$env:HEY_TEXT`, never pasted into the command, so a
mis-heard phrase cannot inject code. Quote it in your command as data.
