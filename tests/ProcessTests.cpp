#include "Process.hpp"

#include "TestUtil.hpp"

#include <gtest/gtest.h>

#include <array>
#include <fstream>

TEST(QuoteWindowsArg, FollowsCommandLineToArgvRules) {
    EXPECT_EQ(hc::QuoteWindowsArg("plain"), "plain");
    EXPECT_EQ(hc::QuoteWindowsArg(""), "\"\"");
    EXPECT_EQ(hc::QuoteWindowsArg("C:\\Program Files\\x"), "\"C:\\Program Files\\x\"");
    EXPECT_EQ(hc::QuoteWindowsArg("C:\\no\\spaces"), "C:\\no\\spaces");
    EXPECT_EQ(hc::QuoteWindowsArg("say \"hi\""), "\"say \\\"hi\\\"\"");
    EXPECT_EQ(hc::QuoteWindowsArg("dir with space\\"), "\"dir with space\\\\\"");
}

TEST(RunProcess, EmptyArgvIsAnError) { EXPECT_FALSE(hc::RunProcess({})); }

TEST(RunProcess, MissingProgramIsReported) {
    const std::array<std::string, 1> argv{"hc-no-such-program-xyz"};
    auto rc = hc::RunProcess(argv);
    // posix_spawnp/CreateProcessW fail outright; some libcs report 127 instead.
    EXPECT_TRUE(!rc || *rc == 127);
}

#if defined(_WIN32)
TEST(RunProcess, ReturnsExitCode) {
    const std::array<std::string, 3> argv{"cmd", "/c", "exit 3"};
    auto rc = hc::RunProcess(argv);
    ASSERT_TRUE(rc) << rc.error();
    EXPECT_EQ(*rc, 3);
}

TEST(RunProcess, RedirectsStdinFromFile) {
    hc::test::TempDir dir;
    const auto input = dir.path() / "in.txt";
    std::ofstream{input} << "hello\n";
    const std::array<std::string, 3> argv{"cmd", "/c", "findstr /x hello >NUL"};
    auto rc = hc::RunProcess(argv, {.stdinFile = input, .quiet = true});
    ASSERT_TRUE(rc) << rc.error();
    EXPECT_EQ(*rc, 0);
}
#else
TEST(RunProcess, ReturnsExitCode) {
    const std::array<std::string, 3> argv{"sh", "-c", "exit 3"};
    auto rc = hc::RunProcess(argv);
    ASSERT_TRUE(rc) << rc.error();
    EXPECT_EQ(*rc, 3);
}

TEST(RunProcess, RedirectsStdinFromFile) {
    hc::test::TempDir dir;
    const auto input = dir.path() / "in.txt";
    std::ofstream{input} << "hello\n";
    const std::array<std::string, 3> argv{"sh", "-c", "read line; test \"$line\" = hello"};
    auto rc = hc::RunProcess(argv, {.stdinFile = input, .quiet = true});
    ASSERT_TRUE(rc) << rc.error();
    EXPECT_EQ(*rc, 0);
}
#endif
