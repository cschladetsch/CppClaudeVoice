#include "Config.hpp"
#include "TestUtil.hpp"

#include <gtest/gtest.h>

#include <array>
#include <filesystem>
#include <fstream>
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
    EXPECT_TRUE(c->model.empty());
    EXPECT_FALSE(c->serverFallbacks);
    EXPECT_EQ(c->sttModel, "base.en");
    EXPECT_EQ(c->tts, hc::TtsEngine::Piper);
}

TEST(Config, ParsesValuesBothForms) {
    auto c = Parse({"--model", "model-b", "--stt-model=small.en", "--silence-ms", "600", "--tts", "espeak",
                    "--follow-up", "--no-fallbacks", "--vad-threshold", "0.02"});
    ASSERT_TRUE(c) << c.error();
    EXPECT_EQ(c->model, "model-b");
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
    EXPECT_FALSE(Parse({"--follow-up-seconds", "0"}));
    EXPECT_FALSE(Parse({"--history-turns", "lots"}));
}

TEST(Config, ConversationOptions) {
    auto d = Parse({});
    ASSERT_TRUE(d) << d.error();
    EXPECT_TRUE(d->followUp);  // conversations carry on without the wake word by default
    EXPECT_EQ(d->followUpTimeout.count(), 10);
    EXPECT_EQ(d->historyTurns, 20u);
    auto c = Parse({"--no-follow-up", "--follow-up-seconds", "15", "--history-turns=0"});
    ASSERT_TRUE(c) << c.error();
    EXPECT_FALSE(c->followUp);
    EXPECT_EQ(c->followUpTimeout.count(), 15);
    EXPECT_EQ(c->historyTurns, 0u);

    auto fileArgs = hc::ConfigFileArgs(R"({"follow-up": false, "history-turns": 6})");
    ASSERT_TRUE(fileArgs) << fileArgs.error();
    const std::vector<std::string_view> views(fileArgs->begin(), fileArgs->end());
    auto f = hc::ParseCommandLine(views);
    ASSERT_TRUE(f) << f.error();
    EXPECT_FALSE(f->followUp);
    EXPECT_EQ(f->historyTurns, 6u);
}

TEST(Config, ReadyPhrase) {
    auto d = Parse({});
    ASSERT_TRUE(d) << d.error();
    EXPECT_EQ(d->readyPhrase, "I am ready");
    auto c = Parse({"--ready", "At your service"});
    ASSERT_TRUE(c) << c.error();
    EXPECT_EQ(c->readyPhrase, "At your service");
    auto off = Parse({"--no-ready"});
    ASSERT_TRUE(off) << off.error();
    EXPECT_TRUE(off->readyPhrase.empty());

    for (const char* json : {R"({"ready": false})", R"({"ready": ""})"}) {
        auto fileArgs = hc::ConfigFileArgs(json);
        ASSERT_TRUE(fileArgs) << fileArgs.error();
        const std::vector<std::string_view> views(fileArgs->begin(), fileArgs->end());
        auto f = hc::ParseCommandLine(views);
        ASSERT_TRUE(f) << f.error();
        EXPECT_TRUE(f->readyPhrase.empty()) << json;
    }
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
    EXPECT_FALSE(Parse({"--llm", "anthropic"}));  // no built-in model: you name one
    auto c = Parse({"--llm", "anthropic", "--model", "model-a", "--fallbacks"});
    ASSERT_TRUE(c) << c.error();
    EXPECT_EQ(c->llm, hc::LlmBackend::Anthropic);
    EXPECT_TRUE(c->serverFallbacks);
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
    EXPECT_EQ(c->wakeWords, std::vector<std::string>{"computer"});
    EXPECT_TRUE(c->skills);
    EXPECT_EQ(c->units, hc::Units::Auto);
    c = Parse({"--wake-word", "ok jarvis", "--location", "Sydney", "--units", "imperial", "--actions", "a.json",
               "--no-skills"});
    ASSERT_TRUE(c) << c.error();
    EXPECT_EQ(c->wakeWords, std::vector<std::string>{"ok jarvis"});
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
}

