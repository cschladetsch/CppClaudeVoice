#include "Acknowledger.hpp"

#include <gtest/gtest.h>

#include <set>

TEST(Acknowledger, NeverRepeatsAndCoversAll) {
    hc::Acknowledger acks{{"Yes?", "Go ahead.", "I'm listening."}, 42};
    std::set<std::string> seen;
    std::string last;
    for (int i = 0; i < 200; ++i) {
        const std::string a = acks.Next();
        EXPECT_NE(a, last);
        seen.insert(a);
        last = a;
    }
    EXPECT_EQ(seen.size(), 3u);
}

TEST(Acknowledger, EdgeCases) {
    EXPECT_EQ(hc::Acknowledger({}).Next(), "");
    hc::Acknowledger one{{"Yes?"}};
    EXPECT_EQ(one.Next(), "Yes?");
    EXPECT_EQ(one.Next(), "Yes?");
}
