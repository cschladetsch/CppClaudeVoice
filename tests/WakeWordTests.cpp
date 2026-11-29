#include "WakeWord.hpp"

#include <gtest/gtest.h>

using hc::WakeWordMatcher;

TEST(WakeWord, HeyComputerDisplay) {
    WakeWordMatcher m{"hey computer"};
    EXPECT_EQ(m.Display(), "Hey Computer");
    EXPECT_EQ(m.Name(), "Computer");
}

TEST(WakeWord, MatchesCleanPhraseAndKeepsQuestion) {
    auto m = WakeWordMatcher{}.Find("Hey Computer, what's the weather?");
    ASSERT_TRUE(m);
    EXPECT_EQ(m->remainder, "what's the weather?");
}

TEST(WakeWord, BarePhraseHasEmptyRemainder) {
    auto m = WakeWordMatcher{}.Find(" Hey, Computer.");
    ASSERT_TRUE(m);
    EXPECT_TRUE(m->remainder.empty());
}

TEST(WakeWord, PhraseMidSentence) {
    auto m = WakeWordMatcher{}.Find("um, hey computer how far is the moon");
    ASSERT_TRUE(m);
    EXPECT_EQ(m->remainder, "how far is the moon");
}

TEST(WakeWord, FirstOccurrenceWins) {
    auto m = WakeWordMatcher{}.Find("Hey Computer, say hey computer back");
    ASSERT_TRUE(m);
    EXPECT_EQ(m->remainder, "say hey computer back");
}

TEST(WakeWord, SplitNameConsumesAllItsWords) {
    auto m = WakeWordMatcher{}.Find("Hey, compute her. What time is it?");
    ASSERT_TRUE(m);
    EXPECT_EQ(m->remainder, "What time is it?");
    m = WakeWordMatcher{}.Find("hey come pewter open notepad");
    ASSERT_TRUE(m);
    EXPECT_EQ(m->remainder, "open notepad");
}

class WakeWordPositive : public ::testing::TestWithParam<const char*> {};
TEST_P(WakeWordPositive, Matches) { EXPECT_TRUE(WakeWordMatcher{}.Find(GetParam())) << GetParam(); }
INSTANTIATE_TEST_SUITE_P(Mishearings, WakeWordPositive,
                         ::testing::Values("hey computer what time is it", "Hi Computer. Tell me a joke",
                                           "hey compuer", "Okay computer, go", "heycomputer", "Hey Komputer!",
                                           "HEY COMPUTER", "Hey,Computer what's up", "hello computer",
                                           "hey computers", "hey commuter", "Hey, computa.", "hay computer",
                                           "hey come puter", "Hey compute her"));

class WakeWordNegative : public ::testing::TestWithParam<const char*> {};
TEST_P(WakeWordNegative, DoesNotMatch) { EXPECT_FALSE(WakeWordMatcher{}.Find(GetParam())) << GetParam(); }
INSTANTIATE_TEST_SUITE_P(OrdinarySpeech, WakeWordNegative,
                         ::testing::Values("my computer is slow", "the computer crashed again", "hey there", "",
                                           "   ", "a computer", "hey you, compute the total", "computers are nice",
                                           "hey anthropic"));

TEST(WakeWord, Configurable) {
    WakeWordMatcher anthropic{"hey anthropic"};
    EXPECT_TRUE(anthropic.Find("hey cloud what time is it"));
    EXPECT_TRUE(anthropic.Find("Okay Clawed, go"));
    EXPECT_TRUE(anthropic.Find("heyanthropic"));
    EXPECT_FALSE(anthropic.Find("there's a cloud over there"));
    EXPECT_FALSE(anthropic.Find("hey computer"));

    WakeWordMatcher jarvis{"ok jarvis"};
    EXPECT_EQ(jarvis.Display(), "Ok Jarvis");
    EXPECT_TRUE(jarvis.Find("okay jarvis, lights"));
    EXPECT_TRUE(jarvis.Find("hey jervis"));
    EXPECT_FALSE(jarvis.Find("jarvis"));
}

TEST(WakeWord, DefaultIsComputer) {
    EXPECT_EQ(hc::kDefaultWakeWord, "computer");
    EXPECT_EQ(WakeWordMatcher{}.Display(), "Computer");
    auto hit = WakeWordMatcher{}.Find("Computer, what time is it?");
    ASSERT_TRUE(hit);
    EXPECT_EQ(hit->remainder, "what time is it?");
}

