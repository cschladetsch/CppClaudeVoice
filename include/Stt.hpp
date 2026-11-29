#pragma once

#include <expected>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>

struct whisper_context;

namespace hc {

/// Speech to text over 16 kHz mono PCM (whisper in the app, fakes in tests).
class SpeechToText {
public:
    virtual ~SpeechToText() = default;
    /// prompt biases the decoder toward expected vocabulary (e.g. "Hey Computer.").
    virtual std::expected<std::string, std::string> Transcribe(std::span<const float> pcm,
                                                               std::string_view prompt = {}) = 0;
};

/// whisper.cpp speech-to-text.
class Transcriber final : public SpeechToText {
public:
    static std::expected<std::unique_ptr<Transcriber>, std::string> Load(const std::filesystem::path& model,
                                                                         int threads);
    ~Transcriber() override;
    Transcriber(const Transcriber&) = delete;
    Transcriber& operator=(const Transcriber&) = delete;

    std::expected<std::string, std::string> Transcribe(std::span<const float> pcm,
                                                       std::string_view prompt = {}) override;

    /// Routes whisper/ggml logging through spdlog (debug level) instead of stderr.
    static void QuietLogging();

private:
    Transcriber(whisper_context* ctx, int threads) : ctx_(ctx), threads_(threads) {}
    whisper_context* ctx_;
    int threads_;
};

/// Removes whisper's non-speech annotations such as "[BLANK_AUDIO]" or "(music)".
std::string CleanTranscript(std::string_view raw);

}  // namespace hc
