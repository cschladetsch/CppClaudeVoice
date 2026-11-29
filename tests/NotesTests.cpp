#include "skills/NotesSkill.hpp"

#include "TestUtil.hpp"

#include <gtest/gtest.h>

#include <fstream>

namespace {

hc::ClockSource FixedClock() {
    return {.now = [] { return std::chrono::system_clock::time_point{}; },
            .local = [](std::chrono::system_clock::time_point) {
                std::tm t{};
                t.tm_year = 126;
                t.tm_mon = 10;
                t.tm_mday = 29;
                t.tm_hour = 15;
                t.tm_min = 4;
                return t;
            }};
}

TEST(Notes, ParsesRequests) {
    EXPECT_EQ(hc::ParseNoteRequest("Note that the plumber comes Tuesday."), "the plumber comes Tuesday");
    EXPECT_EQ(hc::ParseNoteRequest("Take a note: Buy milk"), "Buy milk");
    EXPECT_EQ(hc::ParseNoteRequest("make a note to call Sam"), "to call Sam");
    EXPECT_EQ(hc::ParseNoteRequest("Please write down that the code is 4471"), "the code is 4471");
    EXPECT_EQ(hc::ParseNoteRequest("Note, eggs"), "eggs");
    EXPECT_EQ(hc::ParseNoteRequest("take a note"), "");
    EXPECT_FALSE(hc::ParseNoteRequest("what notes do you know on a piano"));
    EXPECT_FALSE(hc::ParseNoteRequest("notebook prices"));
    EXPECT_FALSE(hc::ParseNoteRequest("what time is it"));
}

TEST(Notes, AppendsAndReadsBack) {
    hc::test::TempDir dir;
    const auto file = dir.path() / "sub" / "notes.md";
    hc::NotesSkill skill{file, FixedClock()};
    EXPECT_EQ(skill.Handle("read my notes"), "You don't have any notes yet.");
    EXPECT_EQ(skill.Handle("note that the plumber comes Tuesday"), "Noted.");
    EXPECT_EQ(skill.Handle("take a note: buy milk"), "Noted.");
    EXPECT_EQ(skill.Handle("take a note"), "What should the note say? Say \"note that\", then the note.");

    std::ifstream in(file);
    const std::string text{std::istreambuf_iterator<char>{in}, {}};
    EXPECT_EQ(text, "# Notes\n\n- 2026-11-29 15:04 the plumber comes Tuesday\n- 2026-11-29 15:04 buy milk\n");

    EXPECT_EQ(skill.Handle("read my notes"), "You have 2 notes. the plumber comes Tuesday. buy milk.");
    EXPECT_EQ(skill.Handle("how many notes do I have?"), "You have 2 notes.");
    for (int i = 0; i < 5; ++i) ASSERT_EQ(skill.Handle(std::format("note that item {}", i)), "Noted.");
    EXPECT_EQ(skill.Handle("read my notes"),
              "You have 7 notes. The latest 5: item 0. item 1. item 2. item 3. item 4.");
    EXPECT_EQ(skill.Handle("what's the weather"), std::nullopt);
}

}  // namespace
