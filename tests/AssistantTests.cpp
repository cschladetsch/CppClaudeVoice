// The listening loop end to end, with scripted audio, a fake clock and a fake
// transcriber. Each spoken phrase is a burst of square wave at its own level,
// so the fake transcriber can "hear" exactly which phrases an utterance holds.

#include "Assistant.hpp"
#include "BargeIn.hpp"
#include "FakeDesktop.hpp"
#include "skills/MediaSkill.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <thread>

namespace {

using Clock = hc::Assistant::Clock;
using std::chrono::milliseconds;

class Script final : public hc::AudioSource {
public:
    explicit Script(Clock::time_point& now) : now_(now) { Pause(milliseconds{1000}); }  // room noise calibration

    Script& Say(const std::string& words, milliseconds length) {
        const float level = 0.05f * static_cast<float>(words_.size() + 1);
        words_.push_back(words);
        const auto n = Samples(length);
        for (std::size_t i = 0; i < n; ++i) pcm_.push_back(i % 2 ? level : -level);
        return *this;
    }
    Script& Pause(milliseconds length) {
        pcm_.resize(pcm_.size() + Samples(length), 0.0f);
        return *this;
    }

    std::vector<float> Read(milliseconds timeout) override {
        now_ += timeout;
        const auto n = std::min(pcm_.size() - pos_, Samples(timeout));
        std::vector<float> out(pcm_.begin() + static_cast<std::ptrdiff_t>(pos_),
                               pcm_.begin() + static_cast<std::ptrdiff_t>(pos_ + n));
        pos_ += n;
        return out;
    }
    void Flush() override {}
    [[nodiscard]] bool Finished() const override { return pos_ >= pcm_.size(); }

    /// The phrases in pcm, in order.
    [[nodiscard]] std::string Hear(std::span<const float> pcm) const {
        // A frame straddling a phrase edge has an in-between level, so a
        // phrase only counts once two frames in a row agree on it.
        std::string out;
        std::size_t last = 0, previous = 0;
        for (std::size_t i = 0; i + 480 <= pcm.size(); i += 480) {
            const auto rms = hc::Segmenter::Rms(pcm.subspan(i, 480));
            const auto k = static_cast<std::size_t>(std::lround(rms / 0.05f));
            const bool steady = k == previous;
            previous = k;
            if (!steady || k == 0 || k == last || k > words_.size()) continue;
            last = k;
            if (!out.empty()) out += ' ';
            out += words_[k - 1];
        }
        return out;
    }

private:
    static std::size_t Samples(milliseconds ms) { return static_cast<std::size_t>(hc::kCaptureRate * ms.count() / 1000); }

    Clock::time_point& now_;
    std::vector<float> pcm_;
    std::size_t pos_ = 0;
    std::vector<std::string> words_;
};

class FakeStt final : public hc::SpeechToText {
public:
    explicit FakeStt(const Script& script) : script_(script) {}
    std::expected<std::string, std::string> Transcribe(std::span<const float> pcm, std::string_view) override {
        return script_.Hear(pcm);
    }

private:
    const Script& script_;
};

/// Records the conversation as the LLM would be sent it.
class FakeLlm final : public hc::ChatBackend {
public:
    std::expected<hc::ChatReply, std::string> Ask(std::string_view text) override {
        asked.emplace_back(text);
        history.emplace_back(text);
        history.emplace_back("Okay.");
        return hc::ChatReply{.text = "Okay.", .stopReason = "end", .model = "fake"};
    }
    void Remember(std::string_view text, std::string_view reply) override {
        history.emplace_back(text);
        history.emplace_back(reply);
    }
    void Reset() override {
        history.clear();
        ++resets;
    }
    [[nodiscard]] std::size_t Turns() const override { return history.size() / 2; }
    [[nodiscard]] std::string Name() const override { return "Fake"; }
    std::vector<std::string> asked;
    std::vector<std::string> history;  // user, reply, user, reply, ...
    int resets = 0;
};

/// Silently "talks" for 4 s of script time per sentence, or until interrupted.
/// Nothing advances the script while only an acknowledgement plays, so that
/// gives up after a moment of real time.
class BlockingSpeech final : public hc::Speech {
public:
    BlockingSpeech(const Script& script, const Clock::time_point& now) : script_(script), now_(now) {}

protected:
    std::expected<void, std::string> Render(const std::string& sentence, const std::filesystem::path&) override {
        said.push_back(sentence);
        const auto start = now_;
        const auto realLimit = std::chrono::steady_clock::now() + milliseconds{300};
        while (!Interrupted() && !script_.Finished() && now_ - start < std::chrono::seconds{4} &&
               std::chrono::steady_clock::now() < realLimit) {
            std::this_thread::sleep_for(milliseconds{1});
        }
        return {};
    }

public:
    std::vector<std::string> said;

private:
    const Script& script_;
    const Clock::time_point& now_;
};

struct Rig {
    Clock::time_point now{};
    Script script{now};
    FakeStt stt{script};
    FakeLlm llm;
    hc::SkillSet skills;
    BlockingSpeech speech{script, now};
    hc::Config config = [] {
        hc::Config c;
        c.skills = false;  // everything goes to the fake LLM
        c.chime = false;   // no audio device in tests
        c.readyPhrase.clear();
        return c;
    }();

