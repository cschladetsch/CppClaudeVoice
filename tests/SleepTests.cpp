#include "skills/SleepSkill.hpp"

#include <gtest/gtest.h>

#include <atomic>

namespace {

TEST(Sleep, Recognises) {
    for (auto s : {"sleep", "go to sleep", "put the computer to sleep", "suspend the pc", "sleep now"}) {
        EXPECT_TRUE(hc::IsSleepRequest(s)) << s;
    }
    for (auto s : {"how much sleep do i need", "set a sleep timer", "sleepy hollow", "i can't sleep"}) {
        EXPECT_FALSE(hc::IsSleepRequest(s)) << s;
    }
}

TEST(Sleep, SpeaksFirstThenSleeps) {
    std::atomic<int> calls{0};
    hc::SleepSkill skill{[&]() -> std::expected<void, std::string> {
                             ++calls;
                             return {};
                         },
                         std::chrono::milliseconds{50}};
    EXPECT_EQ(skill.Handle("what time is it"), std::nullopt);
    EXPECT_EQ(skill.Handle("Please put the computer to sleep."), "Okay, going to sleep. Good night.");
    EXPECT_EQ(calls, 0);  // not before the reply has been spoken
    skill.Wait();
    EXPECT_EQ(calls, 1);
}

TEST(Sleep, CancelledIfTheAppExits) {
    std::atomic<int> calls{0};
    {
        hc::SleepSkill skill{[&]() -> std::expected<void, std::string> {
                                 ++calls;
                                 return {};
                             },
                             std::chrono::seconds{10}};
        ASSERT_TRUE(skill.Handle("sleep").has_value());
    }
    EXPECT_EQ(calls, 0);
}

}  // namespace
