// Focus, translation, dev, display, network, read-aloud, follow-ups and routines.
#include "FakeDesktop.hpp"

#include "Assistant.hpp"
#include "Config.hpp"
#include "SpokenText.hpp"
#include "Tts.hpp"
#include "skills/DevSkill.hpp"
#include "skills/DisplaySkill.hpp"
#include "skills/FocusSkill.hpp"
#include "skills/NetworkSkill.hpp"
#include "skills/ReadAloudSkill.hpp"
#include "skills/TranslateSkill.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using hc::test::FakeDesktop;
using Strings = std::vector<std::string>;

struct FakeVolume final : hc::VolumeControl {
    bool muted = false;
    int sets = 0;
    std::expected<float, std::string> Get() override { return 0.5f; }
    std::expected<void, std::string> Set(float) override { return {}; }
    std::expected<bool, std::string> Muted() override { return muted; }
    std::expected<void, std::string> SetMuted(bool m) override {
        muted = m;
        ++sets;
        return {};
    }
};

struct MovableClock {
    std::shared_ptr<std::chrono::system_clock::time_point> now =
        std::make_shared<std::chrono::system_clock::time_point>(std::chrono::sys_days{std::chrono::year{2026} / 11 / 29} + 9h);
    hc::ClockSource Source() const {
        return {.now = [n = now] { return *n; },
                .local = [](std::chrono::system_clock::time_point t) {
                    const auto day = std::chrono::floor<std::chrono::days>(t);
                    const std::chrono::year_month_day ymd{day};
                    const std::chrono::hh_mm_ss hms{std::chrono::floor<std::chrono::seconds>(t - day)};
                    std::tm tm{};
                    tm.tm_year = static_cast<int>(ymd.year()) - 1900;
                    tm.tm_mon = static_cast<int>(static_cast<unsigned>(ymd.month())) - 1;
                    tm.tm_mday = static_cast<int>(static_cast<unsigned>(ymd.day()));
                    tm.tm_hour = static_cast<int>(hms.hours().count());
                    tm.tm_min = static_cast<int>(hms.minutes().count());
                    tm.tm_wday = static_cast<int>(std::chrono::weekday{day}.c_encoding());
                    return tm;
                }};
    }
    void Advance(std::chrono::minutes m) const { *now += m; }
};

// --- spoken text -------------------------------------------------------------

TEST(SpokenText, Helpers) {
    EXPECT_EQ(hc::SpokenClockTime(9, 0), "9 AM");
    EXPECT_EQ(hc::SpokenClockTime(12, 30), "12:30 PM");
    EXPECT_EQ(hc::SpokenClockTime(0, 0), "midnight");
    EXPECT_EQ(hc::SpokenClockTime(18, 5), "6:05 PM");
    EXPECT_EQ(hc::WithCommas(8452.31, 0), "8,452");
    EXPECT_EQ(hc::WithCommas(1234567.891, 2), "1,234,567.89");
    EXPECT_EQ(hc::WithCommas(-12.5, 1), "-12.5");
    EXPECT_EQ(hc::JoinAnd({"a", "b", "c"}), "a, b, and c");
    EXPECT_EQ(hc::DecodeEntities("Tom &amp; Jerry&#39;s &#x2019;"), "Tom & Jerry's \xE2\x80\x99");
    EXPECT_EQ(hc::PlainText("<p>Hello <b>there</b> .</p>&nbsp;x"), "Hello there. x");
    EXPECT_EQ(hc::Elements("<a><title>One</title><titles>no</titles><title><![CDATA[Two & co]]></title></a>", "title"),
              (Strings{"One", "Two & co"}));
}

TEST(Voices, MarksSplitAndDisplay) {
    const std::string said = "In French, thank you is: " + hc::VoiceMark("fr", "merci", "mair-see") + ".";
    const auto parts = hc::SplitVoices(said);
    ASSERT_EQ(parts.size(), 3u);
    EXPECT_EQ(parts[0].text, "In French, thank you is: ");
    EXPECT_EQ(parts[1].lang, "fr");
    EXPECT_EQ(parts[1].text, "merci");
    EXPECT_EQ(parts[1].fallback, "mair-see");
    EXPECT_EQ(hc::DisplayText(said), "In French, thank you is: merci (mair-see).");
    EXPECT_EQ(hc::DisplayText("no [marks] here"), "no [marks] here");
    hc::Config c;
    EXPECT_EQ(hc::ForeignVoice(c, "fr"), "fr_FR-siwis-medium");
    EXPECT_EQ(hc::ForeignVoice(c, "ja"), "");
    c.settings["voices.ja"] = "ja_JP-hi_fi_captain-medium";
    c.settings["voices.fr"] = "none";
    EXPECT_EQ(hc::ForeignVoice(c, "ja"), "ja_JP-hi_fi_captain-medium");
    EXPECT_EQ(hc::ForeignVoice(c, "fr"), "");
}