    hc::Assistant::RefineFn refine;
    hc::VoiceDetector* vad = nullptr;

    std::vector<std::string> Run() {
        const std::atomic<bool> stop{false};
        hc::Assistant assistant{config, llm, skills, speech,
                                hc::Assistant::Ears{.mic = script, .wake = stt, .stt = stt, .now = [this] { return now; }, .vad = vad}};
        if (refine) assistant.SetRefiner(refine);
        assistant.Run(stop);
        return llm.asked;
    }
};

TEST(Listening, WakePhraseAndQuestionInOneBreath) {
    Rig r;
    r.script.Say("hey computer what time is it", milliseconds{1800}).Pause(milliseconds{3000});
    EXPECT_EQ(r.Run(), std::vector<std::string>{"what time is it"});
}

TEST(Listening, SaysReadyAtStartupThenListens) {
    Rig r;
    r.config.readyPhrase = "I am ready";
    r.script.Say("hey computer what time is it", milliseconds{1800}).Pause(milliseconds{3000});
    EXPECT_EQ(r.Run(), std::vector<std::string>{"what time is it"});
    ASSERT_FALSE(r.speech.said.empty());
    EXPECT_EQ(r.speech.said.front(), "I am ready");
}

TEST(Listening, IgnoresSpeechWithoutTheWakePhrase) {
    Rig r;
    r.script.Say("what time is it", milliseconds{1200}).Pause(milliseconds{3000});
    EXPECT_TRUE(r.Run().empty());
}

TEST(Listening, BareWakePhraseThenQuestion) {
    Rig r;
    r.script.Say("hey computer", milliseconds{700}).Pause(milliseconds{1200});
    r.script.Say("what time is it", milliseconds{1000}).Pause(milliseconds{3000});
    EXPECT_EQ(r.Run(), std::vector<std::string>{"what time is it"});
}

TEST(Listening, BareWakePhraseTimesOut) {
    Rig r;
    r.script.Say("hey computer", milliseconds{700}).Pause(milliseconds{3000});
    EXPECT_TRUE(r.Run().empty());  // and Run returns: back to sleep, then the recording ends
}

// Regression: a one-second pause to think used to end the question.
TEST(Listening, PauseMidQuestionAfterWakePhrase) {
    Rig r;
    r.script.Say("hey computer what's the", milliseconds{1400}).Pause(milliseconds{1000});
    r.script.Say("weather in paris", milliseconds{900}).Pause(milliseconds{3000});
    EXPECT_EQ(r.Run(), std::vector<std::string>{"what's the weather in paris"});
}

TEST(Listening, PauseMidQuestionAfterBareWakePhrase) {
    Rig r;
    r.script.Say("hey computer", milliseconds{700}).Pause(milliseconds{1200});
    r.script.Say("set a timer", milliseconds{800}).Pause(milliseconds{1100});
    r.script.Say("for ten minutes", milliseconds{900}).Pause(milliseconds{3000});
    EXPECT_EQ(r.Run(), std::vector<std::string>{"set a timer for ten minutes"});
}

TEST(Listening, QuestionSilenceIsConfigurable) {
    Rig r;
    r.config.questionSilence = milliseconds{800};  // the old behaviour
    r.script.Say("hey computer what's the", milliseconds{1400}).Pause(milliseconds{1000});
    r.script.Say("weather", milliseconds{600}).Pause(milliseconds{3000});
    EXPECT_EQ(r.Run(), std::vector<std::string>{"what's the"});
}

TEST(Listening, LongPauseEndsTheQuestion) {
    Rig r;
    r.config.followUp = false;  // else the chatter is a follow-up question
    r.script.Say("hey computer what time is it", milliseconds{1800}).Pause(milliseconds{2500});
    r.script.Say("unrelated chatter", milliseconds{900}).Pause(milliseconds{3000});
    EXPECT_EQ(r.Run(), std::vector<std::string>{"what time is it"});
}

TEST(Listening, SeveralQuestionsInARow) {
    Rig r;
    r.script.Say("hey computer what time is it", milliseconds{1800}).Pause(milliseconds{2500});
    r.script.Say("hey computer tell me a joke", milliseconds{1800}).Pause(milliseconds{3000});
    EXPECT_EQ(r.Run(), (std::vector<std::string>{"what time is it", "tell me a joke"}));
}

TEST(AudioFile, ResamplesAndPadsWithSilence) {
    const std::array<float, 4> in{0.0f, 1.0f, 0.0f, -1.0f};
    const auto up = hc::Resample(in, 8000, 16000);
    ASSERT_EQ(up.size(), 8u);
    EXPECT_FLOAT_EQ(up[1], 0.5f);
    EXPECT_FLOAT_EQ(up[2], 1.0f);
    EXPECT_EQ(hc::Resample(in, 16000, 16000).size(), 4u);

    hc::AudioFile file{std::vector<float>(1600, 0.5f), false};
    EXPECT_FALSE(file.Finished());
    EXPECT_EQ(file.Read(milliseconds{100}).size(), 1600u);
    std::size_t rest = 0;
    while (!file.Finished()) rest += file.Read(milliseconds{100}).size();
    EXPECT_EQ(rest, hc::AudioFile::kLeadIn + hc::kCaptureRate * 4u);
}

}  // namespace

