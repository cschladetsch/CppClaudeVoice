// The hey-computer --serve API (see include/WebServer.hpp).

export interface Status {
  name: string;
  wakeWords: string[];
  llm: string;
  model: string;
  refine: boolean;
  refineModel: string;
  voice: string;
  mode: "voice" | "text" | "web";
  muted: boolean;
  skills: number;
}

export interface Skill {
  name: string;
  description: string;
  priority: number;
  enabled: boolean;
  origin: string;
}

/** Something that happened, by voice, console or this page. */
export interface AssistantEvent {
  id: number;
  type: "you" | "understood" | "partial" | "reply" | "announce" | "stopped" | "state" | "muted";
  text: string; // state: thinking/speaking/ready; partial: the reply so far
  source: string; // you: voice/text/web; reply: skill/llm/reset/error
  who: string;
  time: number;
}

export interface Timing {
  at: number;
  request: string;
  route: string;
  heardMs: number; // -1: didn't happen (typed, not spoken)
  answerMs: number;
  speakingMs: number;
  totalMs: number;
}

export interface Health {
  uptimeS: number;
  mode: string;
  listening: boolean;
  voiceDetector: boolean;
  skippedNoise: number;
  ollama: { url: string; reachable: boolean; loaded: string[]; error?: string };
  recent: Timing[];
}

export interface AskResult {
  kind: "skill" | "llm" | "stop" | "reset" | "error";
  text: string;
  who: string;
  understoodAs: string;
  ms: number;
}

async function call<T>(path: string, init?: RequestInit): Promise<T> {
  const res = await fetch(path, init);
  const body = await res.json().catch(() => ({}));
  if (!res.ok) throw new Error(body.error ?? `${res.status} ${res.statusText}`);
  return body as T;
}

const post = <T>(path: string, body: unknown = {}) =>
  call<T>(path, { method: "POST", headers: { "Content-Type": "application/json" }, body: JSON.stringify(body) });

export const api = {
  status: () => call<Status>("/api/status"),
  skills: () => call<Skill[]>("/api/skills"),
  history: () => call<AssistantEvent[]>("/api/history"),
  health: () => call<Health>("/api/health"),
  ask: (text: string, speak: boolean) => post<AskResult>("/api/ask", { text, speak }),
  say: (text: string) => post<{ ok: boolean }>("/api/say", { text }),
  stop: () => post<{ ok: boolean }>("/api/stop"),
  reset: () => post<{ ok: boolean }>("/api/reset"),
  mute: (muted: boolean) => post<{ muted: boolean }>("/api/mute", { muted }),
  /** The phone links (--remote). Only answers on the PC itself. */
  remote: () => call<{ enabled: boolean; links: string[] }>("/api/remote"),
};

/** True when this page was opened on the PC itself rather than from a phone. */
export const onThisPc = ["127.0.0.1", "localhost", "[::1]"].includes(window.location.hostname);

/**
 * Live events after `after`. EventSource reconnects by itself and sends
 * Last-Event-ID, so nothing is missed across a dropped connection.
 */
export function subscribe(
  after: number,
  onEvent: (e: AssistantEvent) => void,
  onOpenChange: (open: boolean) => void,
): () => void {
  const source = new EventSource(`/api/events?after=${after}`);
  source.onopen = () => onOpenChange(true);
  source.onerror = () => onOpenChange(false);
  source.onmessage = (m) => {
    try {
      onEvent(JSON.parse(m.data) as AssistantEvent);
    } catch {
      /* a malformed event: skip it */
    }
  };
  return () => source.close();
}
