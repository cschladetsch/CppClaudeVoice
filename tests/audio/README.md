# Audio regression tests

Recordings of real speech, played through the real listening loop (energy
segmenter, Silero voice detection, whisper `tiny.en` for the wake word and
`base.en` for the question), with every skill off and a fake LLM that just
writes down what it was asked. Each case says which questions should come
out, so a change to the wake word matcher, the silence timings or the voice
detector that breaks real speech fails a test.

They need the whisper models in the shared model folder (`~/.models/whisper`,
which `hey-computer --download-only` fills); without them every case is
skipped, which is what happens in CI.

```powershell
./b.ps1
bin/hc_audio_tests                       # every case
bin/hc_audio_tests --gtest_filter='*tv*' # some of them
```

## Adding a case

1. Record yourself. The easiest way is to let the app keep what it hears:
   `bin/hey-computer --save-utterances tests/audio/new -v`, then talk to it.
   Each utterance is saved as a 16 kHz WAV, named by time. Any WAV, MP3 or
   FLAC works, though, from any recorder.
2. Move the ones worth keeping into `tests/audio/` with a name that says
   what they are (`wake-weather-melbourne.wav`, `tv-news-no-wake.wav`).
3. Add a case to `cases.json`:

```json
{ "file": "wake-weather-melbourne.wav", "questions": ["what's the weather in Melbourne"] },
{ "file": "tv-news-no-wake.wav", "questions": [] },
{ "file": "jarvis.wav", "args": ["--wake-word", "jarvis"], "questions": ["lights off"], "max-wer": 0.3 }
```

| Field | Meaning |
|---|---|
| `file` | The recording, relative to this folder |
| `questions` | What should reach the LLM, in order; `[]` means it must not wake |
| `args` | Command-line options for this case (wake word, silence timings, `--no-silero`) |
| `max-wer` | Word error rate allowed per question, default `0.25` (punctuation and case never count) |