namespace {

TEST(Listening, SilenceOptions) {
    const std::array<std::string_view, 6> args{"--question-silence-ms", "2000", "--silence-ms", "600", "--listen-file",
                                               "talk.wav"};
    auto c = hc::ParseCommandLine(args);
    ASSERT_TRUE(c) << c.error();
    EXPECT_EQ(c->questionSilence, std::chrono::milliseconds{2000});
    EXPECT_EQ(c->silenceHangover, std::chrono::milliseconds{600});
    EXPECT_EQ(c->listenFile, std::filesystem::path{"talk.wav"});
    EXPECT_EQ(hc::Config{}.questionSilence, std::chrono::milliseconds{1500});
}

}  // namespace

namespace {

TEST(BargeIn, HearsTheWakePhraseOverTheReply) {
    Clock::time_point now{};
    Script script{now};
    script.Say("and so the dragon flew over the", milliseconds{2500}).Say("hey computer stop", milliseconds{1000});
    script.Pause(milliseconds{500});
    FakeStt stt{script};
    const hc::WakePhrases phrases{{"hey computer"}};
    hc::BargeInListener listener{script, stt, phrases, "Hey Computer.", {}};
    std::stop_source never;
    const auto heard = listener.Listen(never.get_token());
    ASSERT_TRUE(heard.has_value());
    EXPECT_EQ(heard->question, "stop");
}

TEST(BargeIn, IgnoresItsOwnVoice) {
    Clock::time_point now{};
    Script script{now};
    script.Say("the weather in paris is sunny", milliseconds{3000});
    FakeStt stt{script};
    const hc::WakePhrases phrases{{"hey computer"}};
    hc::BargeInListener listener{script, stt, phrases, "Hey Computer.", {}};
    std::stop_source never;
    EXPECT_FALSE(listener.Listen(never.get_token()).has_value());
}

TEST(BargeIn, InterruptWithANewQuestion) {
    Rig r;
    r.script.Say("hey computer tell me a story", milliseconds{1800}).Pause(milliseconds{2000});
    // ... it starts telling the story, and is interrupted:
    r.script.Say("hey computer what about dragons", milliseconds{1500}).Pause(milliseconds{3000});
    EXPECT_EQ(r.Run(), (std::vector<std::string>{"tell me a story", "what about dragons"}));
}

TEST(BargeIn, StopJustStops) {
    Rig r;
    r.script.Say("hey computer tell me a story", milliseconds{1800}).Pause(milliseconds{2000});
    r.script.Say("hey computer stop", milliseconds{900}).Pause(milliseconds{3000});
    EXPECT_EQ(r.Run(), std::vector<std::string>{"tell me a story"});
}

TEST(BargeIn, CanBeTurnedOff) {
    Rig r;
    r.config.bargeIn = false;
    r.script.Say("hey computer tell me a story", milliseconds{1800}).Pause(milliseconds{2000});
    r.script.Say("hey computer what about dragons", milliseconds{1500}).Pause(milliseconds{3000});
    // Without barge-in the second question is heard after the reply instead.
    EXPECT_EQ(r.Run(), (std::vector<std::string>{"tell me a story", "what about dragons"}));
    EXPECT_FALSE(r.speech.Interrupted());
}

TEST(BargeIn, StopCommands) {
    for (auto s : {"stop", "Stop.", "okay stop", "never mind", "Shut up!", "be quiet please", "that's enough"}) {
        EXPECT_TRUE(hc::IsStopCommand(s)) << s;
    }
    for (auto s : {"stop the timer", "what's a bus stop", "cancel my timer", "tell me about quiet places"}) {
        EXPECT_FALSE(hc::IsStopCommand(s)) << s;
    }
}


// --- tidying up what was heard ---------------------------------------------

class TurnDownSkill final : public hc::ISkill {
public:
    std::string_view Name() const override { return "test-volume"; }
    std::optional<std::string> Handle(std::string_view request) override {
        if (request == "turn it down") return std::string{"Turned down."};
        return std::nullopt;
    }
};

TEST(Refine, TidiedQuestionGoesToTheLlm) {
    Rig r;
    std::vector<std::string> refined;
    r.refine = [&](std::string_view heard) -> std::optional<std::string> {
        refined.emplace_back(heard);
        return std::string{"what time is it"};
    };
    r.script.Say("hey computer um what what time is it", milliseconds{2000}).Pause(milliseconds{3000});
    EXPECT_EQ(r.Run(), std::vector<std::string>{"what time is it"});
    EXPECT_EQ(refined, std::vector<std::string>{"um what what time is it"});
}

TEST(Refine, TidiedCommandGoesToTheSkill) {
    Rig r;
    r.config.skills = true;
    r.skills.Add(std::make_unique<TurnDownSkill>(), 10);
    int calls = 0;
    r.refine = [&](std::string_view) -> std::optional<std::string> {
        ++calls;
        return std::string{"turn it down"};
    };
    r.script.Say("hey computer uh make it a bit quieter", milliseconds{2000}).Pause(milliseconds{3000});
    EXPECT_TRUE(r.Run().empty());  // the skill answered; the LLM was never asked
    EXPECT_EQ(calls, 1);
}

TEST(Refine, SkippedWhenASkillUnderstandsTheWordsAsHeard) {
    Rig r;
    r.config.skills = true;
    r.skills.Add(std::make_unique<TurnDownSkill>(), 10);
    int calls = 0;
    r.refine = [&](std::string_view) -> std::optional<std::string> {
        ++calls;
        return std::nullopt;
    };
    r.script.Say("hey computer turn it down", milliseconds{1500}).Pause(milliseconds{3000});
    EXPECT_TRUE(r.Run().empty());
    EXPECT_EQ(calls, 0);
}

// "Stop playing music." went to the LLM, which said it can't control media.
TEST(Refine, StopPlayingMusicReachesTheMediaSkill) {
    Rig r;
    r.config.skills = true;
    auto desktop = std::make_shared<hc::test::FakeDesktop>();
    r.skills.Add(std::make_unique<hc::MediaSkill>(desktop), 62);
    r.refine = [](std::string_view) -> std::optional<std::string> { return std::nullopt; };
    r.script.Say("hey computer stop playing music", milliseconds{2000}).Pause(milliseconds{3000});
    EXPECT_TRUE(r.Run().empty());  // the LLM was never asked
    EXPECT_EQ(desktop->Calls(), std::vector<std::string>{"media:playpause"});
}

TEST(Refine, NothingBetterKeepsWhatWasHeard) {
    Rig r;
    r.refine = [](std::string_view) -> std::optional<std::string> { return std::nullopt; };
    r.script.Say("hey computer tell me a joke", milliseconds{1800}).Pause(milliseconds{3000});
    EXPECT_EQ(r.Run(), std::vector<std::string>{"tell me a joke"});
}

/// Answers anything about the weather, and remembers what it was asked.
struct WeatherEcho final : hc::ISkill {
    std::vector<std::string>* asked;
    explicit WeatherEcho(std::vector<std::string>* a) : asked(a) {}
    std::string_view Name() const override { return "weather"; }
    std::optional<std::string> Handle(std::string_view request) override {
        if (std::string{request}.find("weather") == std::string::npos) return std::nullopt;
        asked->emplace_back(request);
        return std::string{"Sunny."};
    }
};

TEST(FollowUps, AndTomorrowAsksTheSameSkillAgain) {
    Rig r;
    r.config.skills = true;
    std::vector<std::string> asked;
    r.skills.Add(std::make_unique<WeatherEcho>(&asked), 10);
    r.script.Say("hey computer what's the weather in melbourne", milliseconds{2000}).Pause(milliseconds{3000});
    r.script.Say("hey computer and tomorrow", milliseconds{1500}).Pause(milliseconds{3000});
    r.script.Say("hey computer tell me a joke", milliseconds{1500}).Pause(milliseconds{3000});
    EXPECT_EQ(r.Run(), std::vector<std::string>{"tell me a joke"});
    EXPECT_EQ(asked, (std::vector<std::string>{"what's the weather in melbourne", "what's the weather in melbourne tomorrow"}));
}

TEST(Routines, GoodMorningRunsEachStep) {
    Rig r;
    r.config.skills = true;
    r.config.settings["routines.good morning"] = "what's the weather|what's the weather tomorrow|sing a song";
    std::vector<std::string> asked;
    r.skills.Add(std::make_unique<WeatherEcho>(&asked), 10);
    r.script.Say("hey computer good morning", milliseconds{1500}).Pause(milliseconds{3000});
    EXPECT_TRUE(r.Run().empty());
    EXPECT_EQ(asked, (std::vector<std::string>{"what's the weather", "what's the weather tomorrow"}));
}

// --- conversations ------------------------------------------------------------
// Barge-in off: its listener reads the scripted mic faster than real time,
// which would swallow the follow-ups spoken after the reply.

TEST(Conversation, FollowUpNeedsNoWakeWord) {
    Rig r;
    r.config.bargeIn = false;
    r.script.Say("hey computer who wrote hamlet", milliseconds{1800}).Pause(milliseconds{5000});
    r.script.Say("and when was he born", milliseconds{1500}).Pause(milliseconds{5000});
    r.script.Say("why is it famous", milliseconds{1500}).Pause(milliseconds{3000});
    EXPECT_EQ(r.Run(), (std::vector<std::string>{"who wrote hamlet", "and when was he born", "why is it famous"}));
    EXPECT_EQ(r.llm.history.size(), 6u);  // one conversation: each question went with the ones before it
    EXPECT_EQ(r.llm.resets, 0);
}

TEST(Conversation, FollowUpWindowCloses) {
    Rig r;
    r.config.bargeIn = false;
    r.config.followUpTimeout = std::chrono::seconds{2};
    r.script.Say("hey computer who wrote hamlet", milliseconds{1800}).Pause(milliseconds{9000});
    r.script.Say("unrelated chatter", milliseconds{900}).Pause(milliseconds{3000});
    EXPECT_EQ(r.Run(), std::vector<std::string>{"who wrote hamlet"});
}

TEST(Conversation, ThanksEndsTheFollowUpWindow) {
    Rig r;
    r.config.bargeIn = false;
    r.script.Say("hey computer who wrote hamlet", milliseconds{1800}).Pause(milliseconds{5000});
    r.script.Say("thanks", milliseconds{600}).Pause(milliseconds{5000});
    r.script.Say("unrelated chatter", milliseconds{900}).Pause(milliseconds{3000});
    EXPECT_EQ(r.Run(), std::vector<std::string>{"who wrote hamlet"});
}

TEST(Conversation, CanBeTurnedOff) {
    Rig r;
    r.config.bargeIn = false;
    r.config.followUp = false;
    r.script.Say("hey computer who wrote hamlet", milliseconds{1800}).Pause(milliseconds{5000});
    r.script.Say("and when was he born", milliseconds{1500}).Pause(milliseconds{3000});
    EXPECT_EQ(r.Run(), std::vector<std::string>{"who wrote hamlet"});
}

TEST(Conversation, WakeWordAgainStillContinuesIt) {
    Rig r;
    r.config.bargeIn = false;
    r.config.followUp = false;
    r.script.Say("hey computer who wrote hamlet", milliseconds{1800}).Pause(milliseconds{3000});
    r.script.Say("hey computer and when was he born", milliseconds{1800}).Pause(milliseconds{3000});
    EXPECT_EQ(r.Run(), (std::vector<std::string>{"who wrote hamlet", "and when was he born"}));
    EXPECT_EQ(r.llm.history.size(), 4u);
}

TEST(Conversation, SkillAnswersAreRemembered) {
    Rig r;
    r.config.bargeIn = false;
    r.config.skills = true;
    std::vector<std::string> asked;
    r.skills.Add(std::make_unique<WeatherEcho>(&asked), 10);
    r.script.Say("hey computer what's the weather in melbourne", milliseconds{2000}).Pause(milliseconds{5000});
    r.script.Say("should i take an umbrella", milliseconds{1500}).Pause(milliseconds{3000});
    EXPECT_EQ(r.Run(), std::vector<std::string>{"should i take an umbrella"});
    EXPECT_EQ(r.llm.history,
              (std::vector<std::string>{"what's the weather in melbourne", "Sunny.", "should i take an umbrella", "Okay."}));
}

TEST(Conversation, FollowUpsAreNotTidiedOutOfContext) {
    Rig r;
    r.config.bargeIn = false;
    int refined = 0;
    r.refine = [&](std::string_view) -> std::optional<std::string> {
        ++refined;
        return std::nullopt;
    };
    r.script.Say("hey computer who wrote hamlet", milliseconds{1800}).Pause(milliseconds{5000});
    r.script.Say("why", milliseconds{600}).Pause(milliseconds{3000});
    EXPECT_EQ(r.Run(), (std::vector<std::string>{"who wrote hamlet", "why"}));
    EXPECT_EQ(refined, 1);  // only the first question
}

TEST(Conversation, TimesOutAfterAQuietSpell) {
    Rig r;
    r.config.bargeIn = false;
    r.config.followUp = false;
    r.config.conversationTimeout = std::chrono::minutes{1};
    r.script.Say("hey computer who wrote hamlet", milliseconds{1800}).Pause(std::chrono::minutes{2});
    r.script.Say("hey computer and when was he born", milliseconds{1800}).Pause(milliseconds{3000});
    EXPECT_EQ(r.Run(), (std::vector<std::string>{"who wrote hamlet", "and when was he born"}));
    EXPECT_EQ(r.llm.resets, 1);
    EXPECT_EQ(r.llm.history.size(), 2u);  // only the second exchange
}

TEST(Conversation, NewConversationForgetsIt) {
    Rig r;
    r.config.bargeIn = false;
    r.script.Say("hey computer who wrote hamlet", milliseconds{1800}).Pause(milliseconds{5000});
    r.script.Say("new conversation", milliseconds{1200}).Pause(milliseconds{3000});
    EXPECT_EQ(r.Run(), std::vector<std::string>{"who wrote hamlet"});
    EXPECT_EQ(r.llm.resets, 1);
    EXPECT_TRUE(r.llm.history.empty());
}

TEST(Conversation, TextModeAndWebShareOneConversation) {
    Rig r;
    r.config.bargeIn = false;
    hc::Assistant assistant{r.config, r.llm, r.skills, r.speech, std::nullopt};
    assistant.Ask("computer who wrote hamlet", false);
    assistant.Ask("and when was he born", false);
    EXPECT_EQ(r.llm.history.size(), 4u);
    assistant.NewConversation();
    EXPECT_TRUE(r.llm.history.empty());
}

TEST(Conversation, Phrases) {
    EXPECT_TRUE(hc::IsDismissal("Thank you."));
    EXPECT_TRUE(hc::IsDismissal("thanks computer"));
    EXPECT_TRUE(hc::IsDismissal("Cheers!"));
    EXPECT_FALSE(hc::IsDismissal("thanks, and what about tomorrow?"));
    EXPECT_FALSE(hc::IsDismissal("what's the weather"));
    EXPECT_TRUE(hc::IsSilenceHallucination("you"));
    EXPECT_TRUE(hc::IsSilenceHallucination("The"));
    EXPECT_TRUE(hc::IsSilenceHallucination("[BLANK_AUDIO]"));
    EXPECT_TRUE(hc::IsSilenceHallucination("Thanks for watching!"));
    EXPECT_TRUE(hc::IsSilenceHallucination(""));
    EXPECT_FALSE(hc::IsSilenceHallucination("the time"));
    EXPECT_FALSE(hc::IsSilenceHallucination("why"));
    EXPECT_FALSE(hc::IsSilenceHallucination("thank you"));
    EXPECT_TRUE(hc::LooksLikeFollowUp("And tomorrow?"));
    EXPECT_TRUE(hc::LooksLikeFollowUp("Why?"));
    EXPECT_TRUE(hc::LooksLikeFollowUp("what about Paris"));
    EXPECT_TRUE(hc::LooksLikeFollowUp("Tell me more."));
    EXPECT_FALSE(hc::LooksLikeFollowUp("what's the weather"));
    EXPECT_FALSE(hc::LooksLikeFollowUp("morning briefing"));
}

}  // namespace

