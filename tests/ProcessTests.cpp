#include "Process.hpp"

#include "TestUtil.hpp"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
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

TEST(RunProcess, NoWaitReturnsAtOnce) {
#if defined(_WIN32)
    const std::array<std::string, 4> argv{"powershell.exe", "-NoProfile", "-Command", "Start-Sleep 3"};
#else
    const std::array<std::string, 2> argv{"sleep", "3"};
#endif
    const auto start = std::chrono::steady_clock::now();
    auto rc = hc::RunProcess(argv, {.stdinFile = std::nullopt, .quiet = true, .wait = false});
    ASSERT_TRUE(rc) << rc.error();
    EXPECT_EQ(*rc, 0);
    EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds{2});
}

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

#if !defined(_WIN32)
TEST(RunProcessOutput, CollectsStdout) {
    const std::array<std::string, 3> argv{"sh", "-c", "printf 'hello\\nworld'; exit 3"};
    auto r = hc::RunProcessOutput(argv);
    ASSERT_TRUE(r) << r.error();
    EXPECT_EQ(r->out, "hello\nworld");
    EXPECT_EQ(r->exitCode, 3);
}

TEST(RunProcessOutput, KillsSlowChildren) {
    const std::array<std::string, 3> argv{"sh", "-c", "sleep 5"};
    auto r = hc::RunProcessOutput(argv, std::chrono::milliseconds{200});
    ASSERT_FALSE(r);
    EXPECT_NE(r.error().find("longer than"), std::string::npos);
}
#endif

TEST(RunProcess, OutputFileGetsStdoutAndStderr) {
    hc::test::TempDir dir;
    const auto log = dir.path() / "out.log";
#if defined(_WIN32)
    const std::array<std::string, 3> argv{"cmd", "/c", "echo to-out& echo to-err 1>&2& exit 2"};
#else
    const std::array<std::string, 3> argv{"sh", "-c", "echo to-out; echo to-err >&2; exit 2"};
#endif
    auto rc = hc::RunProcess(argv, {.stdinFile = std::nullopt, .quiet = true, .wait = true, .newConsole = false,
                                    .outputFile = log});
    ASSERT_TRUE(rc) << rc.error();
    EXPECT_EQ(*rc, 2);
    std::ifstream in{log};
    const std::string text{std::istreambuf_iterator<char>{in}, {}};
    EXPECT_NE(text.find("to-out"), std::string::npos);
    EXPECT_NE(text.find("to-err"), std::string::npos);
}
