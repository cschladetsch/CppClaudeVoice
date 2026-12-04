#include "Config.hpp"

#include "Paths.hpp"
#include "WakeWord.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdlib>
#include <format>
#include <limits>
#include <functional>
#include <fstream>
#include <map>
#include <sstream>
#include <set>
#include <nlohmann/json.hpp>
#include <ranges>

namespace hc {

std::string Usage() {
    return R"(hey-computer - say "Computer", then ask a question or give a command.
Say "Computer, help" to hear what it can do, or "Computer, help with timers" for examples.

Usage: hey-computer [options]

Language model
  --llm BACKEND           deepseek|anthropic (default deepseek)
  --persona NAME          default|adult (frank, uncensored, swearing allowed; for opted-in adults)
  --system TEXT           Replace the system prompt entirely (beats --persona)
  --system-file FILE      Read the system prompt from a text file
  --conversation-timeout M  Minutes of silence before the conversation starts afresh
                          (default 10; "new conversation" does it at once)
  --history-turns N       Earlier exchanges sent with each question, so follow-ups keep
                          their context (default 20; 0 = the whole conversation)

DeepSeek (local, via Ollama - the same server CppLocalLlmCodeAssist uses)
  --ollama-model TAG      Ollama model (default deepseek-r1:8b; run 'ollama pull' first)
  --ollama-url URL        Ollama server (default http://127.0.0.1:11434)
  --ollama-ctx N          Context window in tokens (default 8192)
  --think                 Let deepseek-r1 reason before answering (slower)

Anthropic API (--llm anthropic; needs ANTHROPIC_API_KEY)
  --model ID              Anthropic model ID (required with --llm anthropic)
  --effort LEVEL          low|medium|high|xhigh|max (default low, for snappy replies)
  --max-tokens N          Response token cap (default 16000)
  --fallbacks             Request server-side refusal fallbacks (models that support them)

Wake word and skills
  --config FILE           Options file (default hey-computer.json in the repo root;
                          command line wins)
  --wake-word PHRASE      One to three words (default "computer"); repeat for more,
                          or separate with |: "hey computer|ok jarvis"
  --ready PHRASE          Said aloud once startup finishes (default "I am ready")
  --no-ready              Start silently
  --location PLACE        Weather location: a city or "lat,lon" (default: detect from IP)
  --units UNITS           auto|metric|imperial (default auto: imperial in the US)
  --actions FILE          Custom voice actions (default actions.json in the repo root)
  --no-skills             Send everything to the LLM (no weather, timers, opening apps...)
  --skills A,B            Enable only these skills (see --list-skills)
  --disable-skills A,B    Turn these skills off
  --plugins DIR           Skill plugin directory (default <exe dir>/plugins)
  --list-skills           List built-in skills and plugins, then exit
  --acks "Yes?|Go ahead." Replies to a bare wake word, picked at random ("none" = chime only)
  --no-chime              No chimes on wake and timeout (spoken replies only)

Pictures ("draw a cat on a skateboard")
  --image-backend B       auto|a1111|sdcpp (default auto: an A1111/Forge server at
                          --image-url if one is running, else stable-diffusion.cpp)
  --image-url URL         A1111/Forge server (default http://127.0.0.1:7860)
  --image-model M         sd.cpp model: a file or https URL (default SD-Turbo q8_0 GGUF)
  --image-build B         sd.cpp build: auto|cpu|vulkan|cuda12|rocm (default auto:
                          vulkan, falling back to cpu, on Windows)
  --image-steps N         Sampling steps (default 1, right for SD-Turbo)
  --image-size N          Width and height in pixels (default 512)
  --image-dir DIR         Where pictures are saved (default ~/Pictures/HeyComputer)
  --notes-file FILE       Where "note that ..." goes (default ~/Documents/HeyComputer/notes.md)
  --state-dir DIR         Where timers, alarms and remembered facts are kept between runs
                          (default %LOCALAPPDATA%\HeyComputer, ~/.local/state/hey-computer)
  --vision-model NAME     Ollama vision model for "what's on my screen" (default qwen2.5vl:7b)
  --no-open-image         Don't open pictures when they're ready

Speech recognition (whisper.cpp)
  --wake-model NAME       Whisper model for wake-word spotting (default tiny.en)
  --stt-model NAME        Whisper model for the question (default base.en)
  --threads N             Inference threads (default: auto)
  --vad-threshold X       Fixed RMS speech threshold, e.g. 0.02 (default: adaptive)
  --silence-ms N          Silence that ends the wake phrase (default 800)
  --question-silence-ms N Silence that ends a question, so you can pause mid-sentence
                          (default 1500)
  --command-timeout S     Seconds to wait for a question after a bare wake word (default 8)
  --no-follow-up          Need the wake word for every question. Normally, after a reply it
                          keeps listening, so you can just carry on ("and tomorrow?");
                          "thanks" or silence ends that
  --follow-up-seconds S   How long it keeps listening after a reply (default 10)
  --no-tray               No icon in the Windows notification area (it offers mute, the web
                          page and quit)
  --no-silero             Give every burst of sound to whisper. Normally Silero voice detection
                          (a 1 MB model) skips noise, music without singing and clicks first
  --silero-threshold P    Silero speech probability that counts as voice (default 0.5)
  --no-refine             Act on exactly what whisper heard. Normally a second local model (the
                          input model) tidies it first (mishearings, "um"s, loose commands) when
                          no skill understands it, before the chat model sees it
  --no-skill-router       Don't let that model call skills as tools (it does when it can: qwen3,
                          qwen2.5 and llama3.x can; deepseek-r1 can't, so it rewrites instead)
  --refine-model NAME     Ollama model for that (default: the --ollama-model; a small one such
                          as qwen2.5:3b answers faster)
  --no-barge-in           Don't listen for the wake phrase while talking (it normally
                          stops mid-reply: "Computer, stop")
  --device N              Capture device index (see --list-devices)
  --list-devices          List capture devices and exit
  --no-echo-cancel        Use the raw microphone. On Windows it normally cancels whatever
                          the PC plays through its speakers (replies, music, video)
  --echo-test             Play tones and report how much of them the mic hears, with and
                          without echo cancellation, then exit
  --keep-utterances N     Keep the last N things it heard (default 50; 0 = none) as WAVs in
                          the state dir, with what it made of each. They never leave this PC;
                          the web page's Sounds panel plays them and turns them into tests
  --save-utterances DIR   Keep every one, in DIR, instead
  --listen-file FILE      Listen to a recording (WAV/MP3/FLAC) instead of the microphone,
                          then exit; with -v it shows what each utterance was heard as

Text to speech
  --tts ENGINE            piper|espeak|none (default piper)
  --voice NAME            Piper voice (default en_GB-jenny_dioco-medium; any name from
                          huggingface.co/rhasspy/piper-voices, e.g. en_US-amy-medium)
  --voice-speed X         Speaking pace, 0.5 to 2 (default 0.95; 1 = the voice's own)
  --voice-pitch X         Pitch, 0.7 to 1.3 (default 0.94: a little lower; 1 = natural)
  --piper-exe PATH        Use this piper binary instead of downloading one
  --espeak-voice NAME     espeak-ng voice (default en-us+f3, female)

Skill settings and accounts
  --set KEY=VALUE         A skill setting, e.g. --set focus.minutes=50 (the same as
                          "focus": {"minutes": 50} in hey-computer.json)
  --login SERVICE         spotify|google: sign in once in the browser and print the
                          refresh token to put in hey-computer.json, then exit

Web page (./web.ps1 builds and starts it)
  --serve                 Also serve the web page and its API at http://127.0.0.1:8766
  --web-only              Serve the page with no microphone or console input (implies --serve)
  --web-port N            Port (default 8766)
  --remote                Let your phone (or another PC on your network) use the page: it
                          listens on every address and asks for a secret link, printed at
                          start-up and shown as a QR code under Phone on the web page
  --remote-token TOKEN    The secret in that link (default: made once, kept in --state-dir)
  --web-host HOST         Address to listen on (default 127.0.0.1; anything else lets other
                          machines drive this PC, including your actions.json commands)
  --web-root DIR          The built page (default web/dist in the repo)

Other
  --model-home DIR        Model folder (default DEEPSEEK_MODEL_HOME, else ~/.models,
                          the folder shared with CppLocalLlmCodeAssist and Ollama)
  --download-only         Fetch all models, then exit
  --text                  Type questions on stdin instead of using the microphone
  -v, --verbose           Debug logging
  -h, --help              This text

Environment: ANTHROPIC_API_KEY (for --llm anthropic), DEEPSEEK_MODEL_HOME.
)";
}

namespace {

template <class T>
std::expected<T, std::string> ParseNumber(std::string_view flag, std::string_view text) {
    T value{};
    auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || ptr != text.data() + text.size()) {
        return std::unexpected(std::format("{}: '{}' is not a valid number", flag, text));
    }
    return value;
}

}  // namespace

std::expected<Config, std::string> ParseCommandLine(std::span<const std::string_view> args, Config base) {
    Config cfg = std::move(base);
    std::set<const std::vector<std::string>*> touched;  // lists replaced by this parse

    using Setter = std::function<std::expected<void, std::string>(std::string_view)>;
    auto number = [](auto& field, std::string_view flag) -> Setter {
        return [&field, flag](std::string_view v) -> std::expected<void, std::string> {
            using T = std::remove_reference_t<decltype(field)>;
            auto n = ParseNumber<T>(flag, v);
            if (!n) return std::unexpected(n.error());
            field = *n;
            return {};
        };
    };
    auto text = [](auto& field) -> Setter {
        return [&field](std::string_view v) -> std::expected<void, std::string> {
            field = v;
            return {};
        };
    };
    auto count = [](auto& field, std::string_view flag) -> Setter {
        return [&field, flag](std::string_view v) -> std::expected<void, std::string> {
            using D = std::remove_reference_t<decltype(field)>;
            auto n = ParseNumber<typename D::rep>(flag, v);
            if (!n) return std::unexpected(n.error());
            if (*n <= 0) return std::unexpected(std::format("{} must be positive", flag));
            field = D{*n};
            return {};
        };
    };

    // "a, b,c" -> {"a","b","c"}; appends, so the option can repeat.
    auto list = [&touched](std::vector<std::string>& field, char sep) -> Setter {
        return [&field, sep, &touched](std::string_view v) -> std::expected<void, std::string> {
            if (touched.insert(&field).second) field.clear();
            for (auto part : v | std::views::split(sep)) {
                std::string item{part.begin(), part.end()};
                const auto b = item.find_first_not_of(' ');
                const auto e = item.find_last_not_of(' ');
                if (b == std::string::npos) continue;
                field.push_back(item.substr(b, e - b + 1));
            }
            return {};
        };
    };

    const std::map<std::string_view, Setter> valued{
        {"--llm",
         [&](std::string_view v) -> std::expected<void, std::string> {
             if (v == "deepseek") cfg.llm = LlmBackend::DeepSeek;
             else if (v == "anthropic") cfg.llm = LlmBackend::Anthropic;
             else return std::unexpected(std::format("--llm: unknown backend '{}' (deepseek or anthropic)", v));
             return {};
         }},
        {"--ollama-model", text(cfg.ollamaModel)},
        {"--ollama-url", text(cfg.ollamaUrl)},
        {"--ollama-ctx", number(cfg.ollamaContext, "--ollama-ctx")},
        {"--model", text(cfg.model)},
        {"--effort",
         [&](std::string_view v) -> std::expected<void, std::string> {
             static constexpr std::string_view kLevels[]{"low", "medium", "high", "xhigh", "max"};
             if (std::ranges::find(kLevels, v) == std::end(kLevels)) {
                 return std::unexpected(std::format("--effort: unknown level '{}'", v));
             }
             cfg.effort = v;
             return {};
         }},
        {"--max-tokens", number(cfg.maxTokens, "--max-tokens")},
        {"--system",
         [&](std::string_view v) -> std::expected<void, std::string> {
             cfg.customPrompt = std::string{v};
             return {};
         }},
        {"--system-file",
         [&](std::string_view v) -> std::expected<void, std::string> {
             std::ifstream in(std::filesystem::path{std::string{v}}, std::ios::binary);
             if (!in) return std::unexpected(std::format("--system-file: cannot read '{}'", v));
             std::stringstream text;
             text << in.rdbuf();
             cfg.customPrompt = text.str();
             return {};
         }},
        {"--persona",
         [&](std::string_view v) -> std::expected<void, std::string> {
             if (v != "default" && v != "adult") {
                 return std::unexpected(std::format("--persona: unknown persona '{}' (default or adult)", v));
             }
             cfg.persona = v;
             return {};
         }},
        {"--conversation-timeout", count(cfg.conversationTimeout, "--conversation-timeout")},
        {"--wake-model", text(cfg.wakeModel)},
        {"--wake-word", list(cfg.wakeWords, '|')},
        {"--skills", list(cfg.onlySkills, ',')},
        {"--disable-skills", list(cfg.disabledSkills, ',')},
        {"--acks",
         [&](std::string_view v) -> std::expected<void, std::string> {
             if (v == "none") {
                 cfg.acknowledgements.clear();
                 touched.insert(&cfg.acknowledgements);
                 return {};
             }
             return list(cfg.acknowledgements, '|')(v);
         }},
        {"--config", [](std::string_view) -> std::expected<void, std::string> { return {}; }},  // read by main
        {"--plugins",
         [&](std::string_view v) -> std::expected<void, std::string> {
             cfg.pluginDir = std::filesystem::path{std::string{v}};
             return {};
         }},
        {"--location", text(cfg.location)},
        {"--ready", text(cfg.readyPhrase)},
        {"--units",
         [&](std::string_view v) -> std::expected<void, std::string> {
             if (v == "auto") cfg.units = Units::Auto;
             else if (v == "metric") cfg.units = Units::Metric;
             else if (v == "imperial") cfg.units = Units::Imperial;
             else return std::unexpected(std::format("--units: unknown units '{}' (auto, metric or imperial)", v));
             return {};
         }},
        {"--actions",
         [&](std::string_view v) -> std::expected<void, std::string> {
             cfg.actionsFile = std::filesystem::path{std::string{v}};
             return {};
         }},
        {"--image-backend",
         [&](std::string_view v) -> std::expected<void, std::string> {
             if (v != "auto" && v != "a1111" && v != "sdcpp") {
                 return std::unexpected(std::format("--image-backend: unknown backend '{}' (auto, a1111 or sdcpp)", v));
             }
             cfg.imageBackend = v;
             return {};
         }},
        {"--image-url", text(cfg.imageUrl)},
        {"--image-model", text(cfg.imageModel)},
        {"--image-build", text(cfg.imageBuild)},
        {"--image-steps", number(cfg.imageSteps, "--image-steps")},
        {"--image-size", number(cfg.imageSize, "--image-size")},
        {"--image-dir",
         [&](std::string_view v) -> std::expected<void, std::string> {
             cfg.imageDir = std::filesystem::path{std::string{v}};
             return {};
         }},
        {"--stt-model", text(cfg.sttModel)},
        {"--threads", number(cfg.threads, "--threads")},
        {"--vad-threshold", number(cfg.vadThreshold, "--vad-threshold")},
        {"--silence-ms", count(cfg.silenceHangover, "--silence-ms")},
        {"--question-silence-ms", count(cfg.questionSilence, "--question-silence-ms")},
        {"--keep-utterances", number(cfg.keepUtterances, "--keep-utterances")},
        {"--save-utterances",
         [&](std::string_view v) -> std::expected<void, std::string> {
             cfg.utteranceDir = std::filesystem::path{std::string{v}};
             cfg.keepUtterances = std::numeric_limits<int>::max();
             return {};
         }},
        {"--listen-file",
         [&](std::string_view v) -> std::expected<void, std::string> {
             cfg.listenFile = std::filesystem::path{std::string{v}};
             return {};
         }},
        {"--command-timeout", count(cfg.commandTimeout, "--command-timeout")},
        {"--follow-up-seconds", count(cfg.followUpTimeout, "--follow-up-seconds")},
        {"--history-turns", number(cfg.historyTurns, "--history-turns")},
        {"--device", number(cfg.captureDevice, "--device")},
        {"--tts",
         [&](std::string_view v) -> std::expected<void, std::string> {
             if (v == "piper") cfg.tts = TtsEngine::Piper;
             else if (v == "espeak") cfg.tts = TtsEngine::Espeak;
             else if (v == "none") cfg.tts = TtsEngine::None;
             else return std::unexpected(std::format("--tts: unknown engine '{}'", v));
             return {};
         }},
        {"--notes-file",
         [&](std::string_view v) -> std::expected<void, std::string> {
             cfg.notesFile = std::filesystem::path{std::string{v}};
             return {};
         }},
        {"--state-dir",
         [&](std::string_view v) -> std::expected<void, std::string> {
             cfg.stateDir = std::filesystem::path{std::string{v}};
             return {};
         }},
        {"--vision-model", text(cfg.visionModel)},
        {"--refine-model", text(cfg.refineModel)},
        {"--voice", text(cfg.piperVoice)},
        {"--voice-speed", number(cfg.voiceSpeed, "--voice-speed")},
        {"--silero-threshold", number(cfg.sileroThreshold, "--silero-threshold")},
        {"--silero-model", text(cfg.sileroModel)},
        {"--voice-pitch", number(cfg.voicePitch, "--voice-pitch")},
        {"--piper-exe",
         [&](std::string_view v) -> std::expected<void, std::string> {
             cfg.piperExe = std::filesystem::path{v};
             return {};
         }},
        {"--espeak-voice", text(cfg.espeakVoice)},
        {"--set",
         [&](std::string_view v) -> std::expected<void, std::string> {
             const auto eq = v.find('=');
             if (eq == std::string_view::npos || eq == 0) {
                 return std::unexpected(std::format("--set: expected KEY=VALUE, got '{}'", v));
             }
             cfg.settings[std::string{v.substr(0, eq)}] = std::string{v.substr(eq + 1)};
             return {};
         }},
        {"--login",
         [&](std::string_view v) -> std::expected<void, std::string> {
             if (v != "spotify" && v != "google") {
                 return std::unexpected(std::format("--login: unknown service '{}' (spotify or google)", v));
             }
             cfg.login = v;
             return {};
         }},
        {"--model-home",
         [&](std::string_view v) -> std::expected<void, std::string> {
             cfg.modelHome = std::filesystem::path{v};
             return {};
         }},
        {"--web-host", text(cfg.webHost)},
        {"--remote-token", text(cfg.remoteToken)},
        {"--web-port", number(cfg.webPort, "--web-port")},
        {"--web-root",
         [&](std::string_view v) -> std::expected<void, std::string> {
             cfg.webRoot = std::filesystem::path{v};
             return {};
         }},
    };
    bool noSkills = false;
    bool noChime = false;
    bool noOpenImage = false;
    bool noBargeIn = false;
    bool noEchoCancel = false;
    bool noRefine = false;
    bool noSilero = false;
    bool noSkillRouter = false;
    bool noTray = false;
    bool noFollowUp = false;
    bool noReady = false;
    const std::map<std::string_view, bool*> flags{
        {"--fallbacks", &cfg.serverFallbacks},
        {"--no-fallbacks", nullptr},  // the default; kept so old configs still parse
        {"--no-skills", &noSkills},
        {"--list-skills", &cfg.listSkills},
        {"--no-chime", &noChime},
        {"--no-open-image", &noOpenImage},
        {"--no-barge-in", &noBargeIn},
        {"--no-echo-cancel", &noEchoCancel},
        {"--no-refine", &noRefine},
        {"--no-silero", &noSilero},
        {"--no-skill-router", &noSkillRouter},
        {"--no-tray", &noTray},
        {"--remote", &cfg.remote},
        {"--echo-test", &cfg.echoTest},
        {"--follow-up", &cfg.followUp},  // the default; kept so old configs still parse
        {"--no-follow-up", &noFollowUp},
        {"--no-ready", &noReady},
        {"--think", &cfg.think},
        {"--list-devices", &cfg.listDevices},
        {"--download-only", &cfg.downloadOnly},
        {"--text", &cfg.textMode},
        {"--serve", &cfg.serve},
        {"--web-only", &cfg.webOnly},
        {"--verbose", &cfg.verbose},
        {"-v", &cfg.verbose},
        {"--help", &cfg.showHelp},
        {"-h", &cfg.showHelp},
    };

    for (std::size_t i = 0; i < args.size(); ++i) {
        std::string_view arg = args[i];
        std::optional<std::string_view> inlineValue;
        if (auto eq = arg.find('='); arg.starts_with("--") && eq != std::string_view::npos) {
            inlineValue = arg.substr(eq + 1);
            arg = arg.substr(0, eq);
        }

        if (auto f = flags.find(arg); f != flags.end()) {
            if (inlineValue) return std::unexpected(std::format("{} takes no value", arg));
            if (f->second) *f->second = true;
            else cfg.serverFallbacks = false;  // --no-fallbacks
            continue;
        }
        auto s = valued.find(arg);
        if (s == valued.end()) return std::unexpected(std::format("unknown option '{}'", arg));
        std::string_view value;
        if (inlineValue) value = *inlineValue;
        else if (i + 1 < args.size()) value = args[++i];
        else return std::unexpected(std::format("{} needs a value", arg));
        if (auto r = s->second(value); !r) return std::unexpected(r.error());
    }

    if (noSkills) cfg.skills = false;
    if (noReady) cfg.readyPhrase.clear();
    cfg.systemPrompt = cfg.customPrompt ? *cfg.customPrompt
                       : cfg.persona == "adult" ? std::string{kAdultSystemPrompt}
                                                : std::string{kDefaultSystemPrompt};
    if (noChime) cfg.chime = false;
    if (noOpenImage) cfg.openImages = false;
    if (noBargeIn) cfg.bargeIn = false;
    if (noEchoCancel) cfg.echoCancel = false;
    if (noRefine) cfg.refine = false;
    if (noSilero) cfg.silero = false;
    if (noSkillRouter) cfg.skillRouter = false;
    if (noTray) cfg.tray = false;
    if (cfg.sileroThreshold <= 0.0f || cfg.sileroThreshold >= 1.0f) {
        return std::unexpected("--silero-threshold must be between 0 and 1");
    }
    if (noFollowUp) cfg.followUp = false;
    if (cfg.webOnly) cfg.serve = true;
    if (cfg.remote) cfg.serve = true;
    if (cfg.llm == LlmBackend::Anthropic && cfg.model.empty() && !cfg.showHelp) {
        return std::unexpected("--llm anthropic needs a model: --model ID, or \"model\": \"ID\" in hey-computer.json");
    }
    if (cfg.webPort <= 0 || cfg.webPort > 65535) return std::unexpected("--web-port must be 1 to 65535");
    if (cfg.imageSteps < 1 || cfg.imageSteps > 150) return std::unexpected("--image-steps must be 1 to 150");
    if (cfg.imageSize < 64 || cfg.imageSize > 2048 || cfg.imageSize % 64 != 0) {
        return std::unexpected("--image-size must be a multiple of 64 from 64 to 2048");
    }
    while (cfg.imageUrl.ends_with('/')) cfg.imageUrl.pop_back();
    if (cfg.wakeWords.empty()) return std::unexpected("--wake-word: need at least one wake phrase");
    for (const auto& w : cfg.wakeWords) {
        if (auto why = ValidateWakeWord(w); !why.empty()) return std::unexpected(std::format("--wake-word '{}': {}", w, why));
    }
    if (!(cfg.voiceSpeed >= 0.5f && cfg.voiceSpeed <= 2.0f)) return std::unexpected("--voice-speed must be 0.5 to 2");
    if (!(cfg.voicePitch >= 0.7f && cfg.voicePitch <= 1.3f)) return std::unexpected("--voice-pitch must be 0.7 to 1.3");
    if (cfg.maxTokens <= 0) return std::unexpected("--max-tokens must be positive");
    if (cfg.threads < 0) return std::unexpected("--threads must be >= 0");
    if (cfg.ollamaContext <= 0) return std::unexpected("--ollama-ctx must be positive");
    while (cfg.ollamaUrl.ends_with('/')) cfg.ollamaUrl.pop_back();
    return cfg;
}

std::filesystem::path DefaultConfigFile() { return SettingsFile("hey-computer.json"); }

std::expected<std::vector<std::string>, std::string> ConfigFileArgs(std::string_view text) {
    const auto j = nlohmann::json::parse(text, nullptr, false, /*ignore_comments=*/true);
    if (j.is_discarded() || !j.is_object()) return std::unexpected("expected a JSON object of options");
    std::vector<std::string> out;
    auto scalar = [](const nlohmann::json& v) -> std::optional<std::string> {
        if (v.is_string()) return v.get<std::string>();
        if (v.is_number_integer()) return std::to_string(v.get<long long>());
        if (v.is_number()) return std::format("{}", v.get<double>());
        return std::nullopt;
    };
    // {"spotify": {"client-id": "x"}} -> --set spotify.client-id=x; lists join with '|'.
    std::function<std::expected<void, std::string>(const std::string&, const nlohmann::json&)> flatten =
        [&](const std::string& prefix, const nlohmann::json& obj) -> std::expected<void, std::string> {
        for (const auto& [sub, v] : obj.items()) {
            if (sub.starts_with('_')) continue;
            const std::string key = prefix + "." + sub;
            std::string text;
            if (v.is_object()) {
                if (auto ok = flatten(key, v); !ok) return ok;
                continue;
            }
            if (v.is_boolean()) {
                text = v.get<bool>() ? "true" : "false";
            } else if (v.is_array()) {
                for (const auto& item : v) {
                    auto s = scalar(item);
                    if (!s) return std::unexpected(std::format("'{}': list items must be strings or numbers", key));
                    text += (text.empty() ? "" : "|") + *s;
                }
            } else if (auto s = scalar(v)) {
                text = *s;
            } else if (v.is_null()) {
                continue;
            } else {
                return std::unexpected(std::format("'{}': unsupported value", key));
            }
            out.insert(out.end(), {"--set", key + "=" + text});
        }
        return {};
    };
    for (const auto& [key, value] : j.items()) {
        if (key.starts_with('_')) continue;  // comments
        const std::string flag = "--" + key;
        if (value.is_boolean()) {
            // Options that default on are turned off with --no-<key>; the rest default off.
            const bool defaultsOn = key == "chime" || key == "skills" || key == "open-image" || key == "barge-in" || key == "echo-cancel" || key == "refine" || key == "silero" || key == "skill-router" || key == "tray" || key == "follow-up" || key == "ready";
            if (value.get<bool>()) {
                if (!defaultsOn) out.push_back(flag);
            } else if (defaultsOn) {
                out.push_back("--no-" + key);
            }
        } else if (value.is_array()) {
            if (value.empty() && key == "acks") {
                out.insert(out.end(), {flag, "none"});
            }
            for (const auto& item : value) {
                auto s = scalar(item);
                if (!s) return std::unexpected(std::format("'{}': list items must be strings or numbers", key));
                // Join with the option's own separator so one entry stays one entry.
                out.insert(out.end(), {flag, *s});
            }
        } else if (value.is_object()) {
            if (auto ok = flatten(key, value); !ok) return std::unexpected(ok.error());
        } else if (auto s = scalar(value)) {
            out.insert(out.end(), {flag, *s});
        } else {
            return std::unexpected(std::format("'{}': unsupported value", key));
        }
    }
    return out;
}

std::string Setting(const Config& config, std::string_view key, std::string_view fallback) {
    const auto it = config.settings.find(key);
    return it == config.settings.end() || it->second.empty() ? std::string{fallback} : it->second;
}

std::vector<std::string> SettingList(const Config& config, std::string_view key) {
    std::vector<std::string> out;
    const std::string v = Setting(config, key);
    for (auto part : v | std::views::split('|')) {
        std::string item{part.begin(), part.end()};
        const auto b = item.find_first_not_of(' ');
        if (b == std::string::npos) continue;
        out.push_back(item.substr(b, item.find_last_not_of(' ') - b + 1));
    }
    return out;
}

bool SettingFlag(const Config& config, std::string_view key, bool fallback) {
    std::string v = Setting(config, key);
    std::ranges::transform(v, v.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (v == "true" || v == "on" || v == "yes" || v == "1") return true;
    if (v == "false" || v == "off" || v == "no" || v == "0") return false;
    return fallback;
}

int SettingInt(const Config& config, std::string_view key, int fallback) {
    const std::string v = Setting(config, key);
    int n = 0;
    auto [p, ec] = std::from_chars(v.data(), v.data() + v.size(), n);
    return v.empty() || ec != std::errc{} || p != v.data() + v.size() ? fallback : n;
}

std::vector<std::pair<std::string, std::string>> SettingsUnder(const Config& config, std::string_view prefix) {
    std::vector<std::pair<std::string, std::string>> out;
    const std::string p = std::string{prefix} + ".";
    for (const auto& [k, v] : config.settings) {
        if (k.starts_with(p) && k.size() > p.size()) out.emplace_back(k.substr(p.size()), v);
    }
    return out;
}

std::optional<std::string> GetEnv(const char* name) {
#if defined(_WIN32)
    char* buf = nullptr;
    std::size_t len = 0;
    if (_dupenv_s(&buf, &len, name) != 0 || buf == nullptr) return std::nullopt;
    std::string value{buf};
    std::free(buf);
#else
    const char* raw = std::getenv(name);
    if (raw == nullptr) return std::nullopt;
    std::string value{raw};
#endif
    if (value.empty()) return std::nullopt;
    return value;
}

std::filesystem::path DefaultStateDir() {
#if defined(_WIN32)
    if (auto local = GetEnv("LOCALAPPDATA")) return std::filesystem::path{*local} / "HeyComputer";
    return std::filesystem::path{GetEnv("USERPROFILE").value_or(".")} / "AppData" / "Local" / "HeyComputer";
#else
    if (auto xdg = GetEnv("XDG_STATE_HOME")) return std::filesystem::path{*xdg} / "hey-computer";
    return std::filesystem::path{GetEnv("HOME").value_or(".")} / ".local" / "state" / "hey-computer";
#endif
}

bool SetEnv(const char* name, const std::string& value) {
#if defined(_WIN32)
    return _putenv_s(name, value.c_str()) == 0;
#else
    return ::setenv(name, value.c_str(), 1) == 0;
#endif
}

}  // namespace hc