namespace {

/// "Hears" a voice only in the phrases it is told are spoken.
class FakeVad final : public hc::VoiceDetector {
public:
    FakeVad(const Script& script, std::vector<std::string> voiced) : script_(script), voiced_(std::move(voiced)) {}
    std::expected<bool, std::string> HasSpeech(std::span<const float> pcm) override {
        ++asked;
        const std::string heard = script_.Hear(pcm);
        return std::ranges::any_of(voiced_, [&](const std::string& v) { return heard.find(v) != std::string::npos; });
    }
    int asked = 0;

private:
    const Script& script_;
    std::vector<std::string> voiced_;
};

}  // namespace

TEST(VoiceDetection, NoiseNeverReachesWhisper) {
    Rig rig;
    rig.script.Say("computer the telly", milliseconds{1500}).Pause(milliseconds{2000});
    rig.script.Say("computer what time is it", milliseconds{1500}).Pause(milliseconds{2000});
    FakeVad vad{rig.script, {"what time"}};
    rig.vad = &vad;
    EXPECT_EQ(rig.Run(), std::vector<std::string>{"what time is it"});
    EXPECT_EQ(vad.asked, 2);
}

TEST(VoiceDetection, EnoughSpeech) {
    const std::array<float, 8> probs{0.1f, 0.6f, 0.7f, 0.2f, 0.9f, 0.5f, 0.4f, 0.0f};
    EXPECT_TRUE(hc::EnoughSpeech(probs, 0.5f, 4));
    EXPECT_FALSE(hc::EnoughSpeech(probs, 0.5f, 5));
    EXPECT_FALSE(hc::EnoughSpeech({}, 0.5f, 1));
}

