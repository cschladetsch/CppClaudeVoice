#include "Models.hpp"

#include "Config.hpp"
#include "TestUtil.hpp"

#include <gtest/gtest.h>

#include <fstream>

namespace fs = std::filesystem;

namespace {

// ModelManager steers CppLmmModelStore through DEEPSEEK_MODEL_HOME; restore
// it so suites don't leak state into each other.
class ModelsTest : public ::testing::Test {
protected:
    void SetUp() override { saved_ = hc::GetEnv("DEEPSEEK_MODEL_HOME"); }
    void TearDown() override { hc::SetEnv("DEEPSEEK_MODEL_HOME", saved_.value_or("")); }

    static void Touch(const fs::path& p) {
        fs::create_directories(p.parent_path());
        std::ofstream{p} << "x";
    }

    hc::test::TempDir dir_;
    std::optional<std::string> saved_;
};

}  // namespace

TEST_F(ModelsTest, ModelHomeOverrideFeedsModelStore) {
    hc::ModelManager models{dir_.path()};
    EXPECT_EQ(fs::weakly_canonical(models.Home()), fs::weakly_canonical(dir_.path()));
}

TEST_F(ModelsTest, ExistingWhisperModelIsReusedWithoutDownload) {
    hc::ModelManager models{dir_.path()};
    Touch(dir_.path() / "whisper" / "ggml-tiny.en.bin");
    auto p = models.EnsureWhisper("tiny.en");
    ASSERT_TRUE(p) << p.error();
    EXPECT_EQ(p->filename(), "ggml-tiny.en.bin");
    EXPECT_EQ(p->parent_path().filename(), "whisper");
}

TEST_F(ModelsTest, ExistingPiperVoiceIsReused) {
    hc::ModelManager models{dir_.path()};
    Touch(dir_.path() / "piper-voices" / "en_US-lessac-medium.onnx");
    Touch(dir_.path() / "piper-voices" / "en_US-lessac-medium.onnx.json");
    auto v = models.EnsurePiperVoice("en_US-lessac-medium");
    ASSERT_TRUE(v) << v.error();
    EXPECT_EQ(v->model.filename(), "en_US-lessac-medium.onnx");
    EXPECT_EQ(v->config.filename(), "en_US-lessac-medium.onnx.json");
}

TEST_F(ModelsTest, BadVoiceNameIsRejectedBeforeAnyDownload) {
    hc::ModelManager models{dir_.path()};
    EXPECT_FALSE(models.EnsurePiperVoice("lessac"));
}

TEST(ModelUrls, Whisper) {
    EXPECT_EQ(hc::ModelManager::WhisperUrl("base.en"),
              "https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-base.en.bin");
}

TEST(ModelUrls, PiperVoice) {
    EXPECT_EQ(*hc::ModelManager::PiperVoiceUrl("en_US-lessac-medium"),
              "https://huggingface.co/rhasspy/piper-voices/resolve/main/en/en_US/lessac/medium/en_US-lessac-medium.onnx");
    EXPECT_EQ(*hc::ModelManager::PiperVoiceUrl("en_GB-northern_english_male-medium"),
              "https://huggingface.co/rhasspy/piper-voices/resolve/main/en/en_GB/northern_english_male/medium/"
              "en_GB-northern_english_male-medium.onnx");
    EXPECT_FALSE(hc::ModelManager::PiperVoiceUrl("lessac"));
    EXPECT_FALSE(hc::ModelManager::PiperVoiceUrl("en_US-lessac"));
}
