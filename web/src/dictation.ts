// The browser's own speech recognition (Chrome and Edge), for the mic button.
// Typed here because TypeScript's DOM library doesn't include it yet.

interface RecognitionResult {
  readonly isFinal: boolean;
  readonly 0: { readonly transcript: string };
}
interface RecognitionEvent {
  readonly resultIndex: number;
  readonly results: { readonly length: number; readonly [i: number]: RecognitionResult };
}
interface Recognition {
  lang: string;
  interimResults: boolean;
  continuous: boolean;
  onresult: ((e: RecognitionEvent) => void) | null;
  onend: (() => void) | null;
  onerror: ((e: { error: string }) => void) | null;
  start(): void;
  stop(): void;
}
type RecognitionCtor = new () => Recognition;

const Ctor: RecognitionCtor | undefined =
  (window as unknown as { SpeechRecognition?: RecognitionCtor }).SpeechRecognition ??
  (window as unknown as { webkitSpeechRecognition?: RecognitionCtor }).webkitSpeechRecognition;

export const dictationSupported = Ctor !== undefined;

/** Listens once; calls onText with the words so far, then onDone with the final words. */
export function dictate(
  onText: (text: string) => void,
  onDone: (text: string, error?: string) => void,
): () => void {
  if (!Ctor) {
    onDone("", "This browser has no speech recognition. Try Chrome or Edge.");
    return () => {};
  }
  const r = new Ctor();
  r.lang = navigator.language || "en-US";
  r.interimResults = true;
  r.continuous = false;
  let finalText = "";
  let error: string | undefined;
  r.onresult = (e) => {
    let interim = "";
    for (let i = e.resultIndex; i < e.results.length; ++i) {
      const res = e.results[i];
      if (res.isFinal) finalText += res[0].transcript;
      else interim += res[0].transcript;
    }
    onText((finalText + interim).trim());
  };
  r.onerror = (e) => {
    if (e.error !== "no-speech" && e.error !== "aborted") {
      error = e.error === "not-allowed" ? "The microphone was blocked for this page." : `Speech recognition: ${e.error}`;
    }
  };
  r.onend = () => onDone(finalText.trim(), error);
  r.start();
  return () => r.stop();
}
