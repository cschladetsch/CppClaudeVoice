#pragma once

#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

struct whisper_context;
struct whisper_vad_context;

namespace hc {

/// Speech to text over 16 kHz mono PCM (whisper in the app, fakes in tests).
class SpeechToText {
public:
    virtual ~SpeechToText() = default;
    /// prompt biases the decoder toward expected vocabulary (e.g. "Computer.").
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

/// Says whether audio holds a voice at all, before the (much dearer)
/// transcriber is asked what it says.
class VoiceDetector {
public:
    virtual ~VoiceDetector() = default;
    virtual std::expected<bool, std::string> HasSpeech(std::span<const float> pcm) = 0;
    /// How voice-like the last sound was: the highest threshold it would
    /// still have passed (for training). nullopt if the detector can't say.
    [[nodiscard]] virtual std::optional<float> LastScore() const { return std::nullopt; }
};

/// Silero VAD through whisper.cpp: a 1 MB model that takes about a
/// millisecond per 32 ms of audio, so it can run on every burst of sound.
class SileroVad final : public VoiceDetector {
public:
    static std::expected<std::unique_ptr<SileroVad>, std::string> Load(const std::filesystem::path& model,
                                                                       float threshold);
    ~SileroVad() override;
    SileroVad(const SileroVad&) = delete;
    SileroVad& operator=(const SileroVad&) = delete;

    std::expected<bool, std::string> HasSpeech(std::span<const float> pcm) override;
    [[nodiscard]] std::optional<float> LastScore() const override { return lastScore_; }

private:
    SileroVad(whisper_vad_context* ctx, float threshold) : ctx_(ctx), threshold_(threshold) {}
    whisper_vad_context* ctx_;
    float threshold_;
    std::optional<float> lastScore_;
};

/// The decision itself, from Silero's per-frame (32 ms) speech
/// probabilities: at least minFrames frames at or over threshold.
bool EnoughSpeech(std::span<const float> probs, float threshold, std::size_t minFrames);
/// The highest threshold at which EnoughSpeech would still say yes (the
/// minFrames-th highest probability; 0 with fewer frames than that).
float VoiceScore(std::span<const float> probs, std::size_t minFrames);

/// Removes whisper's non-speech annotations such as "[BLANK_AUDIO]" or "(music)".
std::string CleanTranscript(std::string_view raw);

}  // namespace hc
