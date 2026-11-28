#pragma once

#include <chrono>
#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace hc {

enum class TtsEngine { Piper, Espeak, None };
enum class LlmBackend { DeepSeek, Anthropic };
enum class Units { Auto, Metric, Imperial };

inline constexpr std::string_view kDefaultSystemPrompt =
    "You are a helpful voice assistant. Your reply is read aloud by a text-to-speech engine, so answer in plain "
    "conversational sentences: no markdown, bullet points, headings, tables, code blocks, emoji or URLs. Keep "
    "answers brief, usually one to three sentences, unless the user asks for more detail. The user's words come "
    "from speech recognition and may contain transcription errors; infer the most likely meaning. "
    "You cannot act on the computer and have no live data: you cannot open programs, files or websites, set "
    "timers, or look up the current time, date, weather or news. The app handles those requests itself before "
    "they reach you. If one reaches you anyway, never pretend to have done it or invent live information; say "
    "briefly that you can't do that, and suggest a phrasing the app understands, such as \"open Notepad\", "
    "\"what's the weather\", \"set a timer for five minutes\" or \"search for ...\".";

struct Config {
    LlmBackend llm = LlmBackend::DeepSeek;
    std::string systemPrompt{kDefaultSystemPrompt};
    std::chrono::minutes conversationTimeout{10};

    // DeepSeek via a local Ollama server (as in CppLocalLlmCodeAssist)
    std::string ollamaUrl = "http://127.0.0.1:11434";
    std::string ollamaModel = "deepseek-r1:8b";
    int ollamaContext = 8192;
    bool think = false;

    // Anthropic (--llm anthropic)
    std::string apiKey;
    std::string model = "anthropic-opus-5-5";
    std::string effort = "low";
    int maxTokens = 16000;
    bool serverFallbacks = true;

    // Wake word and skills
    std::string wakeWord = "hey computer";
    std::string location;            // weather: place name or "lat,lon"; "" = detect from IP
    Units units = Units::Auto;
    std::optional<std::filesystem::path> actionsFile;  // default ~/actions.json
    bool skills = true;

    // Speech recognition
    std::string wakeModel = "tiny.en";
    std::string sttModel = "base.en";
    int threads = 0;                 // 0 = pick from hardware_concurrency
    float vadThreshold = 0.0f;       // 0 = adaptive noise floor
    std::chrono::milliseconds silenceHangover{800};
    std::chrono::seconds commandTimeout{8};
    std::chrono::seconds maxUtterance{20};
    bool followUp = false;           // keep listening without the wake word after a reply
    int captureDevice = -1;          // -1 = system default
    bool listDevices = false;

    // Text to speech
    TtsEngine tts = TtsEngine::Piper;
    std::string piperVoice = "en_US-lessac-medium";
    std::optional<std::filesystem::path> piperExe;
    std::string espeakVoice = "en-us";

    // Storage / misc
    std::optional<std::filesystem::path> modelHome;
    bool downloadOnly = false;
    bool textMode = false;           // type prompts instead of speaking them
    bool verbose = false;
    bool showHelp = false;
};

std::string Usage();

/// Parses argv[1..]. Does not touch the environment.
std::expected<Config, std::string> ParseCommandLine(std::span<const std::string_view> args);

/// Portable, warning-free getenv.
std::optional<std::string> GetEnv(const char* name);
bool SetEnv(const char* name, const std::string& value);

}  // namespace hc
