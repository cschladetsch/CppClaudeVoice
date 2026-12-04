// Skills that drive the desktop, against a fake desktop.
#include "FakeDesktop.hpp"
#include "TestUtil.hpp"

#include "Utterance.hpp"
#include "skills/AlarmSkill.hpp"
#include "skills/ClipboardSkill.hpp"
#include "skills/DictationSkill.hpp"
#include "skills/FileSearchSkill.hpp"
#include "skills/MediaSkill.hpp"
#include "skills/PowerSkill.hpp"
#include "skills/ScreenSkill.hpp"
#include "skills/SystemInfoSkill.hpp"
#include "skills/WindowSkill.hpp"

#include <gtest/gtest.h>

#include <atomic>

namespace {

using namespace std::chrono_literals;
using hc::test::FakeDesktop;
using Strings = std::vector<std::string>;

/// A clock that starts at 14:00:00 local and moves when told to.
struct TestClock {
    std::chrono::system_clock::time_point start = std::chrono::system_clock::time_point{} + std::chrono::hours{24 * 1000};
    std::shared_ptr<std::chrono::seconds> offset = std::make_shared<std::chrono::seconds>(0);
    int startHour = 14;

    hc::ClockSource Source() const {
        return {.now = [s = start, o = offset] { return s + *o; },
                .local = [s = start, h = startHour](std::chrono::system_clock::time_point t) {
                    const auto secs = std::chrono::duration_cast<std::chrono::seconds>(t - s).count() + h * 3600;
                    std::tm tm{};
                    tm.tm_yday = static_cast<int>(secs / 86400);
                    tm.tm_hour = static_cast<int>(secs % 86400 / 3600);
                    tm.tm_min = static_cast<int>(secs % 3600 / 60);
                    tm.tm_sec = static_cast<int>(secs % 60);
                    return tm;
                }};
    }
    void Advance(std::chrono::seconds d) const { *offset += d; }
};

// --- media -------------------------------------------------------------------

TEST(MediaSkill, Keys) {
    auto desktop = std::make_shared<FakeDesktop>();
    hc::MediaSkill skill{desktop};
    EXPECT_EQ(skill.Handle("Pause."), "Okay.");
    EXPECT_EQ(skill.Handle("play the music"), "Okay.");
    EXPECT_EQ(skill.Handle("next song please"), "Skipping.");
    EXPECT_EQ(skill.Handle("previous track"), "Going back.");
    EXPECT_EQ(skill.Handle("play despacito"), std::nullopt);
    EXPECT_EQ(skill.Handle("stop"), std::nullopt);  // the barge-in stop word
    EXPECT_EQ(desktop->Calls(), (Strings{"media:playpause", "media:playpause", "media:next", "media:previous"}));
}

TEST(MediaSkill, NaturalPlayAndPause) {
    auto desktop = std::make_shared<FakeDesktop>();
    hc::MediaSkill skill{desktop};
    for (auto s : {"Stop playing music.", "stop playing", "stop the music", "stop music", "pause the video",
                   "pause this song", "pause it", "hold the music for a moment", "pause spotify", "resume",
                   "start playing music", "keep playing", "play some music", "turn the music off",
                   "turn off the music", "switch the music back on", "please pause the music",
                   "can you stop the song", "stop playing the music now", "pause the music on spotify",
                   "unpause", "play it again later"}) {
        const bool expected = std::string_view{s} != "play it again later";
        EXPECT_EQ(skill.Handle(s).has_value(), expected) << s;
    }
    // Not about the music: left for the barge-in, other skills or the LLM.
    for (auto s : {"stop", "stop it", "stop that", "start", "continue", "play the beatles", "stop the timer",
                   "turn off the computer", "turn off the lights", "stop focus", "keep going", "pause for thought",
                   "play chess with me", "turn the volume off", "start that"}) {
        EXPECT_EQ(skill.Handle(s), std::nullopt) << s;
    }
    // "play that again" is previous, not play.
    EXPECT_EQ(skill.Handle("play that again"), "Going back.");
}

TEST(MediaSkill, WhatsPlaying) {
    auto desktop = std::make_shared<FakeDesktop>();
    hc::MediaSkill skill{desktop};
    EXPECT_EQ(skill.Handle("what's playing"), "Nothing seems to be playing.");
    desktop->playing = hc::Desktop::NowPlaying{.title = "Teardrop", .artist = "Massive Attack", .app = "Spotify.exe"};
    EXPECT_EQ(skill.Handle("What song is this?"), "This is Teardrop by Massive Attack.");
    desktop->playing = hc::Desktop::NowPlaying{
        .title = "When the cat sees the cucumber \xF0\x9F\x98\x82\xF0\x9F\x90\x88 #shorts #funny #cats", .artist = "", .app = "Chrome"};
    EXPECT_EQ(skill.Handle("what's playing"), "This is When the cat sees the cucumber.");
    EXPECT_EQ(hc::SpeakableMediaText("Song \xE2\x9D\xA4\xEF\xB8\x8F | Live"), "Song | Live");
    desktop->fail = true;
    EXPECT_EQ(skill.Handle("who's singing"), "Sorry, I couldn't tell what's playing.");
}

// --- power -------------------------------------------------------------------

struct PowerRig {
    TestClock clock;
    std::shared_ptr<FakeDesktop> desktop = std::make_shared<FakeDesktop>();
    std::shared_ptr<std::atomic<int>> slept = std::make_shared<std::atomic<int>>(0);
    hc::PowerSkill skill{desktop,
                         [s = slept]() -> std::expected<void, std::string> {
                             ++*s;
                             return {};
                         },
                         clock.Source(), 10ms};
};

TEST(PowerSkill, Locks) {
    PowerRig r;
    EXPECT_EQ(r.skill.Handle("lock the computer"), "Locked.");
    EXPECT_EQ(r.desktop->Calls(), Strings{"lock"});
}

TEST(PowerSkill, ShutdownNeedsYes) {
    PowerRig r;
    EXPECT_EQ(r.skill.Handle("shut down the computer"),
              "Are you sure you want me to shut down the computer? Say yes to confirm.");
    EXPECT_TRUE(r.desktop->Calls().empty());
    EXPECT_EQ(r.skill.Handle("yes"), "Okay, shutting down. Goodbye.");
    r.skill.Wait();
    EXPECT_EQ(r.desktop->Calls(), Strings{"shutdown"});
}

TEST(PowerSkill, NoOrSomethingElseCancelsTheQuestion) {
    PowerRig r;
    ASSERT_TRUE(r.skill.Handle("restart"));
    EXPECT_EQ(r.skill.Handle("no"), "Okay, I won't restart the computer.");
    ASSERT_TRUE(r.skill.Handle("reboot the pc"));
    EXPECT_EQ(r.skill.Handle("what time is it"), std::nullopt);  // question lapses
    EXPECT_EQ(r.skill.Handle("yes"), std::nullopt);              // and yes no longer restarts
    ASSERT_TRUE(r.skill.Handle("restart"));
    r.clock.Advance(45s);
    EXPECT_EQ(r.skill.Handle("yes"), std::nullopt);  // too late
    r.skill.Wait();
    EXPECT_TRUE(r.desktop->Calls().empty());
}

TEST(PowerSkill, DelayedSleep) {
    PowerRig r;
    EXPECT_EQ(r.skill.Handle("go to sleep in 30 minutes"), "Okay, I'll put the computer to sleep in 30 minutes.");
    EXPECT_TRUE(r.skill.Poll().empty());
    r.clock.Advance(29min);
    EXPECT_TRUE(r.skill.Poll().empty());
    r.clock.Advance(1min);
    EXPECT_EQ(r.skill.Poll(), Strings{"Putting the computer to sleep now. Good night."});
    r.skill.Wait();
    EXPECT_EQ(*r.slept, 1);
    EXPECT_TRUE(r.skill.Poll().empty());
}

TEST(PowerSkill, DelayedShutdownCanBeCancelled) {
    PowerRig r;
    EXPECT_EQ(r.skill.Handle("shut down in an hour"),
              "Do you want me to shut down the computer in 1 hour? Say yes to confirm.");
    EXPECT_EQ(r.skill.Handle("yes please"), "Okay, I'll shut down the computer in 1 hour.");
    r.clock.Advance(59min);
    EXPECT_EQ(r.skill.Poll(), Strings{"The computer will shut down in one minute. Say cancel the shutdown to stop it."});
    EXPECT_EQ(r.skill.Handle("cancel the shutdown"), "Okay, the shutdown is cancelled.");
    r.clock.Advance(2min);
    EXPECT_TRUE(r.skill.Poll().empty());
    r.skill.Wait();
    EXPECT_TRUE(r.desktop->Calls().empty());
    EXPECT_EQ(r.skill.Handle("cancel sleep"), "There's no sleep scheduled.");
}

TEST(PowerSkill, LeavesOtherRequestsAlone) {
    PowerRig r;
    for (auto s : {"sleep", "set a sleep timer for 30 minutes", "how do i shut down linux", "what time is it",
                   "lock in the answer", "remind me in 5 minutes to sleep"}) {
        EXPECT_EQ(r.skill.Handle(s), std::nullopt) << s;
    }
}

// --- alarms ------------------------------------------------------------------

TEST(ClockTime, Parses) {
    auto parse = [](std::string_view s) { return hc::ParseClockTime(hc::SplitWords(s)); };
    auto t = parse("7 am");
    ASSERT_TRUE(t);
    EXPECT_EQ(t->hour, 7);
    EXPECT_FALSE(t->ambiguous);
    t = parse("5 30 p.m");
    ASSERT_TRUE(t);
    EXPECT_EQ(t->hour, 17);
    EXPECT_EQ(t->minute, 30);
    t = parse("17 45");
    ASSERT_TRUE(t);
    EXPECT_EQ(t->hour, 17);
    EXPECT_FALSE(t->ambiguous);
    t = parse("half past 6");
    ASSERT_TRUE(t);
    EXPECT_EQ(t->hour, 6);
    EXPECT_EQ(t->minute, 30);
    EXPECT_TRUE(t->ambiguous);
    t = parse("quarter to 9 in the evening");
    ASSERT_TRUE(t);
    EXPECT_EQ(t->hour, 20);
    EXPECT_EQ(t->minute, 45);
    t = parse("noon");
    ASSERT_TRUE(t);
    EXPECT_EQ(t->hour, 12);
    t = parse("8 tonight");
    ASSERT_TRUE(t);
    EXPECT_EQ(t->hour, 20);
    EXPECT_FALSE(parse("10 minutes"));
    EXPECT_FALSE(parse("hello there"));
}

TEST(AlarmSkill, SetsAndRings) {
    TestClock clock;  // 2 PM
    auto desktop = std::make_shared<FakeDesktop>();
    hc::AlarmSkill skill{desktop, clock.Source()};
    EXPECT_EQ(skill.Handle("remind me at 5 pm to call my mum"), "Okay, I'll remind you to call your mum at 5 PM.");
    EXPECT_EQ(skill.Handle("set an alarm for 7 am"), "Okay, alarm set for 7 AM tomorrow.");
    EXPECT_EQ(skill.Handle("remind me to take the bins out at 8 tonight"),
              "Okay, I'll remind you to take the bins out at 8 PM.");
    EXPECT_EQ(skill.Handle("wake me up at 6 30"), "Okay, alarm set for 6:30 PM.");  // the next 6:30
    EXPECT_EQ(skill.Pending(), 4u);
    EXPECT_EQ(skill.Handle("what alarms do i have"),
              "You have 4: call your mum at 5 PM, an alarm at 6:30 PM, take the bins out at 8 PM and an alarm at 7 AM.");

    clock.Advance(3h);
    EXPECT_EQ(skill.Poll(), Strings{"It's 5 PM. Reminder: call your mum."});
    EXPECT_EQ(desktop->Calls(), Strings{"notify:Reminder|call your mum"});
    EXPECT_EQ(skill.Handle("cancel my alarms"), "Okay, cancelled 2 of them.");
    EXPECT_EQ(skill.Pending(), 1u);
    clock.Advance(4h);
    EXPECT_EQ(skill.Poll(), Strings{"It's 8 PM. Reminder: take the bins out."});
    EXPECT_EQ(skill.Handle("cancel my reminders"), "You don't have any reminders set.");
}

TEST(AlarmSkill, LeavesTimersAlone) {
    TestClock clock;
    hc::AlarmSkill skill{std::make_shared<FakeDesktop>(), clock.Source()};
    for (auto s : {"remind me in 10 minutes to check the oven", "set a timer for 5 minutes", "what time is it",
                   "set an alarm for 10 minutes", "cancel the timer"}) {
        EXPECT_EQ(skill.Handle(s), std::nullopt) << s;
    }
}

// --- clipboard ---------------------------------------------------------------

TEST(ClipboardSkill, ReadsAndSummarises) {
    auto desktop = std::make_shared<FakeDesktop>();
    std::string asked;
    hc::ClipboardSkill skill{desktop, [&](std::string_view prompt, const std::vector<std::string>&) {
                                 asked = prompt;
                                 return std::expected<std::string, std::string>{"It's about cats."};
                             }};
    EXPECT_EQ(skill.Handle("read my clipboard"), "The clipboard is empty, or it holds something that isn't text.");
    desktop->clipboard = "  Buy milk\r\n";
    EXPECT_EQ(skill.Handle("what's on the clipboard"), "Your clipboard says: Buy milk");
    desktop->clipboard = std::string(300, 'x');
    EXPECT_EQ(skill.Handle("summarise my clipboard"), "Reading it now.");
    skill.Wait();
    EXPECT_EQ(skill.Poll(), Strings{"Here's the gist of your clipboard. It's about cats."});
    EXPECT_NE(asked.find(std::string(300, 'x')), std::string::npos);
    EXPECT_EQ(skill.Handle("copy that to the clipboard"), std::nullopt);
    EXPECT_EQ(skill.Handle("what's the weather"), std::nullopt);
}

TEST(ClipboardSkill, LongTextIsCut) {
    auto desktop = std::make_shared<FakeDesktop>();
    hc::ClipboardSkill skill{desktop, {}};
    std::string text;
    for (int i = 0; i < 60; ++i) text += "This is sentence number " + std::to_string(i) + ". ";
    desktop->clipboard = text;
    auto reply = skill.Handle("read the clipboard");
    ASSERT_TRUE(reply);
    EXPECT_TRUE(reply->starts_with("Your clipboard is long, so here's the start: This is sentence number 0."));
    EXPECT_LT(reply->size(), hc::kClipboardReadLimit + 120);
}

// --- windows -----------------------------------------------------------------

TEST(WindowSkill, MinimiseSwitchClose) {
    auto desktop = std::make_shared<FakeDesktop>();
    desktop->windows = {"chrome", "notepad"};
    hc::WindowSkill skill{desktop};
    EXPECT_EQ(skill.Handle("minimise everything"), "Done.");
    EXPECT_EQ(skill.Handle("switch to chrome"), "Here's Chrome.");
    EXPECT_EQ(skill.Handle("switch to spotify"), "I can't see a Spotify window.");
    EXPECT_EQ(skill.Handle("go to youtube.com"), std::nullopt);  // the open skill's
    EXPECT_EQ(skill.Handle("close notepad"), "Closing Notepad.");
    EXPECT_EQ(skill.Handle("close the spotify app"), "Spotify isn't open.");
    EXPECT_EQ(skill.Handle("close the door"), std::nullopt);
    EXPECT_EQ(skill.Handle("go to sleep"), std::nullopt);
    EXPECT_EQ(desktop->Calls(), (Strings{"minimise", "switch:chrome", "switch:spotify", "switch:youtube.com",
                                         "close:notepad", "close:spotify"}));
}

// --- file search -------------------------------------------------------------

TEST(FileSearchSkill, Parses) {
    EXPECT_EQ(hc::ParseFileSearch("find the file called budget"), "budget");
    EXPECT_EQ(hc::ParseFileSearch("find files named invoice 2026"), "invoice 2026");
    EXPECT_EQ(hc::ParseFileSearch("where is my resume file"), "resume");
    EXPECT_EQ(hc::ParseFileSearch("search my files for tax return"), "tax return");
    EXPECT_EQ(hc::ParseFileSearch("find my phone"), std::nullopt);
    EXPECT_EQ(hc::ParseFileSearch("search for cheap flights"), std::nullopt);
    EXPECT_EQ(hc::ParseFileSearch("where is my car"), std::nullopt);

    auto desktop = std::make_shared<FakeDesktop>();
    hc::FileSearchSkill skill{desktop, "C:\\Users\\me"};
    EXPECT_EQ(skill.Handle("Find the file budget.xlsx"), "Searching your files for budget.xlsx.");
    EXPECT_EQ(desktop->Calls(), Strings{"find:budget.xlsx"});
}

// --- system info -------------------------------------------------------------

TEST(SystemInfoSkill, Answers) {
    auto desktop = std::make_shared<FakeDesktop>();
    hc::SystemInfoSkill skill{desktop};
    EXPECT_EQ(skill.Handle("how much battery is left"), "The battery is at 76 percent, and charging.");
    EXPECT_EQ(skill.Handle("what's the cpu usage"), "The CPU is at 12 percent.");
    EXPECT_EQ(skill.Handle("how much memory am i using"),
              "You're using 10 gigabytes of 32 gigabytes of memory, 31 percent.");
    EXPECT_EQ(skill.Handle("how much disk space is free"), "The C drive has 120 gigabytes free of 931 gigabytes.");
    EXPECT_EQ(skill.Handle("what's my ip address"), "Your local IP address is 192.168.1.20.");
    desktop->disks.push_back({.root = "W:\\", .total = 931ull << 30, .free = 120ull << 30});  // same volume again
    desktop->disks.push_back({.root = "D:\\", .total = 1863ull << 30, .free = 1000ull << 30});
    EXPECT_EQ(skill.Handle("how much disk space is free"),
              "The C drive has 120 gigabytes free of 931 gigabytes. The D drive has 1000 gigabytes free of 1.8 terabytes.");
    desktop->battery = {};
    EXPECT_EQ(skill.Handle("battery level"), "This computer doesn't have a battery; it's on mains power.");
    EXPECT_EQ(skill.Handle("where can i buy a car battery"), std::nullopt);
    EXPECT_EQ(skill.Handle("remember to buy more ram"), std::nullopt);
    EXPECT_EQ(skill.Handle("what's the weather"), std::nullopt);
    EXPECT_EQ(hc::SpokenBytes(1536ull << 20), "1.5 gigabytes");
}

// --- dictation ---------------------------------------------------------------

TEST(DictationSkill, Types) {
    EXPECT_EQ(hc::ParseDictation("Type this: See you at eight."), "See you at eight.");
    EXPECT_EQ(hc::ParseDictation("type hello world"), "hello world");
    EXPECT_EQ(hc::ParseDictation("Please type, Dear Sam,"), "Dear Sam,");
    EXPECT_EQ(hc::ParseDictation("typewriters are loud"), std::nullopt);
    EXPECT_EQ(hc::ParseDictation("type of dog is best"), std::nullopt);
    EXPECT_EQ(hc::ParseDictation("what type of dog"), std::nullopt);

    auto desktop = std::make_shared<FakeDesktop>();
    hc::DictationSkill skill{desktop};
    EXPECT_EQ(skill.Handle("Type this: Hello, Sam!"), "Typed.");
    EXPECT_EQ(skill.Handle("press enter"), "Done.");
    EXPECT_EQ(skill.Handle("type"), "What should I type? Say type, then the words.");
    EXPECT_EQ(desktop->Calls(), (Strings{"type:Hello, Sam!", "type:\n"}));
}

// --- screen ------------------------------------------------------------------

TEST(ScreenSkill, ScreenshotAndQuestion) {
    TestClock clock;
    auto desktop = std::make_shared<FakeDesktop>();
    std::vector<std::string> images;
    hc::test::TempDir dir;
    hc::ScreenSkill skill{desktop, dir.path(), clock.Source(),
                          [&](std::string_view, const std::vector<std::string>& imgs) {
                              images = imgs;
                              return std::expected<std::string, std::string>{"You're in Visual Studio."};
                          },
                          "qwen2.5vl:7b"};
    EXPECT_EQ(skill.Handle("take a screenshot"), "Screenshot saved to your pictures folder.");
    ASSERT_EQ(desktop->Calls().size(), 1u);
    EXPECT_TRUE(desktop->Calls()[0].starts_with("screenshot:screenshot-"));
    // The fake writes no file, so there's nothing to show the model.
    EXPECT_EQ(skill.Handle("what's on my screen"), "Sorry, I couldn't see your screen.");
    EXPECT_EQ(skill.Handle("turn up the screen brightness"), std::nullopt);
    EXPECT_EQ(skill.Handle("what's the weather"), std::nullopt);
}

TEST(ScreenSkill, Recognises) {
    EXPECT_TRUE(hc::IsScreenQuestion("what's on my screen"));
    EXPECT_TRUE(hc::IsScreenQuestion("read the error on my screen"));
    EXPECT_TRUE(hc::IsScreenQuestion("what am i looking at"));
    EXPECT_FALSE(hc::IsScreenQuestion("how do i clean my screen"));
    EXPECT_TRUE(hc::IsScreenshotRequest("take a screenshot"));
    EXPECT_FALSE(hc::IsScreenshotRequest("how do i take a screenshot on a mac"));
}

}  // namespace