// --- follow-ups and routines ------------------------------------------------

TEST(FollowUp, Merges) {
    EXPECT_EQ(hc::MergeFollowUp("what's the weather in Melbourne", "and tomorrow?"),
              "what's the weather in melbourne tomorrow");
    EXPECT_EQ(hc::MergeFollowUp("what's the weather in Melbourne tomorrow", "what about in Paris"),
              "what's the weather tomorrow in paris");
    EXPECT_EQ(hc::MergeFollowUp("will it rain tomorrow", "how about on Friday?"), "will it rain on friday");
    EXPECT_EQ(hc::MergeFollowUp("what's 5 times 3", "and times 4"), "what's 5 times 3 times 4");
    EXPECT_EQ(hc::MergeFollowUp("what's the weather", "tell me a joke"), std::nullopt);
    EXPECT_EQ(hc::MergeFollowUp("what's the weather", "and"), std::nullopt);
}

TEST(Routines, DefaultsAndConfigured) {
    hc::Config c;
    EXPECT_EQ(hc::RoutineSteps(c, "Good morning!"),
              (Strings{"what time is it", "what's the weather today", "what's the news"}));
    c.settings["calendar.ics-url"] = "https://example.com/cal.ics";
    EXPECT_EQ(hc::RoutineSteps(c, "good morning computer").size(), 4u);
    c.settings["routines.home time"] = "what's the weather|what's on tomorrow";
    EXPECT_EQ(hc::RoutineSteps(c, "Home time."), (Strings{"what's the weather", "what's on tomorrow"}));
    EXPECT_TRUE(hc::RoutineSteps(c, "what's the weather").empty());
    c.settings["routines.good morning"] = "what time is it";
    EXPECT_EQ(hc::RoutineSteps(c, "good morning"), Strings{"what time is it"});
}

// --- focus -------------------------------------------------------------------

TEST(Focus, Parses) {
    using K = hc::FocusRequest::Kind;
    EXPECT_EQ(hc::ParseFocusRequest("focus for 25 minutes")->minutes, 25);
    EXPECT_EQ(hc::ParseFocusRequest("start a pomodoro")->kind, K::Start);
    EXPECT_EQ(hc::ParseFocusRequest("focus for an hour")->minutes, 60);
    EXPECT_EQ(hc::ParseFocusRequest("stop focusing")->kind, K::Stop);
    EXPECT_EQ(hc::ParseFocusRequest("how long is left in my focus session")->kind, K::Status);
    EXPECT_FALSE(hc::ParseFocusRequest("what is a pomodoro"));
    EXPECT_FALSE(hc::ParseFocusRequest("switch focus to chrome"));
    EXPECT_FALSE(hc::ParseFocusRequest("set a timer for 5 minutes"));
}

TEST(Focus, QuietsThenRestores) {
    auto desktop = std::make_shared<FakeDesktop>();
    auto volume = std::make_shared<FakeVolume>();
    MovableClock clock;
    hc::FocusSkill skill{desktop, volume, clock.Source(), {}};
    EXPECT_EQ(skill.Handle("focus for 25 minutes"),
              "Focusing for 25 minutes. Other apps are muted and notifications are paused.");
    EXPECT_TRUE(volume->muted);
    EXPECT_EQ(desktop->Calls(), Strings{"notifications:off"});
    clock.Advance(10min);
    EXPECT_EQ(skill.Handle("how much focus time is left"), "15 minutes of focus left.");
    EXPECT_TRUE(skill.Poll().empty());
    clock.Advance(15min);
    EXPECT_EQ(skill.Poll(), Strings{"Focus time's up. Take a 5 minute break."});
    EXPECT_FALSE(volume->muted);
    EXPECT_EQ(desktop->Calls(), (Strings{"notifications:off", "notifications:on"}));
    clock.Advance(5min);
    EXPECT_EQ(skill.Poll(), Strings{"Break's over. Say focus to start another session."});
}

