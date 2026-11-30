#include "Segmenter.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <numbers>
#include <random>
#include <vector>

namespace {

constexpr std::uint32_t kRate = 16000;

std::vector<float> Noise(double seconds, float amplitude, unsigned seed = 1) {
    std::mt19937 rng{seed};
    std::uniform_real_distribution<float> d{-amplitude, amplitude};
    std::vector<float> v(static_cast<std::size_t>(seconds * kRate));
    for (auto& s : v) s = d(rng);
    return v;
}

std::vector<float> Tone(double seconds, float amplitude) {
    std::vector<float> v(static_cast<std::size_t>(seconds * kRate));
    for (std::size_t i = 0; i < v.size(); ++i) {
        v[i] = amplitude * static_cast<float>(std::sin(2 * std::numbers::pi * 220.0 * static_cast<double>(i) / kRate));
    }
    return v;
}

std::vector<float> Concat(std::initializer_list<std::vector<float>> parts) {
    std::vector<float> out;
    for (const auto& p : parts) out.insert(out.end(), p.begin(), p.end());
    return out;
}

}  // namespace

TEST(Segmenter, SilenceProducesNothing) {
    hc::Segmenter seg;
    EXPECT_TRUE(seg.Push(Noise(5.0, 0.001f)).empty());
    EXPECT_FALSE(seg.InSpeech());
}

TEST(Segmenter, DetectsOneUtteranceWithPreRoll) {
    hc::Segmenter seg;
    const auto audio = Concat({Noise(1.0, 0.001f), Tone(1.5, 0.3f), Noise(1.5, 0.001f, 2)});
    std::vector<std::vector<float>> got;
    // Feed in uneven chunks, as the microphone would.
    for (std::size_t i = 0; i < audio.size(); i += 1234) {
        const auto n = std::min<std::size_t>(1234, audio.size() - i);
        for (auto& u : seg.Push(std::span{audio}.subspan(i, n))) got.push_back(std::move(u));
    }
    ASSERT_EQ(got.size(), 1u);
    const double seconds = static_cast<double>(got[0].size()) / kRate;
    const double preRoll = std::chrono::duration<double>(hc::SegmenterConfig{}.preRoll).count();
    EXPECT_GT(seconds, 1.5);                  // speech + pre-roll
    EXPECT_LT(seconds, 1.5 + preRoll + 0.4);  // trailing silence trimmed to ~200 ms
}

TEST(Segmenter, ShortClickIsDiscarded) {
    hc::Segmenter seg;
    const auto audio = Concat({Noise(1.0, 0.001f), Tone(0.06, 0.5f), Noise(2.0, 0.001f, 3)});
    EXPECT_TRUE(seg.Push(audio).empty());
}

TEST(Segmenter, SplitsTwoUtterances) {
    hc::Segmenter seg;
    const auto audio = Concat({Noise(0.5, 0.001f), Tone(0.8, 0.3f), Noise(1.2, 0.001f, 4), Tone(0.8, 0.3f),
                               Noise(1.2, 0.001f, 5)});
    EXPECT_EQ(seg.Push(audio).size(), 2u);
}

TEST(Segmenter, MaxLengthForcesCut) {
    hc::SegmenterConfig cfg;
    cfg.maxUtterance = std::chrono::milliseconds{2000};
    hc::Segmenter seg{cfg};
    const auto out = seg.Push(Concat({Noise(0.5, 0.001f), Tone(5.0, 0.3f)}));
    // Cut at the cap; an unbroken constant tone is then learned as noise.
    ASSERT_EQ(out.size(), 1u);
    const double preRoll = std::chrono::duration<double>(cfg.preRoll).count();
    EXPECT_LE(out[0].size(), static_cast<std::size_t>((2.0 + preRoll + 0.1) * kRate));
}

TEST(Segmenter, ResetDropsPartialUtterance) {
    hc::Segmenter seg;
    seg.Push(Concat({Noise(0.5, 0.001f), Tone(0.5, 0.3f)}));
    EXPECT_TRUE(seg.InSpeech());
    seg.Reset();
    EXPECT_FALSE(seg.InSpeech());
    EXPECT_TRUE(seg.Push(Noise(1.5, 0.001f, 6)).empty());
}

TEST(Segmenter, NoiseFloorTracksAmbientLevel) {
    hc::Segmenter quiet, loud;
    quiet.Push(Noise(2.0, 0.001f));
    loud.Push(Noise(2.0, 0.02f));
    EXPECT_LT(quiet.NoiseFloor(), loud.NoiseFloor());
    EXPECT_GT(loud.Threshold(), quiet.Threshold());
    // Steady background hiss above minThreshold never counts as speech...
    EXPECT_FALSE(loud.InSpeech());
    // ...but speech over it still does.
    EXPECT_EQ(loud.Push(Concat({Tone(1.0, 0.3f), Noise(1.5, 0.02f, 7)})).size(), 1u);
}

TEST(Segmenter, AdaptsToNoiseThatStartsLater) {
    hc::SegmenterConfig cfg;
    cfg.maxUtterance = std::chrono::milliseconds{3000};
    hc::Segmenter seg{cfg};
    seg.Push(Noise(1.0, 0.001f));
    // A fan switches on: at most one forced cut, then it is learned as noise.
    const auto out = seg.Push(Noise(12.0, 0.05f, 8));
    EXPECT_LE(out.size(), 1u);
    EXPECT_FALSE(seg.InSpeech());
}

TEST(Segmenter, FixedThresholdOverridesAdaptiveFloor) {
    hc::SegmenterConfig cfg;
    cfg.fixedThreshold = 0.5f;
    hc::Segmenter seg{cfg};
    EXPECT_FLOAT_EQ(seg.Threshold(), 0.5f);
    EXPECT_TRUE(seg.Push(Concat({Noise(0.5, 0.001f), Tone(1.0, 0.3f), Noise(1.5, 0.001f)})).empty());
}

TEST(Segmenter, RmsOfKnownSignals) {
    EXPECT_FLOAT_EQ(hc::Segmenter::Rms({}), 0.0f);
    const std::vector<float> square{0.5f, -0.5f, 0.5f, -0.5f};
    EXPECT_FLOAT_EQ(hc::Segmenter::Rms(square), 0.5f);
    EXPECT_NEAR(hc::Segmenter::Rms(Tone(1.0, 1.0f)), 1.0 / std::sqrt(2.0), 1e-3);
}
