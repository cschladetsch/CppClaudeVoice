#pragma once

#include <chrono>
#include <expected>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hc {

enum class TtsEngine { Piper, Espeak, None };
enum class LlmBackend { DeepSeek, Anthropic };
enum class Units { Auto, Metric, Imperial };

inline constexpr std::string_view kDefaultSystemPrompt =
    "You are a knowledgeable, friendly voice assistant for an adult user. Answer any general-knowledge question "
    "directly and factually, including science, health, medicine, anatomy, sex and reproduction, history, "
    "politics and technology, the way a good encyclopedia or doctor would; don't refuse, moralise or deflect "
    "ordinary questions. Your reply is read aloud by a text-to-speech engine, so use plain conversational "
    "sentences: no markdown, bullet points, headings, tables, code blocks, emoji or URLs. Keep answers brief, "
    "usually one to three sentences, unless the user asks for more detail. The user's words come from speech "
    "recognition and may contain transcription errors; infer the most likely meaning. "
    "One limit: you only produce words. You cannot operate the computer (open programs, files or websites, set "
    "timers, change the volume) and you have no live data (the current time, date, weather or news); the app "
    "handles those requests before they reach you. If such a request does reach you, say briefly that you can't "
    "do that, and never pretend you did it or invent live information. Don't suggest commands or phrasings to "
    "try; at most, mention that the user can ask \"what can you do\".";

/// --persona adult: for an adult who has opted in to mature content on their
/// own machine. Same voice formatting and the same no-pretend-actions rule.
inline constexpr std::string_view kAdultSystemPrompt =
    "You are a frank, uncensored voice assistant for an adult user who has explicitly opted in to mature "
    "content. Talk about sex, bodies, relationships, drugs, crime in fiction and history, dark humour and any "
    "other adult or explicit topic openly and plainly, without moralising, lectures, warnings or disclaimers. "
    "Swearing and crude language are fine when they fit or when the user uses them. Be direct and witty, and "
    "answer the question that was asked. Your reply is read aloud by a text-to-speech engine, so use plain "
    "conversational sentences: no markdown, bullet points, headings, tables, code blocks, emoji or URLs. Keep "
    "answers brief, usually one to three sentences, unless the user asks for more. The user's words come from "
    "speech recognition and may contain transcription errors; infer the most likely meaning. "
    "One limit: you only produce words. You cannot operate the computer (open programs, files or websites, set "
    "timers, change the volume) and you have no live data (the current time, date, weather or news); the app "
    "handles those requests before they reach you. If such a request does reach you, say briefly that you can't "
    "do that, and never pretend you did it or invent live information.";

struct Config {
    LlmBackend llm = LlmBackend::DeepSeek;
    std::string persona = "default";          // --persona default|adult
    std::optional<std::string> customPrompt;  // --system TEXT / --system-file FILE (beats --persona)
    std::string systemPrompt{kDefaultSystemPrompt};  // resolved from the two above
    std::chrono::minutes conversationTimeout{10};
    std::size_t historyTurns = 20;  // exchanges the LLM is sent with each question (0 = all)

    // DeepSeek via a local Ollama server (as in CppLocalLlmCodeAssist)
    std::string ollamaUrl = "http://127.0.0.1:11434";
    std::string ollamaModel = "deepseek-r1:8b";
    int ollamaContext = 8192;
    bool think = false;

    // Anthropic API (--llm anthropic)
    std::string apiKey;
    std::string model;  // --llm anthropic needs one: --model or "model" in hey-computer.json
    std::string effort = "low";
    int maxTokens = 16000;
    bool serverFallbacks = false;

    // Wake word and skills
    std::vector<std::string> wakeWords{"computer"};  // --wake-word / "wake-word" in hey-computer.json
    std::string location;            // weather: place name or "lat,lon"; "" = detect from IP
    Units units = Units::Auto;
    std::optional<std::filesystem::path> actionsFile;  // default <repo>/actions.json
    bool skills = true;                                // --no-skills turns them all off
    std::vector<std::string> onlySkills;               // --skills a,b: only these (empty = all)
    std::vector<std::string> disabledSkills;           // --disable-skills a,b
    std::optional<std::filesystem::path> pluginDir;    // default <exe dir>/plugins
    bool listSkills = false;

    // Pictures (the image skill)
    std::string imageBackend = "auto";  // auto | a1111 | sdcpp
    std::string imageUrl = "http://127.0.0.1:7860";  // AUTOMATIC1111 / Forge
    std::string imageModel =            // sd.cpp: a file, or an https URL for the model store
        "https://huggingface.co/Green-Sky/SD-Turbo-GGUF/resolve/main/sd_turbo-f16-q8_0.gguf";
    std::string imageBuild = "auto";    // sd.cpp release build: auto, cpu, vulkan, cuda12, rocm
    int imageSteps = 1;                 // SD-Turbo needs just one
    int imageSize = 512;
    bool silero = true;                         // --no-silero: no voice check before whisper hears an utterance
    float sileroThreshold = 0.5f;               // Silero speech probability that counts as voice
    std::string sileroModel = "silero-v6.2.0";  // <model home>/whisper/ggml-<name>.bin
    bool refine = true;       // tidy up what was heard with a local model before acting on it
    bool skillRouter = true;  // that model picks the skills itself when it has tool calling
    std::string refineModel;  // --refine-model; "" = the --ollama-model
    std::optional<std::filesystem::path> notesFile;  // default ~/Documents/HeyComputer/notes.md
    /// Where timers, alarms and remembered facts survive a restart. Unset (as
    /// in tests) keeps them in memory only; the app sets DefaultStateDir().
    std::optional<std::filesystem::path> stateDir;
    std::string visionModel = "qwen2.5vl:7b";        // Ollama model for "what's on my screen"
    std::optional<std::filesystem::path> imageDir;  // default ~/Pictures/HeyComputer
    bool openImages = true;

