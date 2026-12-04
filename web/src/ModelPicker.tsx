import { useCallback, useEffect, useState } from "react";
import { api, type Models } from "./api";

/** "huihui_ai/qwen3-abliterated:8b" -> "qwen3-abliterated:8b"; A1111 titles lose their hash. */
function label(name: string): string {
  return name.replace(/^.*\//, "").replace(/\s*\[[0-9a-f]+\]$/i, "");
}

/**
 * The chat model, the picture model and the persona, switchable while the
 * assistant runs. A change applies from the next question or picture and is
 * saved to hey-computer.json.
 */
export function ModelPicker({ onChanged, onError }: { onChanged: () => void; onError: (e: string) => void }) {
  const [models, setModels] = useState<Models | null>(null);
  const [busy, setBusy] = useState(false);

  const refresh = useCallback(() => {
    api
      .models()
      .then(setModels)
      .catch(() => setModels(null)); // an older build without /api/models: no lists
  }, []);
  useEffect(() => {
    refresh();
  }, [refresh]);

  const use = async (change: { chat?: string; image?: string; persona?: string; input?: string }) => {
    setBusy(true);
    try {
      setModels(await api.useModels(change));
      onChanged();
    } catch (e) {
      onError(e instanceof Error ? e.message : String(e));
    } finally {
      setBusy(false);
    }
  };

  if (!models) return null;
  const image = models.image.options.includes(models.image.current) ? models.image.current : models.image.shown;
  const imageOptions = models.image.options.includes(image) ? models.image.options : [image, ...models.image.options];

  return (
    <div className="models" aria-busy={busy}>
      <label title={models.chat.error ?? "The model that answers questions"}>
        <span>Chat</span>
        <select
          value={models.chat.current}
          disabled={busy}
          onFocus={refresh}
          onChange={(e) => void use({ chat: e.target.value })}
        >
          {models.chat.options.map((m) => (
            <option key={m} value={m}>
              {label(m)}
            </option>
          ))}
        </select>
      </label>
      {models.input && (
        <label
          title={
            models.input.error ??
            "The second model: it tidies what you said (mishearings, um, loose commands) before the chat model sees it"
          }
        >
          <span>Input</span>
          <select
            value={models.input.enabled ? models.input.current : "off"}
            disabled={busy}
            onFocus={refresh}
            onChange={(e) => void use({ input: e.target.value })}
          >
            <option value="off">off</option>
            {models.input.options.map((m) => (
              <option key={m} value={m}>
                {label(m)}
              </option>
            ))}
          </select>
        </label>
      )}
      <label title={models.image.error ?? "The model that draws pictures"}>
        <span>Pictures</span>
        <select value={image} disabled={busy} onFocus={refresh} onChange={(e) => void use({ image: e.target.value })}>
          {imageOptions.map((m) => (
            <option key={m} value={m}>
              {label(m)}
            </option>
          ))}
        </select>
      </label>
      <label
        title={
          models.persona.locked ? "Set by --system or --system-file" : "The system prompt: adult is frank and uncensored"
        }
      >
        <span>Persona</span>
        <select
          value={models.persona.current}
          disabled={busy || models.persona.locked}
          onChange={(e) => void use({ persona: e.target.value })}
        >
          {models.persona.options.map((p) => (
            <option key={p} value={p}>
              {p}
            </option>
          ))}
        </select>
      </label>
    </div>
  );
}
