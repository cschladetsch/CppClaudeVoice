#pragma once

#include "Config.hpp"
#include "Models.hpp"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <optional>
#include <expected>
#include <filesystem>
#include <map>
#include <mutex>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace hc {

/// Text handed to speech while it is still being written (an LLM reply
/// streaming in). Complete sentences are passed on as soon as they end, so
/// the first one can be spoken while the rest are still on their way.
/// Thread-safe: one thread adds, another takes.
class SpeechFeed {
public:
    /// Appends text. False once the listener has gone (speech was
    /// interrupted): stop producing.
    bool Add(std::string_view delta);
    /// Passes text on as it is, unsplit (a whole reply known up front).
    void AddWhole(std::string_view text);
    /// No more text: whatever is left is passed on.
    void Finish();
    /// Blocks for the next piece; nullopt once finished and drained.
    std::optional<std::string> Next();
    /// The consumer stops listening; Add returns false from now on.
    void Cancel();
    [[nodiscard]] bool Cancelled() const;

    /// Where a piece can end in buf: after the last ". ", "! ", "? " or
    /// newline outside [[lang:...]] markup, once at least minChars have
    /// gathered. npos if nowhere yet. Exposed for tests.
    static std::size_t SplitPoint(std::string_view buf, std::size_t minChars);

private:
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::string buffer_;
    std::deque<std::string> pieces_;
    bool finished_ = false;
    bool cancelled_ = false;
    bool first_ = true;  // the first piece goes out as soon as it's a sentence
};

/// Text-to-speech. Engines only render a sentence to a WAV file; Say()
/// pipelines rendering of sentence N+1 with playback of sentence N so speech
/// starts after the first sentence instead of after the whole reply.
class Speech {
public:
    virtual ~Speech();
    std::expected<void, std::string> Say(std::string_view text);
    /// Speaks text while produce is still writing it: produce runs on its own
    /// thread and adds to the feed; each finished sentence is rendered and
    /// played as soon as it can be. Returns once everything is said (or
    /// Interrupt is called, which also cancels the feed).
    /// onFirstSound is called as the first sentence starts playing (timings).
    std::expected<void, std::string> SayStreamed(const std::function<void(SpeechFeed&)>& produce,
                                                 const std::function<void()>& onFirstSound = {});

    /// Renders a short phrase ahead of time so SayPrepared plays it with no
    /// synthesis delay (the "Yes?" after a bare wake word).
    std::expected<void, std::string> Prepare(std::string_view phrase);
    /// Plays a prepared phrase, or falls back to Say.
    std::expected<void, std::string> SayPrepared(std::string_view phrase);

    /// Stops the Say() in progress (from another thread): the current
    /// sentence is cut off and the rest are skipped. Cleared when the next
    /// Say starts.
    void Interrupt();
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
    std::mutex feedMutex_;
    SpeechFeed* feed_ = nullptr;  // the SayStreamed in progress, so Interrupt can stop its writer too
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
