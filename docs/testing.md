# Tests, CI and releases

- [Running the tests](#running-the-tests)
- [Audio regression tests](#audio-regression-tests)
- [Training mode](#training-mode)
- [CI](#ci)
- [Releases](#releases)

## Running the tests

```powershell
./bt.ps1                          # build, then every GoogleTest suite through CTest
./bt.ps1 -SkipBuild -Filter 'Web*' # just some tests, from the existing build
bin/hc_tests --gtest_filter='Timer*'
```

`bt.ps1` only builds and tests. Options for the app itself (`--text`,
`--keep-utterances N`, `--remote`, ...) go to `./r.ps1`, which builds and
then runs it, or straight to `bin/hey-computer`.

`hc_tests` (361 tests) runs offline in a few seconds: the desktop, the web,
the clock and the LLM are faked, the web page's API is tested over real HTTP
on a free loopback port, LLM streaming against a local NDJSON server, and
the plugin loader against the real dice plugin.

A sanitizer build catches memory and undefined-behaviour bugs (Linux or
macOS, Clang):

```bash
cmake --preset clang -B build/asan -DHC_SANITIZE=address,undefined
cmake --build build/asan && ctest --test-dir build/asan
```

## Audio regression tests

`hc_audio_tests` plays real recordings through the real listening loop
(segmenter, Silero, whisper for the wake word and the question) and checks
which questions come out. It needs the whisper models in `~/.models`, so it
skips everything in CI and runs on your PC, as part of `bt.ps1`.

Your recordings never leave your PC and never go in the repo:

1. While it listens, it keeps the last 50 things the microphone picked up
   (`--keep-utterances`, `0` for none) in the state dir's `utterances`
   folder, each a WAV with a `.json` saying what it made of it.
2. The web page's **Sounds** panel (on the PC only) lists them: play one,
   then press **Right**, **You missed that** (and type what you said) or
   **Not for you**.
3. That copies it to `audio-tests` in the state dir
   (`%LOCALAPPDATA%\HeyComputer\audio-tests`) and adds a case to the
   `cases.json` there, with the wake word and listening settings it was
   recorded under.
4. `bt.ps1` (or `bin/hc_audio_tests`) runs the repo's cases in
   `tests/audio` and then yours, named `mine_...`. `HC_AUDIO_CASES=DIR`
   points at another folder of your own.

So a change that breaks how it hears *you* fails a test on your PC.
[tests/audio/README.md](../tests/audio/README.md) has the case format.

## Training mode

The web page's **Train** panel (on the PC, with the microphone on:
`./web.ps1 -Voice`) runs a two-minute session: it shows a line, you say it,
and it shows the next. There are a dozen: the wake word alone (normally,
quietly, from across the room), the wake word with a question (one with a
pause in the middle), and a few lines that aren't for it. While training it
acts on nothing.

At the end it shows what it got right, keeps every clip as one of your
audio tests (expecting what you were asked to say), and suggests settings:

| If | It suggests |
|---|---|
| The voice detector missed you | A lower `silero-threshold`, but still above the loudest noise it has recently ignored |
| It stopped listening before you'd finished | A longer `question-silence-ms` (400 ms more) |
| Whisper heard your wake word as something else ("come pewter") | Adding that to `wake-word`, unless one of the "not for you" lines would have matched it |
| It woke when it shouldn't have | Nothing automatic: a longer or rarer wake word |

**Save these settings** writes them into `hey-computer.json` (keeping the
rest); restart it to use them. Run it again afterwards to see the
difference.

## CI

Every push to master and every pull request runs
[.github/workflows/ci.yml](../.github/workflows/ci.yml):

| Job | Does |
|---|---|
| Linux (clang 19) | Build with warnings as errors, run `hc_tests` |
| Linux (ASan + UBSan) | The same with `HC_SANITIZE=address,undefined` |
| Windows (clang-cl) | Parse every `.ps1`, build with the MSVC STL, run `hc_tests` |
| Web page (tsc + vite) | Type-check and build `web/` |

A newer push to master cancels the run still going for the one before, so
"cancelled" on an older commit is normal.

## Releases

[.github/workflows/release.yml](../.github/workflows/release.yml) builds a
Windows x64 and a Linux x64 zip: `hey-computer`, the plugins, the built web
page, the example settings and (on Windows) the C++ runtime DLLs. Models
aren't included; they download on first run.

```powershell
git tag v0.2.0
git push origin v0.2.0          # builds both and publishes a GitHub release
```

Running the workflow by hand (Actions, Release, Run workflow) builds the
zips as artifacts without publishing. `./install.ps1 -Prebuilt` installs
the newest published release instead of building.
