import { useEffect, useMemo, useRef, useState } from "react";
import { recordings, type AssistantEvent, type Expect, type TrainingClip, type TuneResult, type Utterance } from "./api";

const clock = (iso: string) => iso.slice(11, 19);

/** What became of a clip, in a few words. */
function outcome(u: Utterance): string {
  if (u.voice === false) return "no voice: ignored";
  if (!u.woke) return u.heard ? `not for me: "${u.heard}"` : "not for me";
  return u.question ? `"${u.question}"` : "wake word only";
}

/** The last things the microphone picked up: play them, and turn any into a test. */
export function SoundsPanel({ events }: { events: AssistantEvent[] }) {
  const [data, setData] = useState<Awaited<ReturnType<typeof recordings.list>> | null>(null);
  const [err, setErr] = useState<string | null>(null);
  const [editing, setEditing] = useState<string | null>(null);
  const [text, setText] = useState("");
  const [saved, setSaved] = useState<string | null>(null);
  // Refresh whenever a new clip is kept.
  const clips = useMemo(() => events.filter((e) => e.type === "utterance").length, [events]);
  useEffect(() => {
    recordings
      .list()
      .then((d) => (setData(d), setErr(null)))
      .catch((e) => setErr(e instanceof Error ? e.message : String(e)));
  }, [clips, saved]);

  const keep = async (u: Utterance, questions: string[]) => {
    try {
      await recordings.keep(u.name, questions);
      setSaved(u.name);
      setEditing(null);
    } catch (e) {
      setErr(e instanceof Error ? e.message : String(e));
    }
  };

  if (err) return <aside className="skills sounds">{err}</aside>;
  if (!data) return <aside className="skills sounds">Loading…</aside>;
  if (!data.enabled)
    return (
      <aside className="skills sounds">
        <p className="hint">
          Nothing is being kept. Recent sounds are kept only while it's listening on the microphone, and not with{" "}
          <code>--keep-utterances 0</code>.
        </p>
      </aside>
    );
  return (
    <aside className="skills sounds" aria-label="Recent sounds">
      <p className="hint">
        The last {data.items.length} things the microphone picked up, kept only on this PC. Mark one right or wrong to keep
        it as a test of your own (in <code>{data.casesDir}</code>, outside the repo); <code>bt.ps1</code> runs them.
      </p>
      {data.items.length === 0 && <p className="none">Nothing heard yet.</p>}
      <ul className="clips">
        {data.items.map((u) => (
          <li key={u.name} className={u.kept ? "kept" : ""}>
            <div className="clip-head">
              <span className="when">{clock(u.time)}</span>
              <span className="len">{u.seconds.toFixed(1)} s</span>
              <span className="what">{outcome(u)}</span>
              {u.kept && <span className="tag">test</span>}
            </div>
            <audio controls preload="none" src={recordings.wav(u.name)} />
            {editing === u.name ? (
              <form
                className="label"
                onSubmit={(e) => {
                  e.preventDefault();
                  void keep(u, text.trim() ? [text.trim()] : []);
                }}
              >
                <input value={text} onChange={(e) => setText(e.target.value)} placeholder="what you asked, without the wake word" autoFocus />
                <button type="submit" className="ghost small">Keep</button>
                <button type="button" className="ghost small" onClick={() => setEditing(null)}>Cancel</button>
              </form>
            ) : (
              <div className="label">
                <button className="ghost small" onClick={() => void keep(u, u.woke && u.question ? [u.question] : [])} title="It got this right: keep it as a test">
                  Right
                </button>
                <button
                  className="ghost small"
                  onClick={() => {
                    setText(u.question || u.heard);
                    setEditing(u.name);
                  }}
                  title="It missed you or misheard: say what it should have heard"
                >
                  You missed that
                </button>
                <button className="ghost small" onClick={() => void keep(u, [])} title="It shouldn't have woken">
                  Not for you
                </button>
              </div>
            )}
          </li>
        ))}
      </ul>
    </aside>
  );
}

const SAY: Record<Expect, string> = {
  wake: "Just the wake word",
  command: "The wake word and a question",
  ignore: "Something that isn't for it (no wake word)",
};

