#include "skills/CalcSkill.hpp"

#include <gtest/gtest.h>

namespace {

double Calc(std::string_view s) {
    auto r = hc::Calculate(s);
    EXPECT_TRUE(r && r->ok) << s;
    return r && r->ok ? r->value : -12345;
}

TEST(Calc, Arithmetic) {
    EXPECT_DOUBLE_EQ(Calc("What's 17 times 23?"), 391);
    EXPECT_DOUBLE_EQ(Calc("what is 12 plus 7 times 3"), 33);  // precedence
    EXPECT_DOUBLE_EQ(Calc("100 divided by 8"), 12.5);
    EXPECT_DOUBLE_EQ(Calc("12*3"), 36);
    EXPECT_DOUBLE_EQ(Calc("12 x 3"), 36);
    EXPECT_DOUBLE_EQ(Calc("2 to the power of 10"), 1024);
    EXPECT_DOUBLE_EQ(Calc("what's 15 percent of 80"), 12);
    EXPECT_DOUBLE_EQ(Calc("15% of 80"), 12);
    EXPECT_DOUBLE_EQ(Calc("the square root of 144"), 12);
    EXPECT_DOUBLE_EQ(Calc("twenty five times four"), 100);
    EXPECT_DOUBLE_EQ(Calc("1,000 minus 1"), 999);
    EXPECT_DOUBLE_EQ(Calc("12 - 5"), 7);
    EXPECT_DOUBLE_EQ(Calc("-5 plus 2"), -3);
    EXPECT_DOUBLE_EQ(Calc("9 squared"), 81);
    EXPECT_DOUBLE_EQ(Calc("calculate 3 point 5 times 2"), 7);
    EXPECT_DOUBLE_EQ(Calc("what does 6 times 7 equal"), 42);
    EXPECT_DOUBLE_EQ(Calc("17 mod 5"), 2);
}

TEST(Calc, NotCalculations) {
    for (auto s : {"what is the capital of France", "what's 5", "tell me a joke", "what time is it",
                   "set a timer for 5 minutes", "what is a dog", "how are you", "turn the volume up to 50"}) {
        EXPECT_FALSE(hc::Calculate(s)) << s;
    }
}

TEST(Calc, Errors) {
    auto r = hc::Calculate("5 divided by 0");
    ASSERT_TRUE(r);
    EXPECT_FALSE(r->ok);
    EXPECT_EQ(r->error, "You can't divide by zero.");
}

TEST(Calc, SpokenNumbers) {
    EXPECT_EQ(hc::SpokenNumberText(84), "84");
    EXPECT_EQ(hc::SpokenNumberText(3.5), "3.5");
    EXPECT_EQ(hc::SpokenNumberText(-0.25), "-0.25");
    EXPECT_EQ(hc::SpokenNumberText(1.0 / 3), "0.3333333333");
    EXPECT_EQ(hc::SpokenNumberText(0.1 + 0.2), "0.3");
    EXPECT_EQ(hc::SpokenNumberText(8.04672, 6), "8.04672");
    EXPECT_EQ(hc::SpokenNumberText(1234567.891, 6), "1234568");
}

TEST(Convert, Units) {
    EXPECT_EQ(hc::Convert("convert 5 miles to kilometres"), "5 miles is 8.04672 kilometres.");
    EXPECT_EQ(hc::Convert("what's 100 fahrenheit in celsius"), "100 degrees fahrenheit is 37.7778 degrees celsius.");
    EXPECT_EQ(hc::Convert("how many feet are in a mile"), "1 mile is 5280 feet.");
    EXPECT_EQ(hc::Convert("how many grams in 3 pounds"), "3 pounds is 1360.78 grams.");
    EXPECT_EQ(hc::Convert("how many cups in a litre?"), "1 litre is 4.22675 cups.");
    EXPECT_EQ(hc::Convert("10 km to miles"), "10 kilometres is 6.21371 miles.");
    EXPECT_EQ(hc::Convert("convert 0 degrees celsius to fahrenheit"), "0 degrees celsius is 32 degrees fahrenheit.");
    EXPECT_EQ(hc::Convert("100 km/h in mph"), "100 kilometres per hour is 62.1371 miles per hour.");
    EXPECT_EQ(hc::Convert("70 kg in stone"), "70 kilograms is 11.0231 stone.");
    EXPECT_EQ(hc::Convert("2 hours in minutes"), "2 hours is 120 minutes.");
}

TEST(Convert, NotConversions) {
    for (auto s : {"what's the weather in Paris", "convert this to a pdf", "5 miles to the shop", "set a timer for 5 minutes",
                   "how many people live in Sydney", "10 kilograms in metres", "remind me in 10 minutes"}) {
        EXPECT_FALSE(hc::Convert(s)) << s;
    }
}

TEST(CalcSkill, Replies) {
    hc::CalcSkill skill;
    EXPECT_EQ(skill.Handle("what's 17 times 23"), "That's 391.");
    EXPECT_EQ(skill.Handle("what's 5 divided by 0"), "You can't divide by zero.");
    EXPECT_EQ(skill.Handle("convert 1 inch to centimetres"), "1 inch is 2.54 centimetres.");
    EXPECT_EQ(skill.Handle("what is love"), std::nullopt);
}

}  // namespace
