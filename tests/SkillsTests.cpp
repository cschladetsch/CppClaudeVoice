#include "Config.hpp"
#include "Skill.hpp"
#include "StateFile.hpp"
#include "TestUtil.hpp"
#include "skills/ClockSkill.hpp"
#include "skills/HelpSkill.hpp"
#include "skills/TimerSkill.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>

using namespace std::chrono_literals;
using hc::ClockSource;

namespace {

/// A clock the test moves by hand; "local" time is UTC.
struct FakeClock {
    std::chrono::system_clock::time_point t;
    ClockSource Source() {
        return ClockSource{
            .now = [this] { return t; },
            .local =
                [](std::chrono::system_clock::time_point tp) {
                    const auto days = std::chrono::floor<std::chrono::days>(tp);
                    const std::chrono::year_month_day ymd{days};
                    const std::chrono::hh_mm_ss hms{tp - days};
                    std::tm out{};
                    out.tm_year = static_cast<int>(ymd.year()) - 1900;
                    out.tm_mon = static_cast<int>(static_cast<unsigned>(ymd.month())) - 1;
                    out.tm_mday = static_cast<int>(static_cast<unsigned>(ymd.day()));
                    out.tm_wday = static_cast<int>(std::chrono::weekday{days}.c_encoding());
                    out.tm_hour = static_cast<int>(hms.hours().count());
                    out.tm_min = static_cast<int>(hms.minutes().count());
                    return out;
                },
        };
    }
};

FakeClock At(int y, unsigned mo, unsigned d, int h, int mi) {
    using namespace std::chrono;
    return FakeClock{sys_days{year{y} / month{mo} / day{d}} + hours{h} + minutes{mi}};
}

}  // namespace

TEST(ClockSkill, TellsTime) {
    auto clock = At(2026, 11, 28, 15, 5);
    hc::ClockSkill skill{clock.Source()};
    EXPECT_EQ(skill.Handle("What time is it?"), "It's 3:05 PM.");
    EXPECT_EQ(skill.Handle("what's the time"), "It's 3:05 PM.");
    clock.t = At(2026, 11, 28, 0, 0).t;
    EXPECT_EQ(skill.Handle("tell me the time please"), "It's 12 AM.");
}

TEST(ClockSkill, TellsDate) {
    auto clock = At(2026, 11, 28, 9, 30);
    hc::ClockSkill skill{clock.Source()};
    EXPECT_EQ(skill.Handle("What's the date today?"), "Today is Saturday, November 28th, 2026.");
    EXPECT_EQ(skill.Handle("what day is it"), "Today is Saturday, November 28th, 2026.");
    EXPECT_EQ(skill.Handle("what year is it"), "It's 2026.");
}

TEST(ClockSkill, IgnoresOtherQuestions) {
    auto clock = At(2026, 11, 28, 9, 30);
    hc::ClockSkill skill{clock.Source()};
    EXPECT_FALSE(skill.Handle("what was the date of the moon landing"));
    EXPECT_FALSE(skill.Handle("how much time is left on my timer"));
    EXPECT_FALSE(skill.Handle("what is time dilation"));
}

TEST(Duration, Parses) {
    EXPECT_EQ(hc::ParseDuration("set a timer for 5 minutes"), 300s);
    EXPECT_EQ(hc::ParseDuration("a 10-minute timer"), 600s);
    EXPECT_EQ(hc::ParseDuration("timer for ninety seconds"), 90s);
    EXPECT_EQ(hc::ParseDuration("twenty five minutes"), 1500s);
    EXPECT_EQ(hc::ParseDuration("an hour and a half"), 5400s);
    EXPECT_EQ(hc::ParseDuration("half an hour"), 1800s);
    EXPECT_EQ(hc::ParseDuration("a minute and a half"), 90s);
    EXPECT_EQ(hc::ParseDuration("2 hours and 10 minutes"), 7800s);
    EXPECT_EQ(hc::ParseDuration("1.5 hours"), 5400s);
    EXPECT_EQ(hc::ParseDuration("a couple of minutes"), 120s);
    EXPECT_FALSE(hc::ParseDuration("set an alarm for 7 am"));
    EXPECT_FALSE(hc::ParseDuration("set a timer"));
}

