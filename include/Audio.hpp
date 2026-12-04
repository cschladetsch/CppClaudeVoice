#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace hc {

/// Whisper's native format: 16 kHz mono float32. miniaudio resamples for us.
inline constexpr std::uint32_t kCaptureRate = 16000;

std::expected<std::vector<std::string>, std::string> ListCaptureDevices();

/// Where the listening loop gets 16 kHz mono audio from.
class AudioSource {
public:
    virtual ~AudioSource() = default;
    /// Waits up to timeout for audio, then returns everything queued (maybe empty).
    virtual std::vector<float> Read(std::chrono::milliseconds timeout) = 0;
    /// Drops queued audio, e.g. our own TTS output picked up while speaking.
    virtual void Flush() = 0;
    /// True once a finite source (a file) has nothing more to give.
    [[nodiscard]] virtual bool Finished() const { return false; }
};

/// Always-on microphone. The device callback appends into a bounded queue
/// that the consumer drains with Read().
class Microphone final : public AudioSource {
public:
    static std::expected<std::unique_ptr<Microphone>, std::string> Open(int deviceIndex);
    ~Microphone() override;
    Microphone(const Microphone&) = delete;
    Microphone& operator=(const Microphone&) = delete;

    std::vector<float> Read(std::chrono::milliseconds timeout) override;
    void Flush() override;

private:
    struct Impl;
    explicit Microphone(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

/// Keeps the default speaker open, playing silence, for as long as it lives.
/// The Windows echo canceller needs an active output stream to listen to.
class SilentStream {
public:
    static std::expected<std::unique_ptr<SilentStream>, std::string> Open();
    ~SilentStream();
    SilentStream(const SilentStream&) = delete;
    SilentStream& operator=(const SilentStream&) = delete;

    struct Impl;

private:
    explicit SilentStream(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

/// Plays back recorded audio as if it were the microphone (--listen-file):
/// each Read hands over the next `timeout` worth of samples, at real-time
/// pace unless realTime is false. Flush drops nothing, so the file simply
/// waits while the assistant talks, like a person would. A few seconds of
/// silence follow the recording so its last utterance ends.
class AudioFile final : public AudioSource {
public:
    AudioFile(std::vector<float> pcm16k, bool realTime);
    /// Any WAV/MP3/FLAC, mixed to mono and resampled to 16 kHz.
    static std::expected<std::unique_ptr<AudioFile>, std::string> Load(const std::filesystem::path& file);

    std::vector<float> Read(std::chrono::milliseconds timeout) override;
    void Flush() override {}
    [[nodiscard]] bool Finished() const override { return pos_ >= pcm_.size(); }

    static constexpr std::size_t kLeadIn = kCaptureRate;  // 1 s of silence before the recording

private:
    std::vector<float> pcm_;
    std::size_t pos_ = 0;
    bool realTime_;
};

/// Writes 16 kHz mono audio as a 16-bit PCM WAV (--save-utterances).
std::expected<void, std::string> SaveWav16k(const std::filesystem::path& file, std::span<const float> pcm);

/// Linear resampling of mono audio (exposed for tests).
std::vector<float> Resample(std::span<const float> pcm, std::uint32_t from, std::uint32_t to);

/// Blocking playback helpers.
namespace speaker {
/// Blocks until played, or until *cancel becomes true (barge-in).
std::expected<void, std::string> Play(std::span<const float> mono, std::uint32_t sampleRate,
                                      const std::atomic<bool>* cancel = nullptr);
std::expected<void, std::string> PlayFile(const std::filesystem::path& wav, const std::atomic<bool>* cancel = nullptr);
/// Loads any WAV/MP3/FLAC as mono float32 at its native rate.
std::expected<std::vector<float>, std::string> LoadMono(const std::filesystem::path& file, std::uint32_t& sampleRate);
/// A short sine chirp with a fade, used as the "I'm listening" cue.
std::vector<float> Chime(std::initializer_list<float> hz, std::chrono::milliseconds each, std::uint32_t sampleRate);
}  // namespace speaker

}  // namespace hc
