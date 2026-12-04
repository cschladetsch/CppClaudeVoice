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

## Your own cases (they stay on your PC)

You don't need to edit anything here to test with your own voice. The web
page's **Sounds** panel turns anything it recently heard into a case, and
the **Train** panel records a whole set; both go to `audio-tests` in the
state dir (`%LOCALAPPDATA%\HeyComputer\audio-tests`), outside the repo, and
`hc_audio_tests` runs them after these (as `mine_...`). See
[docs/testing.md](../../docs/testing.md#audio-regression-tests).

## Adding a case to the repo

Only for recordings that are fine to share (the one here is a public
domain speech):

1. Record it: any WAV, MP3 or FLAC. `--save-utterances DIR` keeps
   everything the app hears in DIR.
2. Put it in `tests/audio/` with a name that says what it is
   (`tv-news-no-wake.wav`).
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
