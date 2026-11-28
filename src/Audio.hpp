#pragma once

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

/// Always-on microphone. The device callback appends into a bounded queue
/// that the consumer drains with Read().
class Microphone {
public:
    static std::expected<std::unique_ptr<Microphone>, std::string> Open(int deviceIndex);
    ~Microphone();
    Microphone(const Microphone&) = delete;
    Microphone& operator=(const Microphone&) = delete;

    /// Waits up to timeout for audio, then returns everything queued (maybe empty).
    std::vector<float> Read(std::chrono::milliseconds timeout);

    /// Drops queued audio, e.g. our own TTS output picked up while speaking.
    void Flush();

private:
    struct Impl;
    explicit Microphone(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

/// Blocking playback helpers.
namespace speaker {
std::expected<void, std::string> Play(std::span<const float> mono, std::uint32_t sampleRate);
std::expected<void, std::string> PlayFile(const std::filesystem::path& wav);
/// Loads any WAV/MP3/FLAC as mono float32 at its native rate.
std::expected<std::vector<float>, std::string> LoadMono(const std::filesystem::path& file, std::uint32_t& sampleRate);
/// A short sine chirp with a fade, used as the "I'm listening" cue.
std::vector<float> Chime(std::initializer_list<float> hz, std::chrono::milliseconds each, std::uint32_t sampleRate);
}  // namespace speaker

}  // namespace hc