TEST(Duration, Formats) {
    EXPECT_EQ(hc::FormatDuration(300s), "5 minutes");
    EXPECT_EQ(hc::FormatDuration(61s), "1 minute and 1 second");
    EXPECT_EQ(hc::FormatDuration(3725s), "1 hour, 2 minutes and 5 seconds");
    EXPECT_EQ(hc::FormatDuration(0s), "0 seconds");
}

TEST(TimerSkill, SetsQueriesAndFires) {
    auto clock = At(2026, 11, 28, 12, 0);
    hc::TimerSkill timers{clock.Source()};
    EXPECT_EQ(timers.Handle("Set a timer for 5 minutes."), "Okay, a timer for 5 minutes, starting now.");
    EXPECT_EQ(timers.Pending(), 1u);
    EXPECT_TRUE(timers.Poll().empty());

    clock.t += 1min + 48s;
    EXPECT_EQ(timers.Handle("how much time is left on the timer"),
              "Your timer for 5 minutes has 3 minutes and 12 seconds left.");

    clock.t += 4min;
    const auto fired = timers.Poll();
    ASSERT_EQ(fired.size(), 1u);
    EXPECT_EQ(fired[0], "Your timer for 5 minutes is done.");
    EXPECT_EQ(timers.Pending(), 0u);
    EXPECT_TRUE(timers.Poll().empty());
}

TEST(TimerSkill, Reminders) {
    auto clock = At(2026, 11, 28, 12, 0);
    hc::TimerSkill timers{clock.Source()};
    EXPECT_EQ(timers.Handle("remind me in 10 minutes to call my mum"),
              "Okay, I'll remind you to call your mum in 10 minutes.");
    EXPECT_EQ(timers.Handle("remind me to check the oven in 2 minutes"),
              "Okay, I'll remind you to check the oven in 2 minutes.");
    clock.t += 3min;
    EXPECT_EQ(timers.Poll(), std::vector<std::string>{"Here's your reminder to check the oven."});
    clock.t += 10min;
    EXPECT_EQ(timers.Poll(), std::vector<std::string>{"Here's your reminder to call your mum."});
}

TEST(TimerSkill, CancelAndEdgeCases) {
    auto clock = At(2026, 11, 28, 12, 0);
    hc::TimerSkill timers{clock.Source()};
    EXPECT_EQ(timers.Handle("cancel the timer"), "You don't have any timers running.");
    ASSERT_TRUE(timers.Handle("set a 1 minute timer"));
    ASSERT_TRUE(timers.Handle("timer for 30 seconds"));
    EXPECT_EQ(timers.Handle("cancel all timers"), "Okay, I've cancelled all 2 timers.");
    EXPECT_EQ(timers.Pending(), 0u);
    EXPECT_NE(timers.Handle("set a timer")->find("How long"), std::string::npos);
    EXPECT_NE(timers.Handle("set an alarm for 7 am")->find("only set timers"), std::string::npos);
    EXPECT_EQ(timers.Handle("set a timer for 30 hours"), "I can set timers for up to 24 hours.");
    EXPECT_FALSE(timers.Handle("what's the capital of France"));
}

namespace {
bool Has(const std::optional<std::string>& s, std::string_view part) {
    return s && s->find(part) != std::string::npos;
}
std::shared_ptr<const std::vector<hc::SkillListing>> SmallCatalog() {
    return std::make_shared<const std::vector<hc::SkillListing>>(std::vector<hc::SkillListing>{
        {.priority = 20, .name = "help", .description = "\"what can you do\""},
        {.priority = 25,
         .name = "calc",
         .description = "sums: \"what's 17 times 23\", \"convert 5 miles to km\"",
         .summary = "do sums",
         .group = "Everyday"},
        {.priority = 30,
         .name = "timer",
         .description = "timers: \"set a timer for 5 minutes\", \"remind me in 10 minutes to ...\"",
         .summary = "set timers",
         .group = "Everyday"},
        {.priority = 62,
         .name = "media",
         .description = "play, pause, \"stop the music\", next",
         .summary = "play, pause and skip music",
         .group = "Music and sound"},
        {.priority = 70, .name = "dice", .description = "\"roll a d20\"", .origin = "dice.dll", .group = "Plugins"},
    });
}
}  // namespace