/** A guided session: say each line, then see how it did and what to change. */
export function TrainPanel({ events }: { events: AssistantEvent[] }) {
  const [info, setInfo] = useState<Awaited<ReturnType<typeof recordings.training>> | null>(null);
  const [err, setErr] = useState<string | null>(null);
  const [step, setStep] = useState(-1); // -1: not started; prompts.length: done
  const [clips, setClips] = useState<TrainingClip[]>([]);
  const [result, setResult] = useState<TuneResult | null>(null);
  const [applied, setApplied] = useState<string | null>(null);
  const since = useRef(0); // only events after the prompt was shown count

  useEffect(() => {
    recordings.training().then(setInfo).catch((e) => setErr(e instanceof Error ? e.message : String(e)));
    return () => {
      void recordings.train(false).catch(() => {});
    };
  }, []);

  const prompts = info?.prompts ?? [];
  const lastId = events.length ? events[events.length - 1].id : 0;

  const finish = async (all: TrainingClip[]) => {
    try {
      await recordings.train(false);
      setResult(await recordings.tune(all));
    } catch (e) {
      setErr(e instanceof Error ? e.message : String(e));
    }
  };

  // The answer to the current prompt.
  useEffect(() => {
    if (step < 0 || step >= prompts.length) return;
    const e = events.find((x) => x.type === "trained" && x.id > since.current);
    if (!e) return;
    since.current = e.id;
    const clip: TrainingClip = { ...prompts[step], record: JSON.parse(e.text) };
    const all = [...clips, clip];
    setClips(all);
    setStep(step + 1);
    if (step + 1 >= prompts.length) void finish(all);
  }, [events, step]); // eslint-disable-line react-hooks/exhaustive-deps

  const start = async () => {
    setErr(null);
    setResult(null);
    setApplied(null);
    setClips([]);
    try {
      await recordings.train(true);
      since.current = lastId;
      setStep(0);
    } catch (e) {
      setErr(e instanceof Error ? e.message : String(e));
    }
  };
  const skip = () => {
    since.current = lastId;
    if (step + 1 >= prompts.length) {
      setStep(prompts.length);
      void finish(clips);
    } else setStep(step + 1);
  };
  const stop = async () => {
    await recordings.train(false).catch(() => {});
    setStep(-1);
  };

  if (!info) return <aside className="skills train">{err ?? "Loading…"}</aside>;
  const last = clips[clips.length - 1];
  return (
    <aside className="skills train" aria-label="Training">
      {err && <p className="bad">{err}</p>}
      {!info.available && (
        <p className="hint">
          Training needs the microphone: start it with <code>./web.ps1 -Voice</code> (or <code>hey-computer --serve</code>).
        </p>
      )}
      {info.available && step < 0 && (
        <>
          <p className="hint">
            Say {prompts.length} short lines to the PC, the way you normally would. It won't act on any of them. Each one is
            kept as a test of your own, on this PC only, and at the end it suggests settings for your voice and room.
          </p>
          <button onClick={() => void start()}>Start training</button>
        </>
      )}
      {step >= 0 && step < prompts.length && (
        <div className="prompt">
          <p className="hint">
            {step + 1} of {prompts.length}: {SAY[prompts[step].expect]}
          </p>
          <p className="say">{prompts[step].text}</p>
          <p className="hint">Listening…</p>
          {last && (
            <p className="hint">
              Last one: {last.record.woke ? (last.record.question ? `"${last.record.question}"` : "woke") : "didn't wake"}
            </p>
          )}
          <button className="ghost small" onClick={skip}>Skip</button>
          <button className="ghost small" onClick={() => void stop()}>Stop</button>
        </div>
      )}
      {result && (
        <div className="result">
          <p className="score">
            Right {result.tuning.right} of {result.tuning.total}
          </p>
          <ul className="checks">
            {clips.map((c, i) => (
              <li key={c.record.name || i} className={result.results[i]?.right ? "ok" : "bad"}>
                {c.text}
                <span className="desc">
                  {c.record.woke ? (c.record.question ? `heard "${c.record.question}"` : "woke") : `didn't wake${c.record.heard ? `: "${c.record.heard}"` : ""}`}
                </span>
              </li>
            ))}
          </ul>
          {result.tuning.notes.map((n) => (
            <p key={n}>{n}</p>
          ))}
          {Object.keys(result.tuning.changes).length > 0 &&
            (applied ? (
              <p className="hint">Saved to {applied}. Restart Hey Computer to use them.</p>
            ) : (
              <button
                onClick={() =>
                  void recordings
                    .apply(result.tuning.changes)
                    .then((r) => setApplied(r.file))
                    .catch((e) => setErr(e instanceof Error ? e.message : String(e)))
                }
              >
                Save these settings ({Object.entries(result.tuning.changes)
                  .map(([k, v]) => `${k}: ${JSON.stringify(v)}`)
                  .join(", ")})
              </button>
            ))}
          <p className="hint">
            The clips are now tests in <code>{result.casesDir}</code>; <code>bt.ps1</code> runs them.
          </p>
          <button className="ghost small" onClick={() => void start()}>Train again</button>
        </div>
      )}
    </aside>
  );
}