TEST(Focus, LeavesAnAlreadyMutedPcMutedAndStopsEarly) {
    auto desktop = std::make_shared<FakeDesktop>();
    auto volume = std::make_shared<FakeVolume>();
    volume->muted = true;
    MovableClock clock;
    hc::FocusSkill skill{desktop, volume, clock.Source(), {.minutes = 50}};
    EXPECT_EQ(skill.Handle("start focus mode"), "Focusing for 50 minutes. Notifications are paused.");
    EXPECT_EQ(skill.Handle("end focus"), "Focus session ended. Sound and notifications are back.");
    EXPECT_TRUE(volume->muted);  // it was muted before: not ours to undo
    EXPECT_EQ(volume->sets, 0);
    EXPECT_EQ(skill.Handle("stop focusing"), "You're not in a focus session.");
}

// --- translate -----------------------------------------------------------------

TEST(Translate, Parses) {
    auto r = hc::ParseTranslateRequest("How do you say thank you very much in Japanese?");
    ASSERT_TRUE(r);
    EXPECT_EQ(r->text, "thank you very much");
    EXPECT_EQ(r->language, "Japanese");
    EXPECT_EQ(r->code, "ja");
    EXPECT_EQ(hc::ParseTranslateRequest("translate where is the station into French")->text, "where is the station");
    EXPECT_EQ(hc::ParseTranslateRequest("what's goodbye in spanish")->code, "es");
    EXPECT_FALSE(hc::ParseTranslateRequest("what's the time in japan"));
    EXPECT_FALSE(hc::ParseTranslateRequest("what's the weather in french polynesia"));
    EXPECT_FALSE(hc::ParseTranslateRequest("I love french"));
}

TEST(Translate, SpeaksInTheLanguagesVoice) {
    const hc::TranslateRequest r{.text = "thank you", .language = "Japanese", .code = "ja"};
    EXPECT_EQ(hc::TranslateSkill::Reply(r, "ありがとう\nSay: arigatou"),
              "In Japanese, thank you is: [[ja:ありがとう|arigatou]].");
    EXPECT_EQ(hc::TranslateSkill::Reply(r, "Translation: \"ありがとう\"\nPronounced: arigatou."),
              "In Japanese, thank you is: [[ja:ありがとう|arigatou]].");
    EXPECT_FALSE(hc::TranslateSkill::Reply(r, "  \n"));

    std::string asked;
    hc::TranslateSkill skill{[&](std::string_view prompt, const std::vector<std::string>&) {
        asked = prompt;
        return std::expected<std::string, std::string>{"merci\nSay: mair-see"};
    }};
    EXPECT_EQ(skill.Handle("how do I say thanks in French"), "In French, thanks is: [[fr:merci|mair-see]].");
    EXPECT_NE(asked.find("into French"), std::string::npos);
    EXPECT_EQ(skill.Handle("what's the weather"), std::nullopt);
}

// --- dev ------------------------------------------------------------------------

TEST(Dev, DescribesGitStatus) {
    EXPECT_EQ(hc::DevSkill::DescribeStatus("## master...origin/master [ahead 2]\n M src/a.cpp\n M b.cpp\n?? new.txt\n"),
              "On master, 2 commits ahead. 2 changed files and 1 untracked file.");
    EXPECT_EQ(hc::DevSkill::DescribeStatus("## main...origin/main\n"), "On main. Nothing to commit, the working tree is clean.");
    EXPECT_EQ(hc::DevSkill::DescribeStatus("## dev...origin/dev [ahead 1, behind 3]\nUU x.cpp\n"),
              "On dev, 1 commit ahead and 3 commits behind. 1 file with conflicts.");
    EXPECT_EQ(hc::DevSkill::GitHubRepoFromRemote("git@github.com:cschladetsch/CppComputerVoice.git\n"),
              "cschladetsch/CppComputerVoice");
    EXPECT_EQ(hc::DevSkill::GitHubRepoFromRemote("https://github.com/me/repo"), "me/repo");
    EXPECT_EQ(hc::DevSkill::GitHubRepoFromRemote("https://gitlab.com/me/repo"), "");
    EXPECT_EQ(hc::DevSkill::LastError("ok\nC:\\src\\foo\\bar.cpp(12,3): error C2065: 'x': undeclared\nninja: build stopped\n"),
              "bar.cpp: error C2065: 'x': undeclared");
}

