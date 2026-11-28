#include "Config.hpp"

#include <gtest/gtest.h>

#include <vector>

namespace {
std::expected<hc::Config, std::string> Parse(std::vector<std::string_view> args) {
    return hc::ParseCommandLine(args);
}
}  // namespace

TEST(Config, Defaults) {
    auto c = Parse({});
    ASSERT_TRUE(c);
    EXPECT_EQ(c->llm, hc::LlmBackend::DeepSeek);
    EXPECT_EQ(c->ollamaModel, "deepseek-r1:8b");
    EXPECT_EQ(c->ollamaUrl, "http://127.0.0.1:11434");
    EXPECT_FALSE(c->think);
    EXPECT_EQ(c->model, "anthropic-opus-5-5");
    EXPECT_EQ(c->sttModel, "base.en");
    EXPECT_EQ(c->tts, hc::TtsEngine::Piper);
}

TEST(Config, ParsesValuesBothForms) {
    auto c = Parse({"--model", "anthropic-sonnet-5-5", "--stt-model=small.en", "--silence-ms", "600", "--tts", "espeak",
                    "--follow-up", "--no-fallbacks", "--vad-threshold", "0.02"});
    ASSERT_TRUE(c) << c.error();
    EXPECT_EQ(c->model, "anthropic-sonnet-5-5");
    EXPECT_EQ(c->sttModel, "small.en");
    EXPECT_EQ(c->silenceHangover.count(), 600);
    EXPECT_EQ(c->tts, hc::TtsEngine::Espeak);
    EXPECT_TRUE(c->followUp);
    EXPECT_FALSE(c->serverFallbacks);
    EXPECT_FLOAT_EQ(c->vadThreshold, 0.02f);
}

TEST(Config, Errors) {
    EXPECT_FALSE(Parse({"--bogus"}));
    EXPECT_FALSE(Parse({"--model"}));
    EXPECT_FALSE(Parse({"--threads", "x"}));
    EXPECT_FALSE(Parse({"--effort", "extreme"}));
    EXPECT_FALSE(Parse({"--silence-ms", "0"}));
    EXPECT_FALSE(Parse({"--follow-up=yes"}));
}

TEST(Config, HelpAndPaths) {
    auto c = Parse({"-h", "--model-home", "/tmp/models", "--piper-exe=/opt/piper"});
    ASSERT_TRUE(c) << c.error();
    EXPECT_TRUE(c->showHelp);
    EXPECT_EQ(c->modelHome->generic_string(), "/tmp/models");
    EXPECT_EQ(c->piperExe->generic_string(), "/opt/piper");
}

TEST(Config, UsageMentionsEveryValuedOption) {
    const auto usage = hc::Usage();
    for (auto opt : {"--llm", "--ollama-model", "--ollama-url", "--think", "--model", "--effort", "--stt-model", "--wake-model", "--tts", "--voice", "--device",
                     "--model-home", "--text"}) {
        EXPECT_NE(usage.find(opt), std::string::npos) << opt;
    }
}

TEST(Env, SetAndGetRoundTrip) {
    ASSERT_TRUE(hc::SetEnv("HC_TEST_VAR", "value"));
    EXPECT_EQ(hc::GetEnv("HC_TEST_VAR"), "value");
    ASSERT_TRUE(hc::SetEnv("HC_TEST_VAR", ""));
    EXPECT_FALSE(hc::GetEnv("HC_TEST_VAR"));  // empty counts as unset
}

TEST(Config, LlmSelection) {
    auto c = Parse({"--llm", "anthropic"});
    ASSERT_TRUE(c);
    EXPECT_EQ(c->llm, hc::LlmBackend::Anthropic);
    c = Parse({"--llm=deepseek", "--ollama-model", "deepseek-r1:14b", "--ollama-url", "http://box:11434/", "--think"});
    ASSERT_TRUE(c) << c.error();
    EXPECT_EQ(c->llm, hc::LlmBackend::DeepSeek);
    EXPECT_EQ(c->ollamaModel, "deepseek-r1:14b");
    EXPECT_EQ(c->ollamaUrl, "http://box:11434");  // trailing slash trimmed
    EXPECT_TRUE(c->think);
    EXPECT_FALSE(Parse({"--llm", "gpt"}));
    EXPECT_FALSE(Parse({"--ollama-ctx", "0"}));
}

TEST(Config, WakeWordAndSkills) {
    auto c = Parse({});
    ASSERT_TRUE(c);
    EXPECT_EQ(c->wakeWord, "hey computer");
    EXPECT_TRUE(c->skills);
    EXPECT_EQ(c->units, hc::Units::Auto);
    c = Parse({"--wake-word", "ok jarvis", "--location", "Sydney", "--units", "imperial", "--actions", "a.json",
               "--no-skills"});
    ASSERT_TRUE(c) << c.error();
    EXPECT_EQ(c->wakeWord, "ok jarvis");
    EXPECT_EQ(c->location, "Sydney");
    EXPECT_EQ(c->units, hc::Units::Imperial);
    EXPECT_EQ(c->actionsFile, std::filesystem::path{"a.json"});
    EXPECT_FALSE(c->skills);
    EXPECT_FALSE(Parse({"--wake-word", "hey r2d2"}));
    EXPECT_FALSE(Parse({"--units", "kelvin"}));
}

TEST(Config, SystemPromptForbidsPretendActions) {
    const std::string_view p = hc::kDefaultSystemPrompt;
    EXPECT_NE(p.find("never pretend"), std::string_view::npos);
    EXPECT_EQ(p.find("Hey Computer"), std::string_view::npos);
}
