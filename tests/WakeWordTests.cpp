#include "WakeWord.hpp"

#include <gtest/gtest.h>

using hc::WakeWordMatcher;

TEST(WakeWord, MatchesCleanPhraseAndKeepsQuestion) {
    auto m = WakeWordMatcher{}.Find("Hey Computer, what's the capital of France?");
    ASSERT_TRUE(m);
    EXPECT_EQ(m->remainder, "what's the capital of France?");
}

TEST(WakeWord, BarePhraseHasEmptyRemainder) {
    auto m = WakeWordMatcher{}.Find(" Hey, Anthropic.");
    ASSERT_TRUE(m);
    EXPECT_TRUE(m->remainder.empty());
}

TEST(WakeWord, PhraseMidSentence) {
    auto m = WakeWordMatcher{}.Find("um, hey Anthropic how far is the moon");
    ASSERT_TRUE(m);
    EXPECT_EQ(m->remainder, "how far is the moon");
}

TEST(WakeWord, FirstOccurrenceWins) {
    auto m = WakeWordMatcher{}.Find("Hey Computer, say hey Anthropic back");
    ASSERT_TRUE(m);
    EXPECT_EQ(m->remainder, "say hey Anthropic back");
}

class WakeWordPositive : public ::testing::TestWithParam<const char*> {};
TEST_P(WakeWordPositive, Matches) { EXPECT_TRUE(WakeWordMatcher{}.Find(GetParam())) << GetParam(); }
INSTANTIATE_TEST_SUITE_P(Mishearings, WakeWordPositive,
                         ::testing::Values("hey cloud what time is it", "Hi Claud. Tell me a joke", "hey clod",
                                           "Okay Clawed, go", "heyanthropic", "Hey Klaud!", "HEY ANTHROPIC",
                                           "Hey,Anthropic what's up", "hello anthropic"));

class WakeWordNegative : public ::testing::TestWithParam<const char*> {};
TEST_P(WakeWordNegative, DoesNotMatch) { EXPECT_FALSE(WakeWordMatcher{}.Find(GetParam())) << GetParam(); }
INSTANTIATE_TEST_SUITE_P(OrdinarySpeech, WakeWordNegative,
                         ::testing::Values("there's a cloud over there", "Anthropic Monet painted water lilies",
                                           "hey there", "", "   ", "I closed the door", "hey you, clean up",
                                           "clouds are nice"));

TEST(WakeWordHelpers, NormalizeWord) {
    EXPECT_EQ(hc::NormalizeWord("Anthropic,"), "anthropic");
    EXPECT_EQ(hc::NormalizeWord("Hey!"), "hey");
    EXPECT_EQ(hc::NormalizeWord("123"), "");
}

TEST(WakeWordHelpers, EditDistance) {
    EXPECT_EQ(hc::EditDistance("anthropic", "anthropic"), 0u);
    EXPECT_EQ(hc::EditDistance("anthropic", "claud"), 1u);
    EXPECT_EQ(hc::EditDistance("", "abc"), 3u);
    EXPECT_EQ(hc::EditDistance("kitten", "sitting"), 3u);
}

TEST(WakeWordHelpers, SoundsLikeAnthropic) {
    EXPECT_TRUE(WakeWordMatcher::SoundsLikeAnthropic("anthropic"));
    EXPECT_TRUE(WakeWordMatcher::SoundsLikeAnthropic("clause"));  // one edit away
    EXPECT_FALSE(WakeWordMatcher::SoundsLikeAnthropic("clue"));
    EXPECT_FALSE(WakeWordMatcher::SoundsLikeAnthropic("maude"));
}

TEST(ResetCommand, Recognised) {
    EXPECT_TRUE(hc::IsResetCommand("Let's start a new conversation."));
    EXPECT_TRUE(hc::IsResetCommand("Forget everything"));
    EXPECT_TRUE(hc::IsResetCommand("START OVER please"));
    EXPECT_FALSE(hc::IsResetCommand("What's new?"));
    EXPECT_FALSE(hc::IsResetCommand(""));
}
