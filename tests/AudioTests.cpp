#include "Audio.hpp"

#include "TestUtil.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>

namespace {

// Writes a 16-bit PCM WAV so the decoder can be tested without fixtures.
void WriteWav(const std::filesystem::path& path, std::uint32_t rate, std::uint16_t channels,
              const std::vector<std::int16_t>& interleaved) {
    std::ofstream out(path, std::ios::binary);
    auto u32 = [&](std::uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
    auto u16 = [&](std::uint16_t v) { out.write(reinterpret_cast<const char*>(&v), 2); };
    const auto dataBytes = static_cast<std::uint32_t>(interleaved.size() * 2);
    out.write("RIFF", 4);
    u32(36 + dataBytes);
    out.write("WAVEfmt ", 8);
    u32(16);
    u16(1);
    u16(channels);
    u32(rate);
    u32(rate * channels * 2);
    u16(static_cast<std::uint16_t>(channels * 2));
    u16(16);
    out.write("data", 4);
    u32(dataBytes);
    out.write(reinterpret_cast<const char*>(interleaved.data()), dataBytes);
}

}  // namespace

TEST(Chime, LengthAndLevel) {
    const auto tone = hc::speaker::Chime({440.0f, 660.0f}, std::chrono::milliseconds{100}, 24000);
    EXPECT_EQ(tone.size(), 2u * 2400u);
    float peak = 0.0f;
    for (float s : tone) peak = std::max(peak, std::abs(s));
    EXPECT_GT(peak, 0.2f);
    EXPECT_LE(peak, 0.25f);
    // Faded in and out so it doesn't click.
    EXPECT_NEAR(tone.front(), 0.0f, 1e-3f);
    EXPECT_NEAR(tone.back(), 0.0f, 1e-2f);
}

TEST(LoadMono, DownmixesStereoAndReportsRate) {
    hc::test::TempDir dir;
    const auto wav = dir.path() / "stereo.wav";
    std::vector<std::int16_t> pcm;
    for (int i = 0; i < 2205; ++i) {
        pcm.push_back(16384);   // left  = +0.5
        pcm.push_back(-16384);  // right = -0.5
    }
    WriteWav(wav, 22050, 2, pcm);

    std::uint32_t rate = 0;
    auto mono = hc::speaker::LoadMono(wav, rate);
    ASSERT_TRUE(mono) << mono.error();
    EXPECT_EQ(rate, 22050u);
    EXPECT_EQ(mono->size(), 2205u);
    EXPECT_NEAR((*mono)[100], 0.0f, 1e-3f);  // +0.5 and -0.5 average to silence
}

TEST(LoadMono, MissingFileIsAnError) {
    std::uint32_t rate = 0;
    EXPECT_FALSE(hc::speaker::LoadMono("no-such-file.wav", rate));
}
