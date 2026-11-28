#include "Actions.hpp"

#include <gtest/gtest.h>

using hc::Action;
using hc::ActionRouter;

namespace {
std::optional<Action> M(std::string_view s) { return ActionRouter{}.Match(s); }
}  // namespace

TEST(Actions, OpensExplorer) {
    for (auto s : {"Open Explorer.", "open file explorer", "please open the file explorer", "Can you open Explorer for me?",
                   "launch finder"}) {
        auto a = M(s);
        ASSERT_TRUE(a) << s;
        EXPECT_EQ(a->kind, Action::Kind::Explorer) << s;
    }
}

TEST(Actions, OpensFolders) {
    auto a = M("Open my downloads folder");
    ASSERT_TRUE(a);
    EXPECT_EQ(a->kind, Action::Kind::Folder);
    EXPECT_EQ(a->target, "downloads");
    a = M("show me my photos");
    ASSERT_TRUE(a);
    EXPECT_EQ(a->target, "pictures");
}

TEST(Actions, OpensApps) {
    auto a = M("Start Notepad.");
    ASSERT_TRUE(a);
    EXPECT_EQ(a->kind, Action::Kind::App);
    EXPECT_EQ(a->target, "notepad");
    a = M("open the calculator app");
    ASSERT_TRUE(a);
    EXPECT_EQ(a->target, "calculator");
    a = M("bring up task manager");
    ASSERT_TRUE(a);
    EXPECT_EQ(a->target, "taskmanager");
}

TEST(Actions, OpensKnownSitesAndSpokenDomains) {
    auto a = M("go to YouTube");
    ASSERT_TRUE(a);
    EXPECT_EQ(a->kind, Action::Kind::Website);
    EXPECT_EQ(a->target, "https://www.youtube.com");
    a = M("open example dot com");
    ASSERT_TRUE(a);
    EXPECT_EQ(a->kind, Action::Kind::Website);
    EXPECT_EQ(a->target, "https://example.com");
    a = M("open bbc.co.uk");
    ASSERT_TRUE(a);
    EXPECT_EQ(a->target, "https://bbc.co.uk");
}

TEST(Actions, WebSearchIsEncoded) {
    auto a = M("Search for C++ coroutines & ranges");
    ASSERT_TRUE(a);
    EXPECT_EQ(a->kind, Action::Kind::Search);
    EXPECT_EQ(a->target, "https://www.google.com/search?q=c%2B%2B+coroutines+ranges");
    a = M("google maps");
    ASSERT_TRUE(a);
    EXPECT_EQ(a->kind, Action::Kind::Website);
}

TEST(Actions, UnknownThingToOpen) {
    auto a = M("open the pod bay doors");
    ASSERT_TRUE(a);
    EXPECT_EQ(a->kind, Action::Kind::Unknown);
    EXPECT_NE(hc::Perform(*a).find("don't know how to open"), std::string::npos);
}

TEST(Actions, QuestionsAreLeftToTheModel) {
    for (auto s : {"what is 1 plus 1", "show me how to tie a tie", "start a story about a dragon",
                   "run me through the history of Rome", "tell me a joke", "open source licenses explained to me",
                   "find my keys", ""}) {
        EXPECT_FALSE(M(s)) << s;
    }
}

TEST(Actions, BadDomainsAreUnknownNotOpened) {
    auto a = M("open evil.com/$(rm -rf)");
    if (a) EXPECT_NE(a->kind, Action::Kind::Website);
}

TEST(Actions, LaunchCommandsAvoidShells) {
    auto argv = hc::LaunchCommand(Action{.kind = Action::Kind::Website, .label = "x", .target = "https://example.com"});
    ASSERT_TRUE(argv);
    ASSERT_GE(argv->size(), 2u);
    EXPECT_EQ(argv->back(), "https://example.com");
    for (const auto& a : *argv) {
        EXPECT_EQ(a.find("cmd"), std::string::npos);
        EXPECT_EQ(a.find("sh -c"), std::string::npos);
    }
    EXPECT_FALSE(hc::LaunchCommand(Action{.kind = Action::Kind::Website, .label = "x", .target = "file:///etc/passwd"}));
    EXPECT_FALSE(hc::LaunchCommand(Action{.kind = Action::Kind::Unknown, .label = "x", .target = "x"}));
}

TEST(Actions, UrlEncode) {
    EXPECT_EQ(hc::UrlEncode("a b&c"), "a+b%26c");
    EXPECT_EQ(hc::UrlEncode("safe-_.~"), "safe-_.~");
    EXPECT_EQ(hc::UrlEncode("/?#"), "%2F%3F%23");
}
