#include "Tts.hpp"

#include <gtest/gtest.h>

#include "TestUtil.hpp"

#include <cstdint>
#include <fstream>
#include <mutex>
#include <vector>

TEST(SpeakableText, StripsMarkdown) {
    EXPECT_EQ(hc::SpeakableText("**bold** and `code` # heading"), "bold and code  heading");
}

TEST(SpeakableText, NewlinesBecomeSentenceBreaks) {
    EXPECT_EQ(hc::SpeakableText("First line\nSecond line"), "First line. Second line");
    EXPECT_EQ(hc::SpeakableText("Done.\nNext"), "Done. Next");
}

TEST(SplitSentences, MergesShortTail) {
    const auto s = hc::SplitSentences("Paris is the capital of France. It has about two million people! Ok.");
    ASSERT_EQ(s.size(), 2u);
    EXPECT_EQ(s[0], "Paris is the capital of France.");
    EXPECT_EQ(s[1], "It has about two million people! Ok.");
}

TEST(SplitSentences, KeepsDecimalsAndAbbreviationsTogether) {
    const auto s = hc::SplitSentences("Pi is roughly 3.14159 and e is about 2.718.");
    ASSERT_EQ(s.size(), 1u);
}

TEST(SplitSentences, EmptyInput) {
    EXPECT_TRUE(hc::SplitSentences("").empty());
    EXPECT_TRUE(hc::SplitSentences("   ").empty());
}

namespace {

// Records what it was asked to render and writes no audio, so Say() never
// opens a playback device.
class RecordingSpeech final : public hc::Speech {
public:
    explicit RecordingSpeech(bool fail = false) : fail_(fail) {}
    std::vector<std::string> rendered;

protected:
    std::expected<void, std::string> Render(const std::string& sentence, const std::filesystem::path&) override {
        std::scoped_lock lock{mutex_};
        rendered.push_back(sentence);
        if (fail_) return std::unexpected("engine failed");
        return {};
    }

private:
    bool fail_;
    std::mutex mutex_;
};

}  // namespace

TEST(Speech, RendersEverySentenceInOrder) {
    RecordingSpeech speech;
    ASSERT_TRUE(speech.Say("The first sentence is here. The second sentence follows. And a third one ends it."));
    ASSERT_EQ(speech.rendered.size(), 3u);
    EXPECT_EQ(speech.rendered[0], "The first sentence is here.");
    EXPECT_EQ(speech.rendered[2], "And a third one ends it.");
}

TEST(Speech, ReportsEngineErrors) {
    RecordingSpeech speech{true};
    auto r = speech.Say("Something long enough to be a sentence.");
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error(), "engine failed");
}

TEST(Speech, SilentEngineAcceptsAnything) {
    hc::SilentSpeech speech;
    EXPECT_TRUE(speech.Say("Nothing will be heard."));
    EXPECT_TRUE(speech.Say(""));
}

namespace {

std::uint32_t WavRate(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    unsigned char h[44];
    in.read(reinterpret_cast<char*>(h), 44);
    return h[24] | h[25] << 8 | h[26] << 16 | static_cast<std::uint32_t>(h[27]) << 24;
}

}  // namespace

TEST(ScaleWavPitch, RelabelsTheSampleRate) {
    hc::test::TempDir dir;
    const auto wav = dir.path() / "a.wav";
    {
        // 44-byte header: 22050 Hz, mono, 16-bit, then 4 samples.
        const unsigned char header[44] = {'R', 'I', 'F', 'F', 44, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ',
                                          16,  0,   0,   0,   1,  0, 1, 0, 0x22, 0x56, 0, 0, 0x44, 0xac, 0, 0,
                                          2,   0,   16,  0,   'd', 'a', 't', 'a', 8, 0, 0, 0};
        std::ofstream out(wav, std::ios::binary);
        out.write(reinterpret_cast<const char*>(header), 44);
        out.write("\0\0\0\0\0\0\0\0", 8);
    }
    ASSERT_EQ(WavRate(wav), 22050u);
    ASSERT_TRUE(hc::ScaleWavPitch(wav, 0.94));
    EXPECT_EQ(WavRate(wav), 20727u);
    EXPECT_EQ(std::filesystem::file_size(wav), 52u);
    EXPECT_FALSE(hc::ScaleWavPitch(dir.path() / "missing.wav", 0.9));
}