TEST(AlarmSkill, SurvivesARestart) {
    hc::test::TempDir dir;
    TestClock clock;  // 2 PM
    {
        hc::AlarmSkill skill{std::make_shared<FakeDesktop>(), clock.Source(), hc::StateFile{dir.path() / "alarms.json"}};
        EXPECT_EQ(skill.Handle("remind me at 5 pm to call my mum"), "Okay, I'll remind you to call your mum at 5 PM.");
        EXPECT_EQ(skill.Handle("set an alarm for 7 am"), "Okay, alarm set for 7 AM tomorrow.");
    }
    clock.Advance(4h);  // the app was off at 5 PM
    hc::AlarmSkill again{std::make_shared<FakeDesktop>(), clock.Source(), hc::StateFile{dir.path() / "alarms.json"}};
    EXPECT_EQ(again.Pending(), 2u);
    EXPECT_EQ(again.Poll(), Strings{"It's 5 PM. Reminder: call your mum."});
    EXPECT_EQ(again.Handle("what alarms do i have"), "You have one: an alarm at 7 AM.");

    clock.Advance(30h);  // long past 7 AM: too stale to ring
    hc::AlarmSkill stale{std::make_shared<FakeDesktop>(), clock.Source(), hc::StateFile{dir.path() / "alarms.json"}};
    EXPECT_EQ(stale.Pending(), 0u);
}