TEST(HelpSkill, ListsAbilities) {
    hc::HelpSkill help;
    for (auto ask : {"Help", "help.", "What can you do?", "what can I say", "please help"}) {
        EXPECT_TRUE(Has(help.Handle(ask), "Here's what I can do")) << ask;
    }
    EXPECT_FALSE(help.Handle("help me write a poem"));
    EXPECT_FALSE(help.Handle("help me with my essay"));
    EXPECT_FALSE(help.Handle("what's the weather"));
}

TEST(HelpSkill, EveryBuiltInIsDescribed) {
    for (const hc::SkillInfo* s : hc::SkillRegistry::All()) {
        if (s->name == "help") continue;
        EXPECT_FALSE(s->summary.empty()) << s->name << " has no spoken summary for help";
        EXPECT_FALSE(s->group.empty()) << s->name << " has no help group";
    }
    const auto all = hc::HelpSkill{}.Overview();
    for (auto part : {"Everyday:", "Music and sound:", "Your computer:", "set timers", "check share prices"}) {
        EXPECT_NE(all.find(part), std::string::npos) << part;
    }
}

TEST(HelpSkill, OverviewListsOnlyTheSessionsSkillsByGroup) {
    hc::HelpSkill help{SmallCatalog()};
    EXPECT_EQ(help.Overview(),
              "Here's what I can do. Everyday: do sums and set timers. Music and sound: play, pause and skip music. "
              "Plugins: dice. Say help with a topic, like help with timers, to hear what to say. For anything "
              "else, just ask me.");
}

TEST(HelpSkill, ExamplesForATopic) {
    hc::HelpSkill help{SmallCatalog()};
    EXPECT_EQ(help.Handle("help with timers"), "To set timers, say set a timer for 5 minutes.");
    EXPECT_EQ(help.Handle("Help me with the timer, please"), "To set timers, say set a timer for 5 minutes.");
    EXPECT_EQ(help.Handle("how do I use the calculator"),
              "To do sums, say what's 17 times 23 or convert 5 miles to km.");
    EXPECT_EQ(help.Handle("help dice"), "To use dice, say roll a d20.");
    EXPECT_EQ(help.Handle("what can I say about music"),
              "For music and sound, I can play, pause and skip music. Say help with one of those to hear what to "
              "say.");
    EXPECT_FALSE(help.Handle("help with my homework"));     // left to the LLM
    EXPECT_FALSE(help.Handle("how do I use git rebase"));   // not every word is a skill's
}

TEST(HelpSkill, ExamplePhrases) {
    EXPECT_EQ(hc::ExamplePhrases("x: \"a b\", \"c ...\", \"d\" (e)"), (std::vector<std::string>{"a b", "d"}));
    EXPECT_TRUE(hc::ExamplePhrases("no quotes").empty());
}

TEST(HelpSkill, BuildSkillsHandsItTheSessionsCatalog) {
    hc::Config c;
    c.onlySkills = {"help", "timer"};
    c.pluginDir = std::filesystem::path{"no-such-plugin-dir"};
    auto set = hc::BuildSkills(c, [](const std::string&) -> std::expected<std::string, std::string> { return ""; });
    const auto said = set.Handle("help");
    ASSERT_TRUE(said);
    EXPECT_NE(said->find("set timers"), std::string::npos);
    EXPECT_EQ(said->find("weather"), std::string::npos);  // disabled skills aren't offered
}

