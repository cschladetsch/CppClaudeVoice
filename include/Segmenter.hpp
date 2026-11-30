#pragma once

#include <chrono>
#include <cstdint>
#include <deque>
#include <span>
#include <vector>

namespace hc {

struct SegmenterConfig {
    std::uint32_t sampleRate = 16000;
    std::chrono::milliseconds frame{30};
    std::chrono::milliseconds preRoll{500};        // audio kept from before speech onset (300 clipped "Computer")
    std::chrono::milliseconds hangover{800};       // trailing silence that ends an utterance
    std::chrono::milliseconds minSpeech{250};      // shorter bursts are discarded as clicks
    std::chrono::milliseconds maxUtterance{20000};
    std::chrono::milliseconds calibration{450};    // initial audio assumed to be room noise
    float fixedThreshold = 0.0f;                   // > 0 disables the adaptive floor
    float floorRatio = 3.0f;                       // speech = rms > floor * ratio
    float minThreshold = 0.006f;                   // never trigger below this RMS
};

/// Energy-based voice activity segmenter. Feed it 16 kHz mono PCM; it emits
/// whole utterances. The noise floor tracks ambient level while idle.
class Segmenter {
public:
    explicit Segmenter(SegmenterConfig cfg = {});

    /// Returns any utterances completed by this chunk.
    std::vector<std::vector<float>> Push(std::span<const float> pcm);
    void Reset();
    /// Trailing silence that ends an utterance from now on.
    void SetHangover(std::chrono::milliseconds hangover);

    [[nodiscard]] bool InSpeech() const { return inSpeech_; }
    /// The utterance still being collected (empty when not in speech).
    [[nodiscard]] std::span<const float> Current() const { return current_; }
    [[nodiscard]] float NoiseFloor() const { return floor_; }
    [[nodiscard]] float Threshold() const;

    static float Rms(std::span<const float> frame);

private:
    void ProcessFrame(std::span<const float> frame, std::vector<std::vector<float>>& out);
    void Finish(std::vector<std::vector<float>>& out);

    SegmenterConfig cfg_;
    std::size_t frameLen_;
    std::size_t preRollFrames_;
    std::size_t hangoverFrames_;
    std::size_t minSpeechFrames_;
    std::size_t maxFrames_;
    std::size_t calibrationLeft_;

    std::vector<float> pending_;                 // partial frame
    std::deque<std::vector<float>> preRoll_;
    std::vector<float> current_;
    bool inSpeech_ = false;
    std::size_t voiced_ = 0;
    std::size_t silent_ = 0;
    std::size_t frames_ = 0;
    float floor_ = -1.0f;                        // < 0 until first frame
    float rmsSum_ = 0.0f;                        // over the current utterance
};

}  // namespace hc
