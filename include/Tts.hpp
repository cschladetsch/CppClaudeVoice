#pragma once

#include "Config.hpp"
#include "Models.hpp"

#include <atomic>
#include <expected>
#include <filesystem>
#include <map>
#include <mutex>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace hc {

/// Text-to-speech. Engines only render a sentence to a WAV file; Say()
/// pipelines rendering of sentence N+1 with playback of sentence N so speech
/// starts after the first sentence instead of after the whole reply.
class Speech {
public:
    virtual ~Speech();
    std::expected<void, std::string> Say(std::string_view text);

    /// Renders a short phrase ahead of time so SayPrepared plays it with no
    /// synthesis delay (the "Yes?" after a bare wake word).
    std::expected<void, std::string> Prepare(std::string_view phrase);
    /// Plays a prepared phrase, or falls back to Say.
    std::expected<void, std::string> SayPrepared(std::string_view phrase);

    /// Stops the Say() in progress (from another thread): the current
    /// sentence is cut off and the rest are skipped. Cleared when the next
    /// Say starts.
    void Interrupt() { interrupted_ = true; }
    [[nodiscard]] bool Interrupted() const { return interrupted_; }

protected:
    Speech();
    virtual std::expected<void, std::string> Render(const std::string& sentence, const std::filesystem::path& wav) = 0;
    /// Renders in a voice for another language ("fr"); false from CanSpeak
    /// means the fallback text is said in the usual voice instead.
    [[nodiscard]] virtual bool CanSpeak(std::string_view /*lang*/) const { return false; }
    virtual std::expected<void, std::string> RenderIn(std::string_view /*lang*/, const std::string& sentence,
                                                      const std::filesystem::path& wav) {
        return Render(sentence, wav);
    }
    [[nodiscard]] const std::filesystem::path& WorkDir() const { return workDir_; }

private:
    std::filesystem::path workDir_;
    std::atomic<bool> interrupted_{false};
    std::mutex preparedMutex_;
    std::map<std::string, std::filesystem::path, std::less<>> prepared_;
};

class SilentSpeech final : public Speech {
protected:
    std::expected<void, std::string> Render(const std::string&, const std::filesystem::path&) override { return {}; }
};

std::expected<std::unique_ptr<Speech>, std::string> MakeSpeech(const Config& config, ModelManager& models);

/// Lowers (factor < 1) or raises the pitch of a PCM WAV file by relabelling
/// its sample rate, the way a record played slow sounds deeper. It also
/// changes the pace by the same factor.
std::expected<void, std::string> ScaleWavPitch(const std::filesystem::path& wav, double factor);

/// Replies can mark words to be said in another language's voice:
/// "Thank you in French is [[fr:merci|mair-see]]." The part after '|' is
/// said in the usual voice when there's no voice for that language.
struct VoicePart {
    std::string lang;      // "" = the usual voice
    std::string text;
    std::string fallback;  // romanised / sounded out; may be empty
};
std::vector<VoicePart> SplitVoices(std::string_view text);
/// For the console: "merci (mair-see)".
std::string DisplayText(std::string_view text);
/// Marks text for a language's voice: VoiceMark("ja", "ありがとう", "arigatou").
std::string VoiceMark(std::string_view lang, std::string_view text, std::string_view fallback);
/// Piper voice for a language code ("fr" -> "fr_FR-siwis-medium"), from
/// "voices" in hey-computer.json or the defaults; "" if none.
std::string ForeignVoice(const Config& config, std::string_view lang);

/// Strips markdown and symbols a TTS engine would read out literally.
std::string SpeakableText(std::string_view text);
/// Splits into sentences, merging fragments that are too short to sound natural.
std::vector<std::string> SplitSentences(std::string_view text);

}  // namespace hc
