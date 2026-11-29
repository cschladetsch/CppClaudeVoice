#include "Refiner.hpp"

#include <gtest/gtest.h>

namespace {

using hc::Refiner;

TEST(Refiner, AcceptsCleanRewrites) {
    EXPECT_EQ(Refiner::Accept("uh make it a bit quieter", "turn it down"), "turn it down");
    EXPECT_EQ(Refiner::Accept("whats the whether in paris", "\"What's the weather in Paris?\"\n"),
              "What's the weather in Paris?");
    EXPECT_EQ(Refiner::Accept("set a time for 5 minutes", "Cleaned: set a timer for 5 minutes"), "set a timer for 5 minutes");
    EXPECT_EQ(Refiner::Accept("um tell me a joke", "tell me a joke\nSure! Why did the chicken..."), "tell me a joke");
}

TEST(Refiner, RejectsAnswersAndNoChange) {
    EXPECT_EQ(Refiner::Accept("What time is it?", "what time is it"), std::nullopt);  // same words
    EXPECT_EQ(Refiner::Accept("why is the sky blue",
                              "The sky looks blue because air molecules scatter short blue wavelengths of sunlight "
                              "more than the longer red ones, which is called Rayleigh scattering."),
              std::nullopt);
    EXPECT_EQ(Refiner::Accept("hello", "   "), std::nullopt);
    EXPECT_EQ(Refiner::Accept("what's the capital of France", "Paris."), std::nullopt);  // answered it
    EXPECT_EQ(Refiner::Accept("who wrote hamlet um", "William Shakespeare"), std::nullopt);
}

TEST(Refiner, GivesUpAfterRepeatedFailures) {
    int calls = 0;
    Refiner refiner{[&](std::string_view, std::string_view) -> std::expected<std::string, std::string> {
        ++calls;
        return std::unexpected("cannot reach Ollama");
    }};
    for (int i = 0; i < 5; ++i) EXPECT_EQ(refiner.Refine("uh hello"), std::nullopt);
    EXPECT_EQ(calls, 3);
    EXPECT_TRUE(refiner.Disabled());
}

TEST(Refiner, PassesThePromptAndTranscript) {
    std::string system, text;
    Refiner refiner{[&](std::string_view s, std::string_view t) -> std::expected<std::string, std::string> {
        system = s;
        text = t;
        return std::string{"next song"};
    }};
    EXPECT_EQ(refiner.Refine("skip this one please"), "next song");
    EXPECT_EQ(text, "skip this one please");
    EXPECT_NE(system.find("Never turn a question into a command"), std::string::npos);
    EXPECT_EQ(refiner.Refine("   "), std::nullopt);  // nothing to tidy
}

}  // namespace