TEST(Dev, RunsGitGhAndBuilds) {
    std::vector<std::vector<std::string>> ran;
    auto run = [&](const std::vector<std::string>& argv, std::chrono::milliseconds) -> std::expected<hc::ProcessOutput, std::string> {
        ran.push_back(argv);
        if (argv[0] == "git" && argv[3] == "status") return hc::ProcessOutput{0, "## master...origin/master\n M a.cpp\n"};
        if (argv[0] == "git" && argv[3] == "remote") return hc::ProcessOutput{0, "git@github.com:me/app.git\n"};
        if (argv[0] == "gh" && argv[1] == "run" && argv[2] == "list") {
            return hc::ProcessOutput{0, R"([{"databaseId":7,"status":"completed","conclusion":"failure","name":"CI","headBranch":"master","displayTitle":"Add skills"}])"};
        }
        if (argv[0] == "gh" && argv[2] == "view") {
            return hc::ProcessOutput{0, R"({"jobs":[{"name":"windows","conclusion":"failure","steps":[{"name":"Checkout","conclusion":"success"},{"name":"Test","conclusion":"failure"}]},{"name":"linux","conclusion":"success"}]})"};
        }
        return hc::ProcessOutput{1, "src/x.cpp:3:1: error: expected ';'\n"};
    };
    auto desktop = std::make_shared<FakeDesktop>();
    hc::DevSkill skill{{.repo = "/work/app", .repos = {}, .build = "make", .test = "make test", .githubRepo = {}}, run, desktop};
    EXPECT_EQ(skill.Handle("what's the git status"), "On master. 1 changed file.");
    EXPECT_EQ(skill.Handle("what's failing in CI"),
              "The latest CI run, CI for \"Add skills\", failed. It failed in windows at the step Test.");
    EXPECT_EQ(ran[2], (Strings{"gh", "run", "list", "-R", "me/app", "--limit", "10", "--json",
                               "databaseId,status,conclusion,name,headBranch,displayTitle"}));
    EXPECT_EQ(skill.Handle("run the build"), "Running the build for app. I'll tell you how it goes.");
    skill.Wait();
    EXPECT_EQ(skill.Poll(), Strings{"The build for app failed. The last error was: x.cpp: error: expected ';'"});
    EXPECT_EQ(skill.Handle("open the repo in vs code"), "Opening app in VS Code.");
    EXPECT_EQ(desktop->Calls().back().substr(0, 18), "open:vscode://file");
    EXPECT_EQ(skill.Handle("what's the weather"), std::nullopt);
}

// --- display ----------------------------------------------------------------------

TEST(Display, BrightnessThemeAndScreens) {
    auto desktop = std::make_shared<FakeDesktop>();
    hc::DisplaySkill skill{desktop};
    EXPECT_EQ(skill.Handle("set the brightness to 40 percent"), "Brightness set to 40 percent.");
    EXPECT_EQ(skill.Handle("brighter"), "Brightness set to 60 percent.");
    EXPECT_EQ(skill.Handle("dim the screen"), "Brightness set to 40 percent.");
    EXPECT_EQ(skill.Handle("what's the brightness"), "The brightness is 40 percent.");
    EXPECT_EQ(skill.Handle("max brightness"), "Brightness set to 100 percent.");
    EXPECT_EQ(skill.Handle("dim the kitchen lights"), std::nullopt);
    EXPECT_EQ(skill.Handle("turn on dark mode"), "Dark mode is on.");
    EXPECT_EQ(skill.Handle("switch to light mode"), "Light mode is on.");
    EXPECT_EQ(skill.Handle("turn off dark mode"), "Light mode is on.");
    EXPECT_EQ(skill.Handle("extend the displays"), "Extending the displays.");
    EXPECT_EQ(skill.Handle("second screen only"), "Second screen only.");
    EXPECT_EQ(skill.Handle("mirror my screen"), "Duplicating the screen.");
    EXPECT_NE(skill.Handle("turn on night light")->find("opened its settings"), std::string::npos);
    EXPECT_EQ(skill.Handle("what's on my screen"), std::nullopt);
    EXPECT_EQ(desktop->Calls(), (Strings{"brightness:40", "brightness:60", "brightness:40", "brightness:100", "dark",
                                         "light", "light", "project:extend", "project:second", "project:duplicate",
                                         "open:ms-settings:nightlight"}));
}

