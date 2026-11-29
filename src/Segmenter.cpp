#include "Segmenter.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace hc {
namespace {
std::size_t Frames(std::chrono::milliseconds span, std::chrono::milliseconds frame) {
    return std::max<std::size_t>(1, static_cast<std::size_t>((span + frame - std::chrono::milliseconds{1}) / frame));
}
}  // namespace

Segmenter::Segmenter(SegmenterConfig cfg)
    : cfg_(cfg),
      frameLen_(static_cast<std::size_t>(cfg.sampleRate * cfg.frame.count() / 1000)),
      preRollFrames_(Frames(cfg.preRoll, cfg.frame)),
      hangoverFrames_(Frames(cfg.hangover, cfg.frame)),
      minSpeechFrames_(Frames(cfg.minSpeech, cfg.frame)),
      maxFrames_(Frames(cfg.maxUtterance, cfg.frame)),
      calibrationLeft_(cfg.fixedThreshold > 0.0f ? 0 : Frames(cfg.calibration, cfg.frame)) {
    pending_.reserve(frameLen_);
}

float Segmenter::Rms(std::span<const float> frame) {
    if (frame.empty()) return 0.0f;
    const double sum = std::transform_reduce(frame.begin(), frame.end(), 0.0, std::plus<>{},
                                             [](float s) { return static_cast<double>(s) * s; });
    return static_cast<float>(std::sqrt(sum / static_cast<double>(frame.size())));
}

float Segmenter::Threshold() const {
    if (cfg_.fixedThreshold > 0.0f) return cfg_.fixedThreshold;
    return std::max(cfg_.minThreshold, std::max(floor_, 0.0f) * cfg_.floorRatio);
}

std::vector<std::vector<float>> Segmenter::Push(std::span<const float> pcm) {
    std::vector<std::vector<float>> out;
    while (!pcm.empty()) {
        const std::size_t take = std::min(frameLen_ - pending_.size(), pcm.size());
        pending_.insert(pending_.end(), pcm.begin(), pcm.begin() + static_cast<std::ptrdiff_t>(take));
        pcm = pcm.subspan(take);
        if (pending_.size() == frameLen_) {
            ProcessFrame(pending_, out);
            pending_.clear();
        }
    }
    return out;
}

void Segmenter::ProcessFrame(std::span<const float> frame, std::vector<std::vector<float>>& out) {
    const float rms = Rms(frame);

    // Calibrate on the first frames: whatever is there before anyone speaks
    // is the room's noise, even if it is above minThreshold.
    if (calibrationLeft_ > 0) {
        --calibrationLeft_;
        floor_ = floor_ < 0.0f ? rms : floor_ + 0.25f * (rms - floor_);
        preRoll_.emplace_back(frame.begin(), frame.end());
        if (preRoll_.size() > preRollFrames_) preRoll_.pop_front();
        return;
    }

    const bool voiced = rms > Threshold();

    if (!inSpeech_) {
        if (!voiced) {
            // Track ambient noise: fast to fall, slow to rise.
            if (floor_ < 0.0f) floor_ = rms;
            else floor_ += (rms < floor_ ? 0.2f : 0.02f) * (rms - floor_);
            preRoll_.emplace_back(frame.begin(), frame.end());
            if (preRoll_.size() > preRollFrames_) preRoll_.pop_front();
            return;
        }
        inSpeech_ = true;
        voiced_ = silent_ = 0;
        frames_ = 0;
        current_.clear();
        for (const auto& f : preRoll_) current_.insert(current_.end(), f.begin(), f.end());
        preRoll_.clear();
    }

    current_.insert(current_.end(), frame.begin(), frame.end());
    ++frames_;
    rmsSum_ += rms;
    if (voiced) {
        ++voiced_;
        silent_ = 0;
    } else {
        ++silent_;
    }
    if (silent_ >= hangoverFrames_) {
        Finish(out);
    } else if (frames_ >= maxFrames_) {
        // Nobody talks for maxUtterance without pausing: this is most likely a
        // new steady noise source (fan, TV). Lift the floor above it.
        const float mean = rmsSum_ / static_cast<float>(frames_);
        floor_ = std::max(floor_, 1.1f * mean / cfg_.floorRatio);
        Finish(out);
    }
}

void Segmenter::Finish(std::vector<std::vector<float>>& out) {
    if (voiced_ >= minSpeechFrames_) {
        // Keep ~200 ms of the trailing silence; whisper likes a soft ending.
        const std::size_t keepSilent = std::min(silent_, std::size_t{7});
        const std::size_t drop = (silent_ - keepSilent) * frameLen_;
        current_.resize(current_.size() - std::min(drop, current_.size()));
        out.push_back(std::move(current_));
    }
    current_ = {};
    inSpeech_ = false;
    voiced_ = silent_ = frames_ = 0;
    rmsSum_ = 0.0f;
}

void Segmenter::SetHangover(std::chrono::milliseconds hangover) {
    cfg_.hangover = hangover;
    hangoverFrames_ = Frames(hangover, cfg_.frame);
}

void Segmenter::Reset() {
    pending_.clear();
    preRoll_.clear();
    current_.clear();
    inSpeech_ = false;
    voiced_ = silent_ = frames_ = 0;
    rmsSum_ = 0.0f;
}

}  // namespace hc
