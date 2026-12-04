# The web page

A React page that uses the assistant as its backend: type or dictate a
question, see the reply, and watch what you say to the PC appear live.

```powershell
./web.ps1            # build the page and the assistant, start it, open http://127.0.0.1:8766/
./web.ps1 -Voice     # the same, and keep listening on the microphone
./web.ps1 -Dev       # work on the page: Vite with hot reload on :5173
./web.ps1 --remote   # and use it from your phone (see "From your phone")
```

`b.ps1` (so also `r.ps1` and `bt.ps1`) rebuilds the page too whenever
`web/` has changed, and `hey-computer` warns at start-up if the page it
serves is older than `web/src`. `web.ps1` needs Node.js 18 or later for the page (`winget install
OpenJS.NodeJS.LTS`). It runs `npm ci` and `npm run build` only when `web/`
changed, builds the assistant with `b.ps1`, starts `hey-computer`, waits for it
to answer and opens your browser. Ctrl+C stops it. Anything it doesn't
recognise goes to `hey-computer`: `./web.ps1 --llm anthropic --model MODEL_ID`, `./web.ps1 -Port 9000`.

- [What the page does](#what-the-page-does)
- [Voice and the page together](#voice-and-the-page-together)
- [How it fits together](#how-it-fits-together)
- [The API](#the-api)
- [Security](#security)
- [From your phone](#from-your-phone)
- [Working on the page](#working-on-the-page)

## What the page does

- **Ask:** type and press Enter, click an example, or use the mic button,
  which uses the browser's own speech recognition (Chrome and Edge).
- **Live transcript:** every question and reply shows up as it happens,
  whether it was asked on the page, typed at the console (`--text`) or said
  aloud. Timers and other announcements appear too. An LLM reply appears
  word by word as it's written.
- **Speak replies on the PC:** off by default, so the page is quiet. Turn it
  on and the PC says each reply. *Stop talking* (or Esc) interrupts it.
- **New conversation** clears the LLM's history, as saying it would.
- **Mute the mic** (when the PC is listening) stops it hearing anything
  until you unmute; the tray icon's menu does the same.
- **Skills** lists every skill in the order they are asked. Search it, and
  click one to put its first phrase in the box.
- **Health** shows whether Ollama is up and which models it has loaded,
  whether the voice detector is on and how many noises it has ignored, and
  how long each recent reply took: whisper, the answer (a skill's reply or
  the LLM's first words), the first sound, and the end. The console logs the
  same line after every reply.
- **Phone** (on the PC only) shows the QR code and link for your phone
  with `--remote`, or how to turn it on. "On the PC" means opened at
  127.0.0.1 or localhost, or at one of the PC's own network addresses; the
  server tells the page which (`onThisPc` in `/api/status`).
- **Speak replies on this phone:** shown when the page is opened from
  another device; reads replies out with that device's own voice.
- **Sounds** (on the PC only) lists the last things the microphone picked
  up, kept on this PC: play one, see what it made of it, and mark it
  *Right*, *You missed that* or *Not for you* to keep it as an audio test of
  your own ([testing.md](testing.md#audio-regression-tests)).
- **Train** (on the PC only, with the microphone on) walks you through a
  dozen lines to say, then shows what it got right and suggests settings
  for your voice and room ([training mode](testing.md#training-mode)).
- Light and dark themes (follows the system until you pick one), and it
  works at phone width.

A question asked on the page is routed exactly like a spoken one: a leading
wake word is ignored, then routines, skills, the skill router or tidy-up model, and the LLM.
The page shows a reply as text; the PC says it only when asked to.

## Voice and the page together

`./web.ps1` starts `hey-computer --web-only`: no microphone, no console, only
the page. That's safe to run beside a copy of `hey-computer` that's already
listening (from autostart, say), but that copy's conversation won't show on
the page.

To see what you say aloud on the page, run the page on the listening copy:
`./web.ps1 -Voice`, or add `"serve": true` to `hey-computer.json` so the
voice assistant always serves it. Then open http://127.0.0.1:8766/.

| Option | Default | Effect |
|---|---|---|
| `serve` | off | Serve the page alongside voice or `--text` mode |
| `web-only` | off | Serve only the page: no microphone or console |
| `web-port` | `8766` | Its port (`0` picks a free one) |
| `web-host` | `127.0.0.1` | Its address. Anything but loopback lets your network use the assistant, and your `actions.json` commands, with no sign-in |
| `web-root` | `web/dist` | Where the built page is |

## How it fits together

```mermaid
flowchart LR
    subgraph Browser
        P["React page<br/>(web/src)"]
    end
    subgraph hey-computer
        W["WebServer<br/>cpp-httplib, 127.0.0.1:8766"]
        A["Assistant"]
        S["Skills"]
        L["LLM<br/>(DeepSeek or Anthropic)"]
        T["Speech<br/>(Piper)"]
        M["Microphone loop<br/>(with -Voice)"]
    end
    P -- "POST /api/ask" --> W
    W -- "Ask(text)" --> A
    A --> S
    A --> L
    W -. "speak: true" .-> T
    M -- "what you said" --> A
    A -- "events: you, reply,<br/>announce, state" --> W
    W -- "GET /api/events<br/>(Server-Sent Events)" --> P
```

The assistant reports everything that happens as events (a question, how it
was understood, a reply, an announcement, thinking or speaking). The web
server keeps the last 300 and streams new ones to every open page, so the
page's transcript is the same whether a question came from the page, the
console or the microphone.

```mermaid
sequenceDiagram
    participant P as Page
    participant W as WebServer
    participant A as Assistant
    P->>W: GET /api/history
    W-->>P: events so far (ids 1..n)
    P->>W: GET /api/events?after=n
    Note over P,W: kept open, and a reconnect resumes with Last-Event-ID
    P->>W: POST /api/ask {"text": "what time is it"}
    W->>A: Ask
    A-->>W: event: you "what time is it"
    W-->>P: id n+1
    A-->>W: event: reply "It's 2:05 PM." (skill)
    W-->>P: id n+3
    W-->>P: {"kind": "skill", "text": "It's 2:05 PM."}
```

Requests from the page and the microphone can arrive at once; the assistant
answers one at a time. Speech the page asks for runs on its own thread, so a
request never waits for the PC to finish talking.

## The API

All JSON. POST bodies must be sent as `application/json`.

| Request | Answer |
|---|---|
| `GET /api/status` | `name`, `wakeWords`, `llm`, `model`, `refine`, `refineModel`, `voice`, `mode` (`voice`, `text` or `web`), `skills` (a count) |
| `GET /api/skills` | `[{name, description, priority, enabled, origin}]`, in the order they are asked |
| `GET /api/health` | `uptimeS`, `listening`, `voiceDetector`, `skippedNoise`, `ollama {url, reachable, loaded}`, `recent` (the last 20 replies' timings: `heardMs`, `answerMs`, `speakingMs`, `totalMs`, -1 for a stage that didn't happen) |
| `GET /api/history` | The recent events, oldest first |
| `GET /api/events` | The same, live, as Server-Sent Events. `?after=ID` or `Last-Event-ID` resumes after an event |
| `POST /api/ask` `{"text", "speak"}` | `{kind, text, who, understoodAs, ms}`; `kind` is `skill`, `llm`, `stop`, `reset` or `error` |
| `POST /api/say` `{"text"}` | Says the text on the PC |
| `POST /api/stop` | Stops talking |
| `POST /api/mute` `{"muted"}` | Stops (or starts) listening to the microphone; timers still go off |
| `GET /api/models` | The chat models, picture models and personas to pick from, and the current ones |
| `POST /api/models` `{"chat"}`, `{"image"}`, `{"persona"}` | Switches now and saves it to `hey-computer.json` (see [models.md](models.md)) |
| `POST /api/reset` | Starts a new conversation |
| `GET /api/remote` | `{enabled, links}`: the phone links with `--remote` (only answers on the PC itself) |
| `GET /api/utterances` | `{enabled, dir, casesDir, items}`: what it heard recently, newest first (PC only) |
| `GET /api/utterances/NAME.wav` | One of them (PC only) |
| `POST /api/utterances/keep` `{"name", "questions"}` | Keep it as a local audio test; `[]` = it shouldn't wake (PC only) |
| `GET /api/train`, `POST /api/train` `{"on"}` | The training lines; start or stop training (PC only) |
| `POST /api/train/tune` `{"clips"}` | Score a session, keep its clips as tests, suggest settings (PC only) |
| `POST /api/train/apply` `{"changes"}` | Write those settings to `hey-computer.json` (PC only; only `silero-threshold`, `question-silence-ms` and `wake-word`) |

An event is `{id, type, text, source, who, time}`:

| `type` | `text` | `source` |
|---|---|---|
| `you` | the question | `voice`, `text` or `web` |
| `understood` | the tidied-up or merged request | |
| `partial` | an LLM reply so far, while it is still being written; each one replaces the last, and the `reply` replaces them | `llm` |
| `reply` | the answer, as shown | `skill`, `llm`, `reset` or `error` |
| `announce` | a timer, a reminder, a finished picture | |
| `stopped` | | |
| `state` | `thinking`, `speaking` or `ready` | |
| `muted` | `on` or `off`: the microphone was muted or unmuted (page or tray) | |

```bash
curl -s -X POST http://127.0.0.1:8766/api/ask \
     -H 'Content-Type: application/json' -d '{"text": "what time is it"}'
```

## Security

The API can do anything you can ask the assistant to do, including your
`actions.json` commands, so it only answers this PC:

- It listens on 127.0.0.1 unless you set `web-host`.
- A request carrying an `Origin` must come from the page itself (or the Vite
  dev server on port 5173), so another web site open in your browser can't
  use it.
- POSTs must be `application/json`, which a plain cross-site form can't send
  and a script can't send without a preflight that's never answered.
- On loopback, the `Host` must be 127.0.0.1, localhost or [::1], so a site
  that points its own name at 127.0.0.1 (DNS rebinding) is refused too.

With `--remote` it also listens on your network, and anything that isn't
this PC by one of its own names must carry a secret token:

- The token is 128 random bits, made once and kept in `remote.json` in the
  state dir (or set with `--remote-token`). Delete that file to make a new
  one; old links then stop working.
- The link's `?token=` is turned into an `HttpOnly`, `SameSite=Strict`
  cookie, and the page takes it out of the address bar. A `Bearer` header
  works too, for scripts.
- Without the token, the page and the API answer 401.
- With it, an `Origin` must still be the page's own address.
- `/api/remote`, which shows the token, only answers on the PC itself, as
  do the recordings and training (`/api/utterances`, `/api/train`): a phone
  with the token can ask questions, but can't listen to what the PC heard.

It's plain HTTP on your Wi-Fi, so anyone who can watch that network could
read the token. Use it at home, not on a shared network.

## From your phone

Start with `--remote` (or `"remote": true` in hey-computer.json; it turns on
`serve` too). The console prints a link per network address, and the PC's
page shows it as a QR code under **Phone** (a header button on the PC). Scan it with your phone on the
same Wi-Fi; after that the phone just needs `http://PC-ADDRESS:8766/`.

On the phone, **Speak replies on this phone** reads replies out in the
phone's own voice; **Speak replies on the PC** also works, so you can talk
to the PC from the next room.

Browsers only allow the microphone button on `https://` pages (or on the
PC's own localhost), so on plain `http://` use the keyboard's dictation key
instead, which works everywhere. For the page's own mic button, put it
behind HTTPS, for example with Tailscale on both devices:

```powershell
tailscale serve --bg 8766
```

and open `https://YOUR-PC.YOUR-TAILNET.ts.net/?token=...` (the token from
the PC's link). A proxy counts as "not this PC", so it needs the token too.

## Working on the page

```
web/
  index.html          the shell
  vite.config.ts      dev server on :5173, /api passed to hey-computer
  src/
    main.tsx          mounts <App/>
    App.tsx           the page: header, transcript, composer, skills panel
    api.ts            typed client for the API above, and the event stream
    dictation.ts      the browser's speech recognition, for the mic button
    styles.css        light and dark themes as CSS variables
```

`./web.ps1 -Dev` starts the assistant in the background and Vite in front of
it; edits reload the page at once. By hand: `hey-computer --web-only` in one
terminal, `npm run dev` in `web/` in another. `HC_WEB_PORT` tells Vite
another backend port. `npm run build` type-checks and writes `web/dist`,
which `hey-computer` serves. React 18.3, TypeScript 5.6 and Vite 5.4 are
pinned, and `package-lock.json` is committed.

The C++ side is `include/WebServer.hpp` and `src/WebServer.cpp`, with tests
in `tests/WebServerTests.cpp` that drive it over real HTTP.
