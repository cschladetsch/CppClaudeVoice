#include "Config.hpp"

#include "WakeWord.hpp"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <format>
#include <functional>
#include <map>

namespace hc {

std::string Usage() {
    return R"(hey-computer - say "Hey Computer", then ask a question or give a command.

Usage: hey-computer [options]

Language model
  --llm BACKEND           deepseek|anthropic (default deepseek)
  --system TEXT           Replace the voice-assistant system prompt
  --conversation-timeout M  Minutes of silence before history is cleared (default 10)

DeepSeek (local, via Ollama - the same server CppLocalLlmCodeAssist uses)
  --ollama-model TAG      Ollama model (default deepseek-r1:8b; run 'ollama pull' first)
  --ollama-url URL        Ollama server (default http://127.0.0.1:11434)
  --ollama-ctx N          Context window in tokens (default 8192)
  --think                 Let deepseek-r1 reason before answering (slower)

Anthropic (--llm anthropic; needs ANTHROPIC_API_KEY)
  --model ID              Anthropic model (default anthropic-opus-5-5)
  --effort LEVEL          low|medium|high|xhigh|max (default low, for snappy replies)
  --max-tokens N          Response token cap (default 16000)
  --no-fallbacks          Do not request server-side refusal fallbacks

Wake word and skills
  --wake-word PHRASE      One to three words (default "hey computer")
  --location PLACE        Weather location: a city or "lat,lon" (default: detect from IP)
  --units UNITS           auto|metric|imperial (default auto: imperial in the US)
  --actions FILE          Custom voice actions (default ~/actions.json)
  --no-skills             Send everything to the LLM (no weather, timers, opening apps...)

Speech recognition (whisper.cpp)
  --wake-model NAME       Whisper model for wake-word spotting (default tiny.en)
  --stt-model NAME        Whisper model for the question (default base.en)
  --threads N             Inference threads (default: auto)
  --vad-threshold X       Fixed RMS speech threshold, e.g. 0.02 (default: adaptive)
  --silence-ms N          Silence that ends an utterance (default 800)
  --command-timeout S     Seconds to wait for a question after a bare wake word (default 8)
  --follow-up             After a reply, accept one more question without the wake word
  --device N              Capture device index (see --list-devices)
  --list-devices          List capture devices and exit

Text to speech
  --tts ENGINE            piper|espeak|none (default piper)
  --voice NAME            Piper voice (default en_US-lessac-medium)
  --piper-exe PATH        Use this piper binary instead of downloading one
  --espeak-voice NAME     espeak-ng voice (default en-us)

Other
  --model-home DIR        Model store root (sets DEEPSEEK_MODEL_HOME for ModelStore)
  --download-only         Fetch all models, then exit
  --text                  Type questions on stdin instead of using the microphone
  -v, --verbose           Debug logging
  -h, --help              This text

Environment: ANTHROPIC_API_KEY (for --llm anthropic), DEEPSEEK_MODEL_HOME, XDG_DATA_HOME.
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

std::expected<Config, std::string> ParseCommandLine(std::span<const std::string_view> args) {
    Config cfg;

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
        {"--system", text(cfg.systemPrompt)},
        {"--conversation-timeout", count(cfg.conversationTimeout, "--conversation-timeout")},
        {"--wake-model", text(cfg.wakeModel)},
        {"--wake-word", text(cfg.wakeWord)},
        {"--location", text(cfg.location)},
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
        {"--stt-model", text(cfg.sttModel)},
        {"--threads", number(cfg.threads, "--threads")},
        {"--vad-threshold", number(cfg.vadThreshold, "--vad-threshold")},
        {"--silence-ms", count(cfg.silenceHangover, "--silence-ms")},
        {"--command-timeout", count(cfg.commandTimeout, "--command-timeout")},
        {"--device", number(cfg.captureDevice, "--device")},
        {"--tts",
         [&](std::string_view v) -> std::expected<void, std::string> {
             if (v == "piper") cfg.tts = TtsEngine::Piper;
             else if (v == "espeak") cfg.tts = TtsEngine::Espeak;
             else if (v == "none") cfg.tts = TtsEngine::None;
             else return std::unexpected(std::format("--tts: unknown engine '{}'", v));
             return {};
         }},
        {"--voice", text(cfg.piperVoice)},
        {"--piper-exe",
         [&](std::string_view v) -> std::expected<void, std::string> {
             cfg.piperExe = std::filesystem::path{v};
             return {};
         }},
        {"--espeak-voice", text(cfg.espeakVoice)},
        {"--model-home",
         [&](std::string_view v) -> std::expected<void, std::string> {
             cfg.modelHome = std::filesystem::path{v};
             return {};
         }},
    };
    bool noSkills = false;
    const std::map<std::string_view, bool*> flags{
        {"--no-fallbacks", nullptr},  // handled below (inverted)
        {"--no-skills", &noSkills},
        {"--follow-up", &cfg.followUp},
        {"--think", &cfg.think},
        {"--list-devices", &cfg.listDevices},
        {"--download-only", &cfg.downloadOnly},
        {"--text", &cfg.textMode},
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
            else cfg.serverFallbacks = false;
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

    cfg.skills = !noSkills;
    if (auto why = ValidateWakeWord(cfg.wakeWord); !why.empty()) return std::unexpected("--wake-word: " + why);
    if (cfg.maxTokens <= 0) return std::unexpected("--max-tokens must be positive");
    if (cfg.threads < 0) return std::unexpected("--threads must be >= 0");
    if (cfg.ollamaContext <= 0) return std::unexpected("--ollama-ctx must be positive");
    while (cfg.ollamaUrl.ends_with('/')) cfg.ollamaUrl.pop_back();
    return cfg;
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

bool SetEnv(const char* name, const std::string& value) {
#if defined(_WIN32)
    return _putenv_s(name, value.c_str()) == 0;
#else
    return ::setenv(name, value.c_str(), 1) == 0;
#endif
}

}  // namespace hc