// --- network ------------------------------------------------------------------------

TEST(Network, OnlineWifiAndIp) {
    auto desktop = std::make_shared<FakeDesktop>();
    bool up = true;
    hc::FetchFn fetch = [&](const std::string& url) -> std::expected<std::string, std::string> {
        if (!up) return std::unexpected("no route");
        if (url.find("ipify") != std::string::npos) return "203.0.113.7\n";
        return "Microsoft Connect Test";
    };
    hc::NetworkSkill skill{desktop, fetch, [] { return hc::NetworkSkill::Speed{87.4, 12ms}; }};
    EXPECT_TRUE(skill.Handle("am I online")->starts_with("Yes, you're online."));
    EXPECT_EQ(skill.Handle("what's my public IP address"), "Your public IP address is 203.0.113.7.");
    EXPECT_EQ(skill.Handle("what wifi am i on"), "You're on HomeNet, with a 88 percent signal.");
    EXPECT_EQ(skill.Handle("turn off the wifi"), "Wi-Fi is off. Say turn Wi-Fi on to reconnect.");
    up = false;
    EXPECT_EQ(skill.Handle("is the internet working"), "No, I can't reach the internet. Wi-Fi is turned off.");
    EXPECT_EQ(skill.Handle("turn wifi on"), "Wi-Fi is on.");
    EXPECT_EQ(desktop->Calls(), (Strings{"wifi:off", "wifi:on"}));
    EXPECT_EQ(skill.Handle("run a speed test"), "Running a speed test. This takes about fifteen seconds.");
    skill.Wait();
    EXPECT_EQ(skill.Poll(), Strings{"Your download speed is about 87 megabits per second, with 12 milliseconds of latency."});
    EXPECT_EQ(skill.Handle("what's my ip"), std::nullopt);  // local address: sysinfo's
}

// --- read aloud -----------------------------------------------------------------------

TEST(ReadAloud, ArticleText) {
    const std::string html = R"(<html><head><title>Big News | The Paper</title><script>var x = "<p>no</p>";</script></head>
<body><nav><ul><li><a>Home</a></li></ul></nav>
<article><h1>Big News</h1><p class="byline">By Me</p>
<p>The first paragraph of the story, long enough to keep.</p>
<figure><p>A caption that should not be read aloud at all here.</p></figure>
<h2>Then</h2><p>The second paragraph &amp; its <a href="#">link</a> text</p></article>
<footer><p>Copyright notice that is long enough to be a paragraph.</p></footer></body></html>)";
    EXPECT_EQ(hc::ReadAloudSkill::ArticleText(html),
              "Big News.\nThe first paragraph of the story, long enough to keep.\nThen.\nThe second paragraph & its link text.");
}

TEST(ReadAloud, SelectionAndPage) {
    auto desktop = std::make_shared<FakeDesktop>();
    std::string fetched;
    hc::ReadAloudSkill skill{desktop,
                             [&](const std::string& url) -> std::expected<std::string, std::string> {
                                 fetched = url;
                                 return "<title>T</title><p>This paragraph is the whole article and it is long enough "
                                        "for reading out loud.</p>";
                             },
                             60};
    EXPECT_EQ(skill.Handle("read this"), "Select some text first, then ask me to read it.");
    desktop->selection = "Hello\r\n  world.";
    EXPECT_EQ(skill.Handle("read this out loud"), "Hello world.");
    EXPECT_EQ(skill.Handle("read this page"), "Bring the browser to the front with the page open, then ask me again.");
    desktop->browserUrl = "https://example.com/story";
    const auto page = skill.Handle("read the article");
    EXPECT_EQ(fetched, "https://example.com/story");
    ASSERT_TRUE(page);
    EXPECT_TRUE(page->starts_with("T.\nThis paragraph"));
    EXPECT_NE(page->find("That's the first part."), std::string::npos);
    EXPECT_EQ(skill.Handle("read my clipboard"), std::nullopt);
}

}  // namespace