TEST(WakeWord, SingleWordMustStartTheSentence) {
    WakeWordMatcher m{"computer"};
    for (auto s : {"computer lights", "Um, computer, lights", "so computer what's up", "Hey computer, go",
                   "That's it. Computer, stop.", "heycomputer go", "commuter what time is it"}) {
        EXPECT_TRUE(m.Find(s)) << s;
    }
    for (auto s : {"my computer is slow", "turn the computer off", "I love my new computer.", "a computer",
                   "is the computer on"}) {
        EXPECT_FALSE(m.Find(s)) << s;
    }
    EXPECT_EQ(m.Find("Um, computer, lights")->remainder, "lights");
}

TEST(WakeWord, SingleWordNeedsNoGreeting) {
    WakeWordMatcher m{"computer"};
    auto hit = m.Find("Computer, open notepad");
    ASSERT_TRUE(hit);
    EXPECT_EQ(hit->remainder, "open notepad");
}

TEST(WakeWord, Validation) {
    EXPECT_EQ(hc::ValidateWakeWord("hey computer"), "");
    EXPECT_EQ(hc::ValidateWakeWord("computer"), "");
    EXPECT_NE(hc::ValidateWakeWord(""), "");
    EXPECT_NE(hc::ValidateWakeWord("hey there big computer"), "");
    EXPECT_NE(hc::ValidateWakeWord("hey r2d2"), "");
    EXPECT_NE(hc::ValidateWakeWord("hey al"), "");
}

TEST(WakeWordHelpers, NormalizeWord) {
    EXPECT_EQ(hc::NormalizeWord("Computer,"), "computer");
    EXPECT_EQ(hc::NormalizeWord("Hey!"), "hey");
    EXPECT_EQ(hc::NormalizeWord("123"), "");
}

TEST(WakeWordHelpers, EditDistance) {
    EXPECT_EQ(hc::EditDistance("anthropic", "anthropic"), 0u);
    EXPECT_EQ(hc::EditDistance("anthropic", "claud"), 1u);
    EXPECT_EQ(hc::EditDistance("", "abc"), 3u);
    EXPECT_EQ(hc::EditDistance("kitten", "sitting"), 3u);
}

TEST(WakeWordHelpers, SoundsLikeName) {
    WakeWordMatcher m;
    EXPECT_TRUE(m.SoundsLikeName("computer"));
    EXPECT_TRUE(m.SoundsLikeName("komputor"));  // c/k and one slip
    EXPECT_FALSE(m.SoundsLikeName("complete"));
    EXPECT_FALSE(m.SoundsLikeName("company"));
    WakeWordMatcher c{"hey anthropic"};
    EXPECT_TRUE(c.SoundsLikeName("clause"));
    EXPECT_FALSE(c.SoundsLikeName("clue"));
    EXPECT_FALSE(c.SoundsLikeName("maude"));
}

TEST(ResetCommand, Recognised) {
    EXPECT_TRUE(hc::IsResetCommand("Let's start a new conversation."));
    EXPECT_TRUE(hc::IsResetCommand("Forget everything"));
    EXPECT_TRUE(hc::IsResetCommand("START OVER please"));
    EXPECT_FALSE(hc::IsResetCommand("What's new?"));
    EXPECT_FALSE(hc::IsResetCommand(""));
}

TEST(WakeWord, SoundAlikeForAnyPhrase) {
    EXPECT_EQ(hc::SoundKey("computer"), hc::SoundKey("komputer"));
    EXPECT_EQ(hc::SoundKey("jarvis"), hc::SoundKey("jervis"));
    WakeWordMatcher friday{"hey friday"};  // no hand-made aliases for this one
    EXPECT_TRUE(friday.Find("hey fryday what's up"));
    EXPECT_TRUE(friday.Find("hey, fri day."));
    EXPECT_FALSE(friday.Find("hey thursday"));
    WakeWordMatcher athena{"ok athena"};
    EXPECT_TRUE(athena.Find("okay a thena, set a timer"));
    EXPECT_FALSE(athena.Find("ok anthem"));
}

TEST(WakePhrases, SeveralPhrasesEarliestWins) {
    hc::WakePhrases phrases{{"hey computer", "ok jarvis"}};
    EXPECT_EQ(phrases.Prompt(), "Hey Computer. Ok Jarvis.");
    auto m = phrases.Find("ok jarvis, tell hey computer to wait");
    ASSERT_TRUE(m);
    EXPECT_EQ(m->remainder, "tell hey computer to wait");
    m = phrases.Find("hey computer what time is it");
    ASSERT_TRUE(m);
    EXPECT_EQ(m->remainder, "what time is it");
    EXPECT_FALSE(phrases.Find("hello there"));
    EXPECT_EQ(phrases.Primary().Name(), "Computer");
}
