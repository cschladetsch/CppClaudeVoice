import { useCallback, useEffect, useMemo, useRef, useState } from "react";
import qrcode from "qrcode-generator";
import { api, onThisPc, subscribe, type AssistantEvent, type Health, type Skill, type Status } from "./api";
import { dictate, dictationSupported } from "./dictation";
import { ModelPicker } from "./ModelPicker";
import { SoundsPanel, TrainPanel } from "./Recordings";

const EXAMPLES = [
  "What time is it?",
  "What's the weather tomorrow?",
  "Set a timer for 5 minutes",
  "What's playing?",
  "Convert 10 miles to km",
  "Tell me a joke",
];

// Per-browser conveniences only; the page works without them.
function load<T>(key: string, fallback: T): T {
  try {
    const v = localStorage.getItem(key);
    return v === null ? fallback : (JSON.parse(v) as T);
  } catch {
    return fallback;
  }
}
function save(key: string, value: unknown) {
  try {
    localStorage.setItem(key, JSON.stringify(value));
  } catch {
    /* private window */
  }
}

type Theme = "auto" | "light" | "dark";

/** The first phrase of a skill's description: `play, pause, "stop the music"` -> "play". */
function firstPhrase(description: string): string {
  const quoted = description.match(/"([^"]+)"/);
  const first = description.split(/[,;(]/)[0].trim();
  return (first.length > 2 ? first : quoted?.[1] ?? first).replace(/"/g, "");
}

function time(ms: number) {
  return new Date(ms).toLocaleTimeString([], { hour: "numeric", minute: "2-digit" });
}

export function App() {
  const [status, setStatus] = useState<Status | null>(null);
  const [skills, setSkills] = useState<Skill[]>([]);
  const [events, setEvents] = useState<AssistantEvent[]>([]);
  const [connected, setConnected] = useState(false);
  const [backendDown, setBackendDown] = useState(false);
  const [input, setInput] = useState("");
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState<string | null>(null);
  const [speak, setSpeak] = useState<boolean>(() => load("hc.speak", false));
  // On a phone: read replies out with the phone's own voice.
  const [speakHere, setSpeakHere] = useState<boolean>(() => !onThisPc && load("hc.speakHere", true));
  const [theme, setTheme] = useState<Theme>(() => load("hc.theme", "auto"));
  const [listening, setListening] = useState(false);
  const [panel, setPanel] = useState<"none" | "skills" | "health" | "sounds" | "train" | "phone">("none");
  const showSkills = panel === "skills";
  const stopDictation = useRef<(() => void) | null>(null);
  const inputRef = useRef<HTMLTextAreaElement>(null);
  const endRef = useRef<HTMLDivElement>(null);
  const localId = useRef(-1);

  useEffect(() => {
    save("hc.speak", speak);
  }, [speak]);
  useEffect(() => {
    if (!onThisPc) save("hc.speakHere", speakHere);
  }, [speakHere]);
  // Opened from the PC's link: the server has set its cookie, so take the
  // token out of the address bar (and out of any bookmark or shared link).
  useEffect(() => {
    const url = new URL(window.location.href);
    if (url.searchParams.has("token")) {
      url.searchParams.delete("token");
      window.history.replaceState(null, "", url.pathname + url.search + url.hash);
    }
  }, []);
  useEffect(() => {
    save("hc.theme", theme);
    if (theme === "auto") document.documentElement.removeAttribute("data-theme");
    else document.documentElement.setAttribute("data-theme", theme);
  }, [theme]);

  const addEvent = useCallback((e: AssistantEvent) => {
    setEvents((prev) => {
      if (e.id > 0 && prev.some((p) => p.id === e.id)) return prev;
      // A streaming reply: each "partial" holds the whole reply so far and
      // replaces the last one; the finished "reply" replaces them all.
      const kept = e.type === "partial" || e.type === "reply" ? prev.filter((p) => p.type !== "partial") : prev;
      return [...kept, e].slice(-500);
    });
  }, []);

  // Status, skills and history once; then live events from the last one we saw.
  useEffect(() => {
    let close: (() => void) | undefined;
    let cancelled = false;
    (async () => {
      try {
        const [s, k, h] = await Promise.all([api.status(), api.skills(), api.history()]);
        if (cancelled) return;
        setStatus(s);
        setSkills(k);
        setEvents(h);
        setBackendDown(false);
        const last = h.length ? h[h.length - 1].id : 0;
        close = subscribe(last, addEvent, setConnected);
      } catch {
        if (!cancelled) setBackendDown(true);
      }
    })();
    return () => {
      cancelled = true;
      close?.();
    };
  }, [addEvent]);

  // Muted from here, the tray or at start-up: the latest "state" event says so.
  const [mutedLocal, setMuted] = useState<boolean | null>(null);
  const muted = useMemo(() => {
    for (let i = events.length - 1; i >= 0; --i) {
      if (events[i].type === "muted") return events[i].text === "on";
    }
    return mutedLocal ?? status?.muted ?? false;
  }, [events, mutedLocal, status]);

  const state = useMemo(() => {
    for (let i = events.length - 1; i >= 0; --i) if (events[i].type === "state") return events[i].text;
    return "ready";
  }, [events]);

  // The server knows best (the page may be open on the PC at its network
  // address); until it says, go by the address in the browser.
  const pc = status?.onThisPc ?? onThisPc;

  const transcript = useMemo(() => events.filter((e) => !["state", "muted", "utterance", "trained"].includes(e.type)), [events]);

  // Braces matter: newer browsers return a promise from scrollIntoView, and
  // React would call whatever an effect returns as its cleanup.
  useEffect(() => {
    endRef.current?.scrollIntoView({ behavior: "smooth", block: "end" });
  }, [transcript.length, busy]);

  const send = useCallback(
    async (text: string) => {
      const q = text.trim();
      if (!q || busy) return;
      setInput("");
      setError(null);
      setBusy(true);
      try {
        const r = await api.ask(q, speak);
        if (speakHere && !pc && r.text) sayHere(r.text);
        if (!connected) {
          // No live stream: show the exchange from the reply itself.
          const now = Date.now();
          addEvent({ id: localId.current--, type: "you", text: q, source: "web", who: "", time: now });
          if (r.text) addEvent({ id: localId.current--, type: "reply", text: r.text, source: r.kind, who: r.who, time: now });
        }
      } catch (e) {
        setError(e instanceof Error ? e.message : String(e));
        setInput(q);
      } finally {
        setBusy(false);
        inputRef.current?.focus();
      }
    },
    [busy, speak, speakHere, pc, connected, addEvent],
  );

  const toggleMic = () => {
    if (listening) {
      stopDictation.current?.();
      return;
    }
    setError(null);
    setListening(true);
    stopDictation.current = dictate(
      (t) => setInput(t),
      (t, err) => {
        setListening(false);
        stopDictation.current = null;
        if (err) setError(err);
        if (t) void send(t);
      },
    );
  };

  const action = async (f: () => Promise<unknown>) => {
    setError(null);
    try {
      await f();
    } catch (e) {
      setError(e instanceof Error ? e.message : String(e));
    }
  };

  useEffect(() => {
    const onKey = (e: KeyboardEvent) => {
      if (e.key === "Escape") void api.stop().catch(() => {});
    };
    window.addEventListener("keydown", onKey);
    return () => window.removeEventListener("keydown", onKey);
  }, []);

  const name = status ? status.name.replace(/^\w/, (c) => c.toUpperCase()) : "Computer";

  return (
    <div className="app">
      <header className="top">
        <div className="brand">
          <span className={`orb ${state}`} aria-hidden />
          <div>
            <h1>Hey {name}</h1>
            <p className="sub">
              {status ? (
                <>
                  {status.llm} · {status.model}
                  {status.mode !== "web" && <> · also listening by {status.mode}</>}
                </>
              ) : backendDown ? (
                "not connected"
              ) : (
                "connecting…"
              )}
            </p>
          </div>
        </div>
        {status && (
          <ModelPicker
            onChanged={() => void api.status().then(setStatus).catch(() => {})}
            onError={(e) => setError(e)}
          />
        )}
        <div className="top-actions">
          <span className={`pill ${connected ? "ok" : "off"}`} title={connected ? "Live updates on" : "Live updates off"}>
            {connected ? "live" : "offline"}
          </span>
          <button className="ghost" onClick={() => setPanel((p) => (p === "skills" ? "none" : "skills"))} aria-expanded={showSkills}>
            Skills{status ? ` (${skills.filter((s) => s.enabled).length})` : ""}
          </button>
          <button
            className="ghost"
            onClick={() => setPanel((p) => (p === "health" ? "none" : "health"))}
            aria-expanded={panel === "health"}
          >
            Health
          </button>
          {pc && (
            <>
              <button
                className="ghost"
                onClick={() => setPanel((p) => (p === "phone" ? "none" : "phone"))}
                aria-expanded={panel === "phone"}
                title="Use this page from your phone: a QR code to scan"
              >
                Phone
              </button>
              <button
                className="ghost"
                onClick={() => setPanel((p) => (p === "sounds" ? "none" : "sounds"))}
                aria-expanded={panel === "sounds"}
                title="The last things the microphone heard, kept on this PC"
              >
                Sounds
              </button>
              <button
                className="ghost"
                onClick={() => setPanel((p) => (p === "train" ? "none" : "train"))}
                aria-expanded={panel === "train"}
                title="Teach it your voice and room"
              >
                Train
              </button>
            </>
          )}
          <button
            className="ghost"
            title="Theme: follow the system, light or dark"
            aria-label={`Theme: ${theme}`}
            onClick={() => setTheme(theme === "auto" ? "light" : theme === "light" ? "dark" : "auto")}
          >
            {theme === "dark" ? "Dark" : theme === "light" ? "Light" : "Auto"}
          </button>
        </div>
      </header>

      <div className={`body ${panel !== "none" ? "with-skills" : ""}`}>
        <main className="chat" aria-live="polite">
          {backendDown && (
            <div className="banner">
              Can't reach the assistant. Start it with <code>./web.ps1</code> (or <code>hey-computer --serve</code>), then
              reload this page.
            </div>
          )}
          {transcript.length === 0 && !backendDown && (
            <div className="empty">
              <p className="hello">Ask anything, by typing{dictationSupported ? ", the mic button" : ""} or by saying "{name}, …" to the PC.</p>
              <div className="chips">
                {EXAMPLES.map((x) => (
                  <button key={x} className="chip" onClick={() => void send(x)}>
                    {x}
                  </button>
                ))}
              </div>
            </div>
          )}
          {transcript.map((e) => (
            <Line key={e.id} e={e} name={name} />
          ))}
          {(busy || state === "thinking") && (
            <div className="row them">
              <div className="bubble thinking" aria-label="Thinking">
                <span />
                <span />
                <span />
              </div>
            </div>
          )}
          <div ref={endRef} />
        </main>

        {showSkills && <SkillsPanel skills={skills} onPick={(p) => { setInput(p); inputRef.current?.focus(); }} />}
        {panel === "health" && <HealthPanel />}
        {panel === "phone" && <PhonePanel />}
        {panel === "sounds" && <SoundsPanel events={events} />}
        {panel === "train" && <TrainPanel events={events} />}
      </div>

      <footer className="composer">
        {error && (
          <div className="error" role="alert">
            {error}
          </div>
        )}
        <form
          onSubmit={(e) => {
            e.preventDefault();
            void send(input);
          }}
        >
          {dictationSupported && (
            <button
              type="button"
              className={`mic ${listening ? "on" : ""}`}
              onClick={toggleMic}
              aria-label={listening ? "Stop listening" : "Speak your question"}
              title={listening ? "Stop listening" : "Speak your question (in this browser)"}
            >
              <svg viewBox="0 0 24 24" width="20" height="20" aria-hidden>
                <path
                  fill="currentColor"
                  d="M12 15a3 3 0 0 0 3-3V6a3 3 0 1 0-6 0v6a3 3 0 0 0 3 3Zm5-3a5 5 0 0 1-10 0H5a7 7 0 0 0 6 6.92V21h2v-2.08A7 7 0 0 0 19 12h-2Z"
                />
              </svg>
            </button>
          )}
          <textarea
            ref={inputRef}
            rows={1}
            value={input}
            placeholder={listening ? "Listening…" : `Ask ${name}…`}
            onChange={(e) => setInput(e.target.value)}
            onKeyDown={(e) => {
              if (e.key === "Enter" && !e.shiftKey && !e.nativeEvent.isComposing) {
                e.preventDefault();
                void send(input);
              }
            }}
            maxLength={2000}
            autoFocus
            aria-label="Your question"
          />
          <button type="submit" className="send" disabled={!input.trim() || busy}>
            Send
          </button>
        </form>
        <div className="controls">
          <label className="toggle">
            <input type="checkbox" checked={speak} onChange={(e) => setSpeak(e.target.checked)} />
            <span>Speak replies on the PC</span>
          </label>
          {!pc && "speechSynthesis" in window && (
            <label className="toggle">
              <input type="checkbox" checked={speakHere} onChange={(e) => setSpeakHere(e.target.checked)} />
              <span>Speak replies on this phone</span>
            </label>
          )}
          <div className="spacer" />
          <button className="ghost small" onClick={() => void action(api.stop)} disabled={state !== "speaking"} title="Esc">
            Stop talking
          </button>
          {status?.mode === "voice" && (
            <button
              className={`ghost small ${muted ? "on" : ""}`}
              onClick={() => void action(async () => setMuted((await api.mute(!muted)).muted))}
              title="Stop or start listening to the PC's microphone"
            >
              {muted ? "Unmute the mic" : "Mute the mic"}
            </button>
          )}
          <button className="ghost small" onClick={() => void action(api.reset)}>
            New conversation
          </button>
        </div>
      </footer>
    </div>
  );
}

function Line({ e, name }: { e: AssistantEvent; name: string }) {
  switch (e.type) {
    case "you":
      return (
        <div className="row me">
          <div className="bubble">
            {e.text}
            <span className="meta">
              {e.source === "voice" ? "said aloud" : e.source === "text" ? "typed at the PC" : ""} {time(e.time)}
            </span>
          </div>
        </div>
      );
    case "understood":
      return <div className="note">understood as "{e.text}"</div>;
    case "stopped":
      return <div className="note">stopped</div>;
    case "announce":
      return (
        <div className="row them">
          <div className="bubble announce">
            <span className="who">{name}</span>
            {e.text}
            <span className="meta">{time(e.time)}</span>
          </div>
        </div>
      );
    case "partial":
    case "reply":
      return (
        <div className="row them">
          <div className={`bubble ${e.source === "error" ? "bad" : ""}`}>
            <span className="who">
              {e.who || name}
              {e.source === "skill" && <span className="tag">skill</span>}
            </span>
            {e.text}
            {e.type === "partial" ? <span className="caret" aria-hidden="true" /> : <span className="meta">{time(e.time)}</span>}
          </div>
        </div>
      );
    default:
      return null;
  }
}

const ms = (v: number) => (v < 0 ? "–" : v < 1000 ? `${v} ms` : `${(v / 1000).toFixed(1)} s`);

/** Is everything up, and how long does each stage take? Refreshes every 5 s while open. */
function HealthPanel() {
  const [h, setH] = useState<Health | null>(null);
  const [err, setErr] = useState<string | null>(null);
  useEffect(() => {
    let live = true;
    const load = () =>
      api
        .health()
        .then((x) => live && (setH(x), setErr(null)))
        .catch((e) => live && setErr(e instanceof Error ? e.message : String(e)));
    void load();
    const t = window.setInterval(load, 5000);
    return () => {
      live = false;
      window.clearInterval(t);
    };
  }, []);
  if (err) return <aside className="skills health">Can't read health: {err}</aside>;
  if (!h) return <aside className="skills health">Loading…</aside>;
  const recent = [...h.recent].reverse();
  return (
    <aside className="skills health" aria-label="Health">
      <ul className="checks">
        <li className={h.ollama.reachable ? "ok" : "bad"}>
          Ollama {h.ollama.reachable ? "is up" : "is not reachable"}
          <span className="desc">
            {h.ollama.reachable
              ? h.ollama.loaded.length
                ? `loaded: ${h.ollama.loaded.join(", ")}`
                : "no model loaded right now"
              : (h.ollama.error ?? h.ollama.url)}
          </span>
        </li>
        <li className={h.listening ? "ok" : "off"}>
          {h.listening ? "Listening" : "Not listening (web or text only)"}
          {h.listening && (
            <span className="desc">
              voice detector {h.voiceDetector ? `on, ${h.skippedNoise} noises ignored` : "off"}
            </span>
          )}
        </li>
        <li className="ok">
          Up for {Math.floor(h.uptimeS / 3600)} h {Math.floor((h.uptimeS % 3600) / 60)} min
        </li>
      </ul>
      <p className="hint">Recent replies, newest first: whisper, answer, first sound, done.</p>
      {recent.length === 0 ? (
        <p className="none">Nothing spoken yet.</p>
      ) : (
        <table className="timings">
          <tbody>
            {recent.map((t) => (
              <tr key={t.at} title={t.request}>
                <td className="req">
                  {t.request}
                  <span className="tag">{t.route}</span>
                </td>
                <td>{ms(t.heardMs)}</td>
                <td>{ms(t.answerMs)}</td>
                <td>{ms(t.speakingMs)}</td>
                <td>{ms(t.totalMs)}</td>
              </tr>
            ))}
          </tbody>
        </table>
      )}
    </aside>
  );
}

/** Read a reply aloud with this device's own voice (markdown and [[cues]] left out). */
function sayHere(text: string) {
  if (!("speechSynthesis" in window)) return;
  const plain = text
    .replace(/\[\[[^\]]*\]\]/g, "")
    .replace(/```[\s\S]*?```/g, " ")
    .replace(/[*_`#>]+/g, "")
    .replace(/\[([^\]]+)\]\([^)]+\)/g, "$1")
    .trim();
  if (!plain) return;
  window.speechSynthesis.cancel();
  window.speechSynthesis.speak(new SpeechSynthesisUtterance(plain));
}

/** On the PC: the link (and QR code) a phone on the same network opens. */
function PhonePanel() {
  const [r, setR] = useState<{ enabled: boolean; links: string[] } | null>(null);
  const [err, setErr] = useState<string | null>(null);
  useEffect(() => {
    api
      .remote()
      .then(setR)
      .catch((e) => setErr(e instanceof Error ? e.message : String(e)));
  }, []);
  if (err) return <aside className="skills phone">Can't ask the PC for its phone link: {err}</aside>;
  if (!r) return <aside className="skills phone">Loading…</aside>;
  if (!r.enabled) {
    return (
      <aside className="skills phone" aria-label="Phone">
        <p>Phone access is off.</p>
        <p className="hint">
          Restart Hey Computer with <code>--remote</code>, e.g. <code>./r.ps1 -SkipBuild --serve --remote</code> or{" "}
          <code>./web.ps1 -Voice --remote</code>, or put <code>"remote": true</code> in hey-computer.json. Then open this
          panel again for the QR code.
        </p>
      </aside>
    );
  }
  if (r.links.length === 0) {
    return (
      <aside className="skills phone" aria-label="Phone">
        <p>Phone access is on, but this PC has no network address to put in a link. Is it connected to Wi-Fi or Ethernet?</p>
      </aside>
    );
  }
  return (
    <aside className="skills phone" aria-label="Phone">
      <p className="hint">
        On your phone, on the same Wi-Fi, scan this or open the link. Keep it private: it's the key. If Windows asks
        whether to allow Hey Computer on private networks, say yes.
      </p>
      {r.links.map((link) => {
        const qr = qrcode(0, "M");
        qr.addData(link);
        qr.make();
        return (
          <div key={link} className="qr">
            <img src={qr.createDataURL(5, 2)} alt={`QR code for ${link}`} width={qr.getModuleCount() * 5 + 20} />
            <a href={link} className="link">
              {link.replace(/token=.*/, "token=…")}
            </a>
          </div>
        );
      })}
    </aside>
  );
}

function SkillsPanel({ skills, onPick }: { skills: Skill[]; onPick: (phrase: string) => void }) {
  const [q, setQ] = useState("");
  const shown = skills.filter(
    (s) => !q || s.name.toLowerCase().includes(q.toLowerCase()) || s.description.toLowerCase().includes(q.toLowerCase()),
  );
  return (
    <aside className="skills" aria-label="Skills">
      <input className="search" placeholder="Find a skill…" value={q} onChange={(e) => setQ(e.target.value)} />
      <p className="hint">Asked in this order; the first that understands answers. Click one to try it.</p>
      <ul>
        {shown.map((s) => (
          <li key={`${s.origin}:${s.name}`} className={s.enabled ? "" : "disabled"}>
            <button onClick={() => onPick(firstPhrase(s.description))} disabled={!s.enabled}>
              <span className="name">
                {s.name}
                {s.origin !== "built-in" && <span className="tag">{s.origin}</span>}
                {!s.enabled && <span className="tag">off</span>}
              </span>
              <span className="desc">{s.description}</span>
            </button>
          </li>
        ))}
        {shown.length === 0 && <li className="none">No skill matches "{q}".</li>}
      </ul>
    </aside>
  );
}
