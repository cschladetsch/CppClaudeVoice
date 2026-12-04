#pragma once

#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace hc {

/// Locates and downloads the speech models on top of CppLmmModelStore
/// (from CppLocalLlmCodeAssist). Every model lives in a directory resolved by
/// deepseek::ModelStore, so all of your local-LLM tools share one store:
///
///   <model home>/whisper/ggml-<name>.bin
///   <model home>/piper-voices/<voice>.onnx(.json)
///   <model home>/piper-<release>/piper/piper[.exe]
class ModelManager {
public:
    explicit ModelManager(const std::optional<std::filesystem::path>& modelHome);

    [[nodiscard]] std::filesystem::path Home() const;

    std::expected<std::filesystem::path, std::string> EnsureWhisper(std::string_view name);
    /// The Silero voice detector for whisper.cpp ("silero-v6.2.0"), 1 MB.
    std::expected<std::filesystem::path, std::string> EnsureVad(std::string_view name);

    struct PiperVoice {
        std::filesystem::path model;
        std::filesystem::path config;
    };
    std::expected<PiperVoice, std::string> EnsurePiperVoice(std::string_view voice);

    /// Downloads and unpacks the Piper release for this platform.
    std::expected<std::filesystem::path, std::string> EnsurePiperExecutable();

    // URL builders, exposed for tests.
    static std::string WhisperUrl(std::string_view name);
    static std::string VadUrl(std::string_view name);
    static std::expected<std::string, std::string> PiperVoiceUrl(std::string_view voice);

    /// Newer voice configs on Hugging Face add multi-codepoint phoneme keys
    /// (diphthongs such as "aɪ") that Piper 2023.11.14-2 cannot load: it
    /// aborts. Drops those keys in place; the single codepoints stay mapped.
    /// Returns how many keys were removed.
    static std::expected<int, std::string> SanitizePiperConfig(const std::filesystem::path& config);

    /// <model home>/<storeName>/<fileName>, downloaded from url if missing.
    std::expected<std::filesystem::path, std::string> EnsureFile(std::string_view storeName,
                                                                 std::string_view fileName,
                                                                 std::string_view url);
};

}  // namespace hc