namespace {
struct Fixed final : hc::ISkill {
    std::string reply;
    explicit Fixed(std::string r) : reply(std::move(r)) {}
    std::string_view Name() const override { return "fixed"; }
    std::optional<std::string> Handle(std::string_view s) override {
        if (s.find("me") == std::string_view::npos) return std::nullopt;
        return reply;
    }
    std::vector<std::string> Poll() override { return {reply}; }
};
}  // namespace

TEST(SkillSet, FirstClaimWinsAndPollsAll) {
    hc::SkillSet set;
    set.Add(std::make_unique<Fixed>("two"), 20);
    set.Add(std::make_unique<Fixed>("one"), 10);  // lower priority number goes first
    EXPECT_EQ(set.Handle("me"), "one");
    EXPECT_FALSE(set.Handle("nothing"));
    EXPECT_EQ(set.Poll(), (std::vector<std::string>{"one", "two"}));
}

TEST(SkillRegistry, BuiltInsRegisterThemselves) {
    for (auto name : {"actions", "help", "timer", "clock", "weather", "volume", "open"}) {
        EXPECT_NE(hc::SkillRegistry::Find(name), nullptr) << name;
    }
    const auto all = hc::SkillRegistry::All();
    ASSERT_GE(all.size(), 7u);
    EXPECT_EQ(all.front()->name, "actions");  // the user's own phrases win
    EXPECT_TRUE(std::ranges::is_sorted(all, {}, &hc::SkillInfo::priority));
}

TEST(SkillRegistry, EnableAndDisable) {
    hc::Config c;
    c.pluginDir = "does-not-exist";
    EXPECT_TRUE(hc::SkillEnabled(c, "weather"));
    c.disabledSkills = {"weather"};
    EXPECT_FALSE(hc::SkillEnabled(c, "weather"));
    c.disabledSkills.clear();
    c.onlySkills = {"timer", "clock"};
    EXPECT_FALSE(hc::SkillEnabled(c, "weather"));
    EXPECT_TRUE(hc::SkillEnabled(c, "clock"));
    auto set = hc::BuildSkills(c);
    EXPECT_EQ(set.Names(), (std::vector<std::string>{"timer", "clock"}));
    c.skills = false;
    EXPECT_EQ(hc::BuildSkills(c).Size(), 0u);
    EXPECT_NE(hc::DescribeSkills(hc::Config{}).find("weather"), std::string::npos);
}

TEST(TimerSkill, SurvivesARestart) {
    hc::test::TempDir dir;
    auto clock = At(2026, 11, 28, 9, 0);
    const auto file = dir.path() / "state" / "timers.json";
    {
        hc::TimerSkill skill{clock.Source(), hc::StateFile{file}};
        EXPECT_EQ(skill.Handle("set a timer for 10 minutes"), "Okay, a timer for 10 minutes, starting now.");
        EXPECT_EQ(skill.Handle("remind me in an hour to call Sam"), "Okay, I'll remind you to call sam in 1 hour.");
    }
    ASSERT_TRUE(std::filesystem::exists(file));
    clock.t += 15min;
    hc::TimerSkill again{clock.Source(), hc::StateFile{file}};
    EXPECT_EQ(again.Pending(), 2u);
    EXPECT_EQ(again.Poll(), std::vector<std::string>{"Your timer for 10 minutes is done."});
    hc::TimerSkill third{clock.Source(), hc::StateFile{file}};
    EXPECT_EQ(third.Pending(), 1u);
    EXPECT_EQ(third.Handle("cancel the reminders"), "Okay, I've cancelled your timer.");
    EXPECT_EQ(hc::TimerSkill(clock.Source(), hc::StateFile{file}).Pending(), 0u);
}

TEST(TimerSkill, NoStateFileKeepsNothing) {
    auto clock = At(2026, 11, 28, 9, 0);
    hc::Config config;
    EXPECT_FALSE(hc::StateFileFor(config, "timers.json").Enabled());
    config.stateDir = "somewhere";
    EXPECT_EQ(hc::StateFileFor(config, "timers.json").Path(), std::filesystem::path{"somewhere"} / "timers.json");
}
