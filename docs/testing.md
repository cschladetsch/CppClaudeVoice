# Tests, CI and releases

- [Running the tests](#running-the-tests)
- [Audio regression tests](#audio-regression-tests)
- [CI](#ci)
- [Releases](#releases)

## Running the tests

```powershell
./bt.ps1                          # build, then every GoogleTest suite through CTest
./bt.ps1 -SkipBuild -Filter 'Web*' # just some tests, from the existing build
bin/hc_tests --gtest_filter='Timer*'
```

`bt.ps1` only builds and tests. Options for the app itself (`--text`,
`--save-utterances DIR`, `--remote`, ...) go to `./r.ps1`, which builds and
then runs it, or straight to `bin/hey-computer`.

`hc_tests` (343 tests) runs offline in a few seconds: the desktop, the web,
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
skips everything in CI and runs on your PC:

```powershell
bin/hey-computer --save-utterances D:\wavs -v   # talk to it; each utterance becomes a WAV
bin/hc_audio_tests                              # after adding cases
```

[tests/audio/README.md](../tests/audio/README.md) explains how to add a case.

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
