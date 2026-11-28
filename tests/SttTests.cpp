#include "Stt.hpp"

#include <gtest/gtest.h>

TEST(CleanTranscript, StripsAnnotations) {
    EXPECT_EQ(hc::CleanTranscript(" [BLANK_AUDIO] "), "");
    EXPECT_EQ(hc::CleanTranscript(" Hello (upbeat music)  there. "), "Hello there.");
    EXPECT_EQ(hc::CleanTranscript("*coughs* Hi"), "Hi");
}

TEST(CleanTranscript, CollapsesWhitespace) {
    EXPECT_EQ(hc::CleanTranscript("  Hey\tAnthropic \n what  time "), "Hey Computer what time");
}

TEST(CleanTranscript, LeavesPlainTextAlone) {
    EXPECT_EQ(hc::CleanTranscript("What's 2+2?"), "What's 2+2?");
}

TEST(Transcriber, LoadFailsCleanlyForMissingModel) {
    hc::Transcriber::QuietLogging();
    auto t = hc::Transcriber::Load("definitely-not-a-model.bin", 1);
    EXPECT_FALSE(t);
}