// A small local model read "you cannot act or know live data" as "refuse
// things" and turned down "what are penises for?". The prompt must lead with
// answering, name the sensitive-but-ordinary topics, and scope the limit to
// actions and live data only.
TEST(Config, SystemPromptDoesNotInviteOverRefusal) {
    const std::string_view p = hc::kDefaultSystemPrompt;
    for (auto topic : {"health", "anatomy", "sex", "reproduction", "medicine"}) {
        EXPECT_NE(p.find(topic), std::string_view::npos) << topic;
    }
    EXPECT_NE(p.find("don't refuse"), std::string_view::npos);
    const auto answer = p.find("Answer any general-knowledge question");
    const auto limit = p.find("One limit");
    ASSERT_NE(answer, std::string_view::npos);
    ASSERT_NE(limit, std::string_view::npos);
    EXPECT_LT(answer, limit);  // the permission comes before the restriction
    EXPECT_EQ(p.find("I don't answer"), std::string_view::npos);
}

TEST(Config, SeveralWakeWordsAndLists) {
    auto c = Parse({"--wake-word", "hey computer|ok jarvis", "--wake-word", "computer", "--skills", "timer, clock",
                    "--disable-skills", "open", "--acks", "Yes?|Go ahead.", "--no-chime", "--plugins", "p"});
    ASSERT_TRUE(c) << c.error();
    EXPECT_EQ(c->wakeWords, (std::vector<std::string>{"hey computer", "ok jarvis", "computer"}));
    EXPECT_EQ(c->onlySkills, (std::vector<std::string>{"timer", "clock"}));
    EXPECT_EQ(c->disabledSkills, std::vector<std::string>{"open"});
    EXPECT_EQ(c->acknowledgements, (std::vector<std::string>{"Yes?", "Go ahead."}));
    EXPECT_FALSE(c->chime);
    EXPECT_EQ(c->pluginDir, std::filesystem::path{"p"});
    c = Parse({"--acks", "none"});
    ASSERT_TRUE(c);
    EXPECT_TRUE(c->acknowledgements.empty());
    EXPECT_FALSE(hc::Config{}.acknowledgements.empty());
}

TEST(Config, FileOptionsThenCommandLine) {
    auto fileArgs = hc::ConfigFileArgs(R"({
        "_comment": "ignored",
        "wake-word": ["hey computer", "ok jarvis"],
        "location": "Sydney",
        "ollama-ctx": 4096,
        "follow-up": true,
        "chime": false,
        "acks": ["Yes?", "Sir?"],
        "disable-skills": ["open"]
    })");
    ASSERT_TRUE(fileArgs) << fileArgs.error();
    const std::vector<std::string_view> views(fileArgs->begin(), fileArgs->end());
    auto base = hc::ParseCommandLine(views);
    ASSERT_TRUE(base) << base.error();
    EXPECT_EQ(base->wakeWords, (std::vector<std::string>{"hey computer", "ok jarvis"}));
    EXPECT_EQ(base->location, "Sydney");
    EXPECT_EQ(base->ollamaContext, 4096);
    EXPECT_TRUE(base->followUp);
    EXPECT_FALSE(base->chime);

    // The command line replaces lists from the file rather than adding to them.
    const std::array<std::string_view, 2> cli{"--wake-word", "hey friday"};
    auto final = hc::ParseCommandLine(cli, *base);
    ASSERT_TRUE(final) << final.error();
    EXPECT_EQ(final->wakeWords, std::vector<std::string>{"hey friday"});
    EXPECT_EQ(final->acknowledgements, (std::vector<std::string>{"Yes?", "Sir?"}));
    EXPECT_EQ(final->location, "Sydney");

    EXPECT_FALSE(hc::ConfigFileArgs("[1,2]"));
    EXPECT_FALSE(hc::ConfigFileArgs(R"({"location": null})"));
}

