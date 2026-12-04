// The utterance ring, local test cases and training's suggestions.
#include "Stt.hpp"
#include "Training.hpp"
#include "UtteranceLog.hpp"

#include <nlohmann/json.hpp>

#include <gtest/gtest.h>

#include <array>
#include <fstream>

namespace {

namespace fs = std::filesystem;
using nlohmann::json;
using E = hc::TrainingClip::Expect;

struct TempDir {
    fs::path path;
    explicit TempDir(std::string_view name) : path(fs::temp_directory_path() / std::format("hc-{}-{}", name, ::testing::UnitTest::GetInstance()->random_seed())) {
        fs::remove_all(path);
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

std::vector<float> Tone(std::size_t n = 1600) { return std::vector<float>(n, 0.1f); }

hc::UtteranceRecord Heard(bool woke, std::string question, std::optional<float> score = 0.9f, std::string heard = "") {
    hc::UtteranceRecord r;
    r.woke = woke;
    r.question = std::move(question);
    r.voiceScore = score;
    r.voice = score ? std::optional<bool>{*score >= 0.5f} : std::nullopt;
    r.heard = std::move(heard);
    return r;
}

}  // namespace

TEST(UtteranceLog, KeepsOnlyTheLastFew) {
    TempDir dir{"ring"};
    hc::UtteranceLog log{dir.path, 3};
    std::vector<std::string> names;
    for (int i = 0; i < 5; ++i) {
        auto r = log.Start(Tone(), "wake");
        ASSERT_TRUE(r);
        r->heard = std::format("clip {}", i);
        log.Finish(*r);
        names.push_back(r->name);
    }
    const auto recent = log.Recent();
    ASSERT_EQ(recent.size(), 3u);
    EXPECT_EQ(recent[0].heard, "clip 4");  // newest first
    EXPECT_EQ(recent[2].heard, "clip 2");
    EXPECT_FALSE(fs::exists(dir.path / (names[0] + ".wav")));
    EXPECT_FALSE(fs::exists(dir.path / (names[0] + ".json")));
    EXPECT_TRUE(log.Wav(names[4]));
}

TEST(UtteranceLog, OffKeepsNothing) {
    hc::UtteranceLog off;
    EXPECT_FALSE(off.Enabled());
    EXPECT_FALSE(off.Start(Tone(), "wake"));
    EXPECT_TRUE(off.Recent().empty());
    hc::Config c;
    EXPECT_FALSE(hc::UtteranceLogFor(c).Enabled());  // no state dir (tests)
    c.stateDir = fs::temp_directory_path();
    EXPECT_TRUE(hc::UtteranceLogFor(c).Enabled());
    c.keepUtterances = 0;
    EXPECT_FALSE(hc::UtteranceLogFor(c).Enabled());
    c.keepUtterances = 50;
    c.listenFile = "talk.wav";
    EXPECT_FALSE(hc::UtteranceLogFor(c).Enabled());
}

TEST(UtteranceLog, NamesCantLeaveTheFolder) {
    EXPECT_TRUE(hc::ValidUtteranceName("20261204-133334.123"));
    EXPECT_TRUE(hc::ValidUtteranceName("20261204-133334.123-2"));
    EXPECT_FALSE(hc::ValidUtteranceName("../secrets"));
    EXPECT_FALSE(hc::ValidUtteranceName(".."));
    EXPECT_FALSE(hc::ValidUtteranceName("a.wav"));
    EXPECT_FALSE(hc::ValidUtteranceName(""));
}

TEST(UtteranceLog, KeepAsCaseWritesALocalTest) {
    TempDir dir{"keep"};
    hc::UtteranceLog log{dir.path / "utterances", 10};
    auto r = log.Start(Tone(), "wake");
    ASSERT_TRUE(r);
    log.Finish(*r);
    const auto cases = dir.path / "audio-tests";
    ASSERT_TRUE(log.KeepAsCase(r->name, {"what time is it"}, {"--wake-word", "computer"}, cases));
    // Labelling it again replaces the case.
    ASSERT_TRUE(log.KeepAsCase(r->name, {}, {}, cases));
    std::ifstream in{cases / "cases.json"};
    const auto j = json::parse(in);
    ASSERT_EQ(j["cases"].size(), 1u);
    EXPECT_EQ(j["cases"][0]["file"], r->name + ".wav");
    EXPECT_TRUE(j["cases"][0]["questions"].empty());
    EXPECT_TRUE(fs::exists(cases / (r->name + ".wav")));
    EXPECT_TRUE(log.Recent()[0].kept);
    EXPECT_FALSE(log.KeepAsCase("20990101-000000.000", {}, {}, cases));
}

TEST(Training, VoiceScoreIsTheThresholdItWouldPass) {
    const std::array<float, 8> probs{0.1f, 0.6f, 0.7f, 0.2f, 0.9f, 0.5f, 0.4f, 0.0f};
    EXPECT_FLOAT_EQ(hc::VoiceScore(probs, 4), 0.5f);
    EXPECT_TRUE(hc::EnoughSpeech(probs, hc::VoiceScore(probs, 4), 4));
    EXPECT_EQ(hc::VoiceScore(probs, 9), 0.0f);
}

TEST(Training, PromptsUseYourWakeWord) {
    hc::Config c;
    c.wakeWords = {"jarvis"};
    const auto prompts = hc::TrainingPrompts(c);
    ASSERT_GE(prompts.size(), 9u);
    EXPECT_EQ(prompts[0].text, "Jarvis");
    hc::TrainingClip pause{.expect = E::Command, .text = "Jarvis ... (pause for a second) ... what's the time in London"};
    EXPECT_EQ(hc::ExpectedQuestions(pause, c), std::vector<std::string>{"what's the time in London"});
    hc::TrainingClip wake{.expect = E::Wake, .text = "Jarvis (quietly)"};
    EXPECT_TRUE(hc::ExpectedQuestions(wake, c).empty());
}

TEST(Training, RightAndWrong) {
    hc::Config c;
    EXPECT_TRUE(hc::ClipRight({E::Command, "Computer, what time is it", Heard(true, "What time is it?")}, c));
    EXPECT_FALSE(hc::ClipRight({E::Command, "Computer, what time is it", Heard(true, "what")}, c));
    EXPECT_FALSE(hc::ClipRight({E::Command, "Computer, what time is it", Heard(false, "")}, c));
    EXPECT_TRUE(hc::ClipRight({E::Wake, "Computer", Heard(true, "")}, c));
    EXPECT_TRUE(hc::ClipRight({E::Ignore, "pass me that", Heard(false, "")}, c));
    EXPECT_FALSE(hc::ClipRight({E::Ignore, "pass me that", Heard(true, "pass me that")}, c));
}

TEST(Training, AllRightChangesNothing) {
    hc::Config c;
    const std::vector<hc::TrainingClip> clips{{E::Wake, "Computer", Heard(true, "")},
                                              {E::Command, "Computer, what time is it", Heard(true, "what time is it")},
                                              {E::Ignore, "pass me that", Heard(false, "", 0.8f, "pass me that")}};
    const auto t = hc::TuneListening(clips, c);
    EXPECT_EQ(t.right, 3);
    EXPECT_EQ(t.total, 3);
    EXPECT_TRUE(t.Changes().empty());
    ASSERT_EQ(t.notes.size(), 1u);
}

TEST(Training, MissedVoiceLowersTheThresholdButNotIntoTheNoise) {
    hc::Config c;  // threshold 0.5
    const std::vector<hc::TrainingClip> clips{{E::Wake, "Computer", Heard(false, "", 0.3f)},
                                              {E::Wake, "Computer", Heard(true, "", 0.8f)}};
    auto t = hc::TuneListening(clips, c);
    ASSERT_TRUE(t.sileroThreshold);
    EXPECT_NEAR(*t.sileroThreshold, 0.27f, 0.001f);
    EXPECT_NEAR(t.Changes()["silero-threshold"].get<float>(), 0.27f, 0.001f);

    std::vector<hc::UtteranceRecord> noise{Heard(false, "", 0.35f)};
    t = hc::TuneListening(clips, c, noise);
    ASSERT_TRUE(t.sileroThreshold);
    EXPECT_NEAR(*t.sileroThreshold, 0.37f, 0.001f);  // just above the loudest noise
}

TEST(Training, CutOffWaitsLonger) {
    hc::Config c;  // question silence 1500 ms
    const std::vector<hc::TrainingClip> clips{
        {E::Command, "Computer ... (pause) ... what's the time in London", Heard(true, "what's the")}};
    const auto t = hc::TuneListening(clips, c);
    ASSERT_TRUE(t.questionSilenceMs);
    EXPECT_EQ(*t.questionSilenceMs, 1900);
}

TEST(Training, LearnsHowWhisperHearsYourWakeWord) {
    hc::Config c;
    const std::vector<hc::TrainingClip> clips{
        {E::Wake, "Computer", Heard(false, "", 0.9f, "Come pewter.")},
        {E::Command, "Computer, what time is it", Heard(false, "", 0.9f, "Kampala what time is it")},
        {E::Ignore, "pass me that", Heard(false, "", 0.9f, "pass me that")}};
    const auto t = hc::TuneListening(clips, c);
    ASSERT_FALSE(t.wakeWords.empty());
    EXPECT_EQ(t.wakeWords.front(), "computer");
    EXPECT_TRUE(std::ranges::contains(t.wakeWords, "kampala"));
    EXPECT_TRUE(t.Changes().contains("wake-word"));
}

TEST(Training, ApplyKeepsYourOtherSettings) {
    TempDir dir{"apply"};
    const auto file = dir.path / "hey-computer.json";
    {
        std::ofstream out{file};
        out << R"({"location": "Melbourne", "silero-threshold": 0.5})";
    }
    ASSERT_TRUE(hc::ApplySettings(file, json{{"silero-threshold", 0.3}}));
    std::ifstream in{file};
    const auto j = json::parse(in);
    EXPECT_EQ(j["location"], "Melbourne");
    EXPECT_EQ(j["silero-threshold"], 0.3);
    // Something that isn't JSON is left alone.
    {
        std::ofstream out{file};
        out << "not json";
    }
    EXPECT_FALSE(hc::ApplySettings(file, json{{"silero-threshold", 0.3}}));
}

TEST(Training, ListeningArgsRoundTrip) {
    hc::Config c;
    c.wakeWords = {"computer", "come pewter"};
    c.sileroThreshold = 0.3f;
    const auto args = hc::ListeningArgs(c);
    std::vector<std::string_view> views(args.begin(), args.end());
    auto back = hc::ParseCommandLine(views);
    ASSERT_TRUE(back) << back.error();
    EXPECT_EQ(back->wakeWords, c.wakeWords);
    EXPECT_FLOAT_EQ(back->sileroThreshold, 0.3f);
    EXPECT_EQ(back->questionSilence, c.questionSilence);
}
