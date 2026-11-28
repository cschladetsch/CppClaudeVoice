#include "skills/CustomActionSkill.hpp"

#include "TestUtil.hpp"

#include <gtest/gtest.h>

#include <fstream>

TEST(CustomActions, ParsesFile) {
    auto a = hc::ParseCustomActions(R"({"actions":[
        {"phrases":["lock the computer","lock it"],"command":"rundll32.exe user32.dll,LockWorkStation","say":"Locking."},
        {"phrase":"youtube {text}","command":"Start-Process x","console":true}
    ]})");
    ASSERT_TRUE(a) << a.error();
    ASSERT_EQ(a->size(), 2u);
    EXPECT_EQ((*a)[0].phrases.size(), 2u);
    EXPECT_EQ((*a)[0].say, "Locking.");
    EXPECT_EQ((*a)[1].say, "Done.");
    EXPECT_TRUE((*a)[1].console);
}

TEST(CustomActions, RejectsBadEntries) {
    EXPECT_FALSE(hc::ParseCustomActions("not json"));
    EXPECT_FALSE(hc::ParseCustomActions(R"({"actions":[{"command":"x"}]})"));
    EXPECT_FALSE(hc::ParseCustomActions(R"({"actions":[{"phrase":"go"}]})"));
    EXPECT_FALSE(hc::ParseCustomActions(R"({"actions":[{"phrase":"{text} and {text}","command":"x"}]})"));
    EXPECT_TRUE(hc::ParseCustomActions(R"([{"phrase":"go","command":"x"}])"));  // bare array is fine
}

TEST(CustomActions, MatchPhrase) {
    EXPECT_EQ(hc::MatchPhrase("Lock the computer!", "lock the computer"), "");
    EXPECT_FALSE(hc::MatchPhrase("lock the computer", "lock the computer now please"));
    EXPECT_EQ(hc::MatchPhrase("play {text} on youtube", "play daft punk on youtube"), "daft punk");
    EXPECT_EQ(hc::MatchPhrase("youtube {text}", "youtube cat videos"), "cat videos");
    EXPECT_FALSE(hc::MatchPhrase("youtube {text}", "youtube"));
    EXPECT_FALSE(hc::MatchPhrase("youtube {text}", "youtubers are fun"));
}

TEST(CustomActions, CommandIsOneArgument) {
    const std::string cmd = "Get-Date; Write-Host \"hi\" | Out-Null";
    auto argv = hc::PowerShellCommand(cmd, false);
    ASSERT_GE(argv.size(), 3u);
    EXPECT_EQ(argv[argv.size() - 2], "-Command");
    EXPECT_EQ(argv.back(), cmd);
}

TEST(CustomActions, SkillLoadsAndReloads) {
    hc::test::TempDir dir;
    const auto file = dir.path() / "actions.json";
    hc::CustomActionSkill missing{file};
    EXPECT_EQ(missing.Count(), 0u);
    EXPECT_FALSE(missing.Handle("anything"));

    { std::ofstream{file} << R"({"actions":[{"phrase":"say hello","command":"exit 0","say":"Hello {text}!"}]})"; }
    hc::CustomActionSkill skill{file};
    EXPECT_EQ(skill.Count(), 1u);
    EXPECT_FALSE(skill.Handle("say goodbye"));

    // A broken edit keeps the last good set.
    { std::ofstream{file} << "{ oops"; }
    std::filesystem::last_write_time(file, std::filesystem::last_write_time(file) + std::chrono::seconds{2});
    EXPECT_FALSE(skill.Handle("say goodbye"));
    EXPECT_EQ(skill.Count(), 1u);
}