TEST(Config, SkillSettingsFromObjects) {
    auto fileArgs = hc::ConfigFileArgs(R"({
        "home-assistant": {"url": "http://ha.local:8123", "token": "abc"},
        "routines": {"good morning": ["what time is it", "what's the news"]},
        "focus": {"minutes": 50, "mute": false, "_note": "skipped"}
    })");
    ASSERT_TRUE(fileArgs) << fileArgs.error();
    const std::vector<std::string_view> views(fileArgs->begin(), fileArgs->end());
    auto c = hc::ParseCommandLine(views);
    ASSERT_TRUE(c) << c.error();
    EXPECT_EQ(hc::Setting(*c, "home-assistant.url"), "http://ha.local:8123");
    EXPECT_EQ(hc::Setting(*c, "home-assistant.missing", "dflt"), "dflt");
    EXPECT_EQ(hc::SettingList(*c, "routines.good morning"),
              (std::vector<std::string>{"what time is it", "what's the news"}));
    EXPECT_EQ(hc::SettingInt(*c, "focus.minutes", 25), 50);
    EXPECT_FALSE(hc::SettingFlag(*c, "focus.mute", true));
    EXPECT_TRUE(hc::Setting(*c, "focus._note").empty());
    const auto routines = hc::SettingsUnder(*c, "routines");
    ASSERT_EQ(routines.size(), 1u);
    EXPECT_EQ(routines[0].first, "good morning");

    const std::array<std::string_view, 2> cli{"--set", "focus.minutes=15"};
    auto final = hc::ParseCommandLine(cli, *c);
    ASSERT_TRUE(final);
    EXPECT_EQ(hc::SettingInt(*final, "focus.minutes", 25), 15);
    const std::array<std::string_view, 2> bad{"--set", "novalue"};
    EXPECT_FALSE(hc::ParseCommandLine(bad));
}

TEST(Config, Personas) {
    auto c = Parse({});
    ASSERT_TRUE(c);
    EXPECT_EQ(c->systemPrompt, hc::kDefaultSystemPrompt);
    c = Parse({"--persona", "adult"});
    ASSERT_TRUE(c);
    EXPECT_EQ(c->systemPrompt, hc::kAdultSystemPrompt);
    EXPECT_NE(c->systemPrompt.find("uncensored"), std::string::npos);
    EXPECT_NE(c->systemPrompt.find("never pretend"), std::string::npos);  // still no fake actions
    c = Parse({"--persona", "adult", "--system", "be a pirate"});
    ASSERT_TRUE(c);
    EXPECT_EQ(c->systemPrompt, "be a pirate");
    EXPECT_FALSE(Parse({"--persona", "evil"}));

    hc::test::TempDir dir;
    const auto file = dir.path() / "prompt.txt";
    std::ofstream{file} << "from a file";
    c = Parse({"--system-file", file.string()});
    ASSERT_TRUE(c) << c.error();
    EXPECT_EQ(c->systemPrompt, "from a file");
    EXPECT_FALSE(Parse({"--system-file", (dir.path() / "missing.txt").string()}));

    // From the options file, then overridden on the command line.
    auto fileArgs = hc::ConfigFileArgs(R"({"persona": "adult"})");
    ASSERT_TRUE(fileArgs);
    const std::vector<std::string_view> views(fileArgs->begin(), fileArgs->end());
    auto base = hc::ParseCommandLine(views);
    ASSERT_TRUE(base);
    EXPECT_EQ(base->systemPrompt, hc::kAdultSystemPrompt);
    const std::array<std::string_view, 2> cli{"--persona", "default"};
    auto final = hc::ParseCommandLine(cli, *base);
    ASSERT_TRUE(final);
    EXPECT_EQ(final->systemPrompt, hc::kDefaultSystemPrompt);
}