TEST(Mute, MutedHearsNothing) {
    Rig rig;
    rig.script.Say("computer what time is it", milliseconds{1500}).Pause(milliseconds{2000});
    const std::atomic<bool> stop{false};
    hc::Assistant assistant{rig.config, rig.llm, rig.skills, rig.speech,
                            hc::Assistant::Ears{.mic = rig.script, .wake = rig.stt, .stt = rig.stt, .now = [&rig] { return rig.now; }}};
    assistant.SetMuted(true);
    EXPECT_TRUE(assistant.Muted());
    assistant.Run(stop);
    EXPECT_TRUE(rig.llm.asked.empty());
    EXPECT_TRUE(assistant.GetHealth().muted);
}

TEST(Training, ReportsEachAttemptAndAnswersNothing) {
    Rig rig;
    const auto dir = std::filesystem::temp_directory_path() / "hc-training-assistant";
    std::filesystem::remove_all(dir);
    rig.config.stateDir = dir;
    rig.script.Say("computer", milliseconds{800}).Pause(milliseconds{3000});
    rig.script.Say("computer what time is it", milliseconds{1500}).Pause(milliseconds{3000});
    rig.script.Say("pass me that", milliseconds{1200}).Pause(milliseconds{3000});
    const std::atomic<bool> stop{false};
    hc::Assistant assistant{rig.config, rig.llm, rig.skills, rig.speech,
                            hc::Assistant::Ears{.mic = rig.script, .wake = rig.stt, .stt = rig.stt, .now = [&rig] { return rig.now; }}};
    std::vector<nlohmann::json> trained;
    int clips = 0;
    assistant.SetEventSink([&](const hc::Assistant::Event& e) {
        if (e.type == "trained") trained.push_back(nlohmann::json::parse(e.text));
        if (e.type == "utterance") ++clips;
    });
    assistant.SetTraining(true);
    assistant.Run(stop);

    EXPECT_TRUE(rig.llm.asked.empty());  // nothing answered
    EXPECT_GE(clips, 3);
    ASSERT_EQ(trained.size(), 3u);
    EXPECT_EQ(trained[0]["woke"], true);
    EXPECT_EQ(trained[0]["question"], "");
    EXPECT_EQ(trained[1]["woke"], true);
    EXPECT_EQ(trained[1]["question"], "what time is it");
    EXPECT_EQ(trained[2]["woke"], false);
    EXPECT_EQ(trained[2]["heard"], "pass me that");
    for (const auto& t : trained) EXPECT_TRUE(assistant.Utterances().Wav(t["name"].get<std::string>())) << t.dump();
    std::filesystem::remove_all(dir);
}

TEST(Training, RecentUtterancesAreKeptWhenNotTraining) {
    Rig rig;
    const auto dir = std::filesystem::temp_directory_path() / "hc-ring-assistant";
    std::filesystem::remove_all(dir);
    rig.config.stateDir = dir;
    rig.config.keepUtterances = 2;
    rig.script.Say("the telly is on", milliseconds{1200}).Pause(milliseconds{2000});
    rig.script.Say("computer what time is it", milliseconds{1500}).Pause(milliseconds{3000});
    rig.script.Say("computer what day is it", milliseconds{1500}).Pause(milliseconds{3000});
    const std::atomic<bool> stop{false};
    hc::Assistant assistant{rig.config, rig.llm, rig.skills, rig.speech,
                            hc::Assistant::Ears{.mic = rig.script, .wake = rig.stt, .stt = rig.stt, .now = [&rig] { return rig.now; }}};
    assistant.Run(stop);
    EXPECT_EQ(rig.llm.asked.size(), 2u);
    const auto recent = assistant.Utterances().Recent();
    ASSERT_EQ(recent.size(), 2u);
    EXPECT_EQ(recent[0].question, "what day is it");
    EXPECT_TRUE(recent[0].woke);
    std::filesystem::remove_all(dir);
}