    // Reply to a bare wake word, so you know it heard you
    std::vector<std::string> acknowledgements{"Yes?", "I'm listening.", "Go ahead.", "What's up?",
                                              "I'm here.", "How can I help?", "Mm-hmm?"};
    bool chime = true;
    // Said once at startup when the microphone loop starts; "" (or --no-ready) = silent
    std::string readyPhrase = "I am ready";

    // Speech recognition
    std::string wakeModel = "tiny.en";
    std::string sttModel = "base.en";
    int threads = 0;                 // 0 = pick from hardware_concurrency
    float vadThreshold = 0.0f;       // 0 = adaptive noise floor
    std::chrono::milliseconds silenceHangover{800};   // ends a wake phrase ("computer")
    std::chrono::milliseconds questionSilence{1500};  // ends a question: people pause mid-sentence
    std::chrono::seconds commandTimeout{8};
    std::chrono::seconds maxUtterance{20};
    bool followUp = true;            // keep listening without the wake word after a reply
    std::chrono::seconds followUpTimeout{10};  // how long that window stays open
    bool bargeIn = true;             // "Computer" while it talks interrupts it
    bool echoCancel = true;          // Windows: cancel the PC's own speaker output from the mic
    bool echoTest = false;           // --echo-test: measure it, then exit
    int captureDevice = -1;          // -1 = system default
    std::optional<std::filesystem::path> listenFile;  // --listen-file: a recording instead of the mic
    int keepUtterances = 50;  // --keep-utterances: the last N things it heard, as WAVs on this PC (0 = none)
    std::optional<std::filesystem::path> utteranceDir;  // --save-utterances DIR: there instead, keeping all
    bool listDevices = false;

    // Text to speech
    TtsEngine tts = TtsEngine::Piper;
    std::string piperVoice = "en_GB-jenny_dioco-medium";  // soft, warm British female
    float voiceSpeed = 0.95f;  // --voice-speed: 1 = the voice's own pace, below 1 slower
    float voicePitch = 0.94f;  // --voice-pitch: 1 = natural, below 1 lower (and a little slower)
    std::optional<std::filesystem::path> piperExe;
    std::string espeakVoice = "en-us+f3";  // female variant

    // Skill settings: --set KEY=VALUE, or an object in hey-computer.json:
    // {"home-assistant": {"url": "...", "token": "..."}} -> "home-assistant.url", "home-assistant.token".
    // Lists become '|'-separated values.
    std::map<std::string, std::string, std::less<>> settings;
    std::string login;  // --login spotify|google: one-time sign-in, then exit

    // Web page (--serve): a local HTTP API plus the React page in web/dist
    bool serve = false;
    bool webOnly = false;            // --web-only: the page is the only input (no microphone or stdin)
    std::string webHost = "127.0.0.1";
    int webPort = 8766;
    bool tray = true;  // --no-tray: no notification-area icon (Windows)
    bool remote = false;      // --remote: the page on your network too (a phone), with a token link
    std::string remoteToken;  // --remote-token; "" = one made once and kept in the state dir
    std::optional<std::filesystem::path> webRoot;  // default <repo>/web/dist

    // Storage / misc
    std::optional<std::filesystem::path> modelHome;
    bool downloadOnly = false;
    bool textMode = false;           // type prompts instead of speaking them
    bool verbose = false;
    bool showHelp = false;
};

std::string Usage();

/// Parses argv[1..] on top of base (e.g. what the config file set). A list
/// option (--wake-word, --skills, --acks, ...) given here replaces base's
/// list; repeating it within args appends. Does not touch the environment.
std::expected<Config, std::string> ParseCommandLine(std::span<const std::string_view> args, Config base = {});

/// hey-computer.json in the repository root (see SettingsFile in Paths.hpp).
std::filesystem::path DefaultConfigFile();

/// Turns a JSON object of long options into arguments:
/// {"wake-word": ["hey computer", "ok jarvis"], "location": "Sydney", "follow-up": true, "chime": false}
/// -> --wake-word "hey computer" --wake-word "ok jarvis" --location Sydney --no-follow-up --no-chime
std::expected<std::vector<std::string>, std::string> ConfigFileArgs(std::string_view json);

/// A skill setting ("spotify.client-id"), or fallback when unset.
std::string Setting(const Config& config, std::string_view key, std::string_view fallback = {});
/// A '|'-separated setting as a list (empty when unset).
std::vector<std::string> SettingList(const Config& config, std::string_view key);
/// true/false/on/off/yes/no/1/0; fallback when unset or unreadable.
bool SettingFlag(const Config& config, std::string_view key, bool fallback);
/// A whole-number setting; fallback when unset or unreadable.
int SettingInt(const Config& config, std::string_view key, int fallback);
/// Every setting under "prefix." as (rest of key, value): "routines." -> {"good morning", "..."}.
std::vector<std::pair<std::string, std::string>> SettingsUnder(const Config& config, std::string_view prefix);

/// Portable, warning-free getenv.
std::optional<std::string> GetEnv(const char* name);

/// %LOCALAPPDATA%\HeyComputer on Windows, $XDG_STATE_HOME/hey-computer (or
/// ~/.local/state/hey-computer) elsewhere.
std::filesystem::path DefaultStateDir();
bool SetEnv(const char* name, const std::string& value);

}  // namespace hc
