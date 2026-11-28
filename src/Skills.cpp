#include "Skills.hpp"

#include "Actions.hpp"
#include "Config.hpp"
#include "CustomActions.hpp"
#include "Http.hpp"
#include "Utterance.hpp"
#include "Weather.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <format>
#include <ranges>

namespace hc {
namespace {

std::vector<std::string> Words(std::string_view s) {
    std::vector<std::string> out;
    for (auto w : s | std::views::split(' ')) {
        if (!std::ranges::empty(w)) out.emplace_back(w.begin(), w.end());
    }
    return out;
}

bool AnyWord(std::string_view s, std::initializer_list<std::string_view> words) {
    return std::ranges::any_of(words, [&](std::string_view w) { return HasWord(s, w); });
}

bool AnyPhrase(std::string_view s, std::initializer_list<std::string_view> phrases) {
    return std::ranges::any_of(phrases, [&](std::string_view p) { return HasPhrase(s, p); });
}

bool OneOf(std::string_view s, std::initializer_list<std::string_view> options) {
    return std::ranges::contains(options, s);
}

std::string Plural(long long n, std::string_view unit) {
    return std::format("{} {}{}", n, unit, n == 1 ? "" : "s");
}

std::string_view Ordinal(int day) {
    if (day % 100 >= 11 && day % 100 <= 13) return "th";
    switch (day % 10) {
        case 1: return "st";
        case 2: return "nd";
        case 3: return "rd";
        default: return "th";
    }
}

constexpr std::array<std::string_view, 7> kWeekdays{"Sunday",   "Monday", "Tuesday", "Wednesday",
                                                    "Thursday", "Friday", "Saturday"};
constexpr std::array<std::string_view, 12> kMonths{"January", "February", "March",     "April",   "May",      "June",
                                                   "July",    "August",   "September", "October", "November", "December"};

std::string SpokenTime(const std::tm& t) {
    const int h12 = t.tm_hour % 12 == 0 ? 12 : t.tm_hour % 12;
    const std::string_view ampm = t.tm_hour < 12 ? "AM" : "PM";
    if (t.tm_min == 0) return std::format("{} {}", h12, ampm);
    return std::format("{}:{:02} {}", h12, t.tm_min, ampm);
}

std::string SpokenDate(const std::tm& t) {
    return std::format("{}, {} {}{}, {}", kWeekdays[static_cast<std::size_t>(t.tm_wday % 7)],
                       kMonths[static_cast<std::size_t>(t.tm_mon % 12)], t.tm_mday, Ordinal(t.tm_mday),
                       t.tm_year + 1900);
}

// --- durations -------------------------------------------------------------

struct Num {
    double value;
    std::size_t next;
};

std::optional<int> SmallNumber(std::string_view w) {
    static constexpr std::array<std::string_view, 20> kOnes{
        "zero",    "one",     "two",       "three",    "four",     "five",    "six",
        "seven",   "eight",   "nine",      "ten",      "eleven",   "twelve",  "thirteen",
        "fourteen", "fifteen", "sixteen",  "seventeen", "eighteen", "nineteen"};
    for (std::size_t i = 0; i < kOnes.size(); ++i) {
        if (kOnes[i] == w) return static_cast<int>(i);
    }
    return std::nullopt;
}

std::optional<int> Tens(std::string_view w) {
    static constexpr std::array<std::string_view, 8> kTens{"twenty", "thirty",  "forty",  "fifty",
                                                           "sixty",  "seventy", "eighty", "ninety"};
    for (std::size_t i = 0; i < kTens.size(); ++i) {
        if (kTens[i] == w) return static_cast<int>(20 + 10 * i);
    }
    return std::nullopt;
}

bool At(const std::vector<std::string>& t, std::size_t i, std::string_view w) { return i < t.size() && t[i] == w; }

std::optional<Num> NumberAt(const std::vector<std::string>& t, std::size_t i) {
    if (i >= t.size()) return std::nullopt;
    const std::string& w = t[i];
    if (w == "half" && (At(t, i + 1, "a") || At(t, i + 1, "an"))) return Num{0.5, i + 2};
    if ((w == "a" || w == "an") && At(t, i + 1, "couple") && At(t, i + 2, "of")) return Num{2, i + 3};
    if (w == "couple" && At(t, i + 1, "of")) return Num{2, i + 2};
    if (w == "a" || w == "an") {
        if (At(t, i + 1, "hundred")) return Num{100, i + 2};
        return Num{1, i + 1};
    }
    if (!w.empty() && std::isdigit(static_cast<unsigned char>(w.front()))) {
        double v = 0;
        auto [p, ec] = std::from_chars(w.data(), w.data() + w.size(), v);
        if (ec != std::errc{} || p != w.data() + w.size()) return std::nullopt;
        return Num{v, i + 1};
    }
    double v = 0;
    std::size_t next = i;
    if (auto tens = Tens(w)) {
        v = *tens;
        next = i + 1;
        if (next < t.size()) {
            if (auto ones = SmallNumber(t[next]); ones && *ones > 0 && *ones < 10) {
                v += *ones;
                ++next;
            }
        }
    } else if (auto small = SmallNumber(w)) {
        v = *small;
        next = i + 1;
    } else {
        return std::nullopt;
    }
    if (At(t, next, "hundred")) {
        v *= 100;
        ++next;
    }
    return Num{v, next};
}

std::optional<int> UnitAt(const std::vector<std::string>& t, std::size_t i) {
    if (i >= t.size()) return std::nullopt;
    const std::string& w = t[i];
    if (OneOf(w, {"hour", "hours", "hr", "hrs"})) return 3600;
    if (OneOf(w, {"minute", "minutes", "min", "mins"})) return 60;
    if (OneOf(w, {"second", "seconds", "sec", "secs"})) return 1;
    return std::nullopt;
}

bool AndAHalf(const std::vector<std::string>& t, std::size_t i) {
    return At(t, i, "and") && At(t, i + 1, "a") && At(t, i + 2, "half");
}

std::string PersonSwap(std::string_view text) {
    std::string out;
    for (const auto& w : Words(text)) {
        std::string_view r = w;
        if (w == "my") r = "your";
        else if (w == "me" || w == "i") r = "you";
        else if (w == "mine") r = "yours";
        else if (w == "myself") r = "yourself";
        else if (w == "i'm") r = "you're";
        if (!out.empty()) out += ' ';
        out += r;
    }
    return out;
}

}  // namespace

// ---------------------------------------------------------------------------

void SkillSet::Add(std::unique_ptr<Skill> skill) { skills_.push_back(std::move(skill)); }

std::optional<std::string> SkillSet::Handle(std::string_view request) {
    for (auto& s : skills_) {
        if (auto said = s->Handle(request)) {
            spdlog::debug("skill '{}' handled '{}'", s->Name(), request);
            return said;
        }
    }
    return std::nullopt;
}

std::vector<std::string> SkillSet::Poll() {
    std::vector<std::string> out;
    for (auto& s : skills_) {
        for (auto& line : s->Poll()) out.push_back(std::move(line));
    }
    return out;
}

FetchFn DefaultFetch() {
    return [](const std::string& url) { return HttpGetText(url, std::chrono::seconds{8}); };
}

ClockSource ClockSource::System() {
    return ClockSource{
        .now = [] { return std::chrono::system_clock::now(); },
        .local =
            [](std::chrono::system_clock::time_point tp) {
                const std::time_t t = std::chrono::system_clock::to_time_t(tp);
                std::tm out{};
#if defined(_WIN32)
                localtime_s(&out, &t);
#else
                localtime_r(&t, &out);
#endif
                return out;
            },
    };
}

SkillSet MakeDefaultSkills(const Config& config, FetchFn fetch, ClockSource clock) {
    SkillSet set;
    // The user's own phrases win, so they can override a built-in.
    set.Add(std::make_unique<CustomActionSkill>(config.actionsFile.value_or(DefaultActionsFile())));
    set.Add(std::make_unique<HelpSkill>());
    set.Add(std::make_unique<TimerSkill>(clock));
    set.Add(std::make_unique<ClockSkill>(clock));
    set.Add(std::make_unique<WeatherSkill>(std::move(fetch), WeatherOptions{.location = config.location,
                                                                            .units = config.units}));
    set.Add(std::make_unique<OpenSkill>());
    return set;
}

// --- help ------------------------------------------------------------------

std::optional<std::string> HelpSkill::Handle(std::string_view request) {
    const std::string n = NormalizeRequest(request);
    if (!OneOf(n, {"help", "help me", "what can you do", "what can you do for me", "what are your skills",
                   "what skills do you have", "what commands do you know", "what can i ask you", "what can i say",
                   "what do you do"})) {
        return std::nullopt;
    }
    return "I can tell you the time and date, the weather here or in another city, set timers and reminders, open "
           "apps, folders and websites, and search the web. For anything else, just ask me a question.";
}

// --- clock -----------------------------------------------------------------

std::optional<std::string> ClockSkill::Handle(std::string_view request) {
    const std::string n = NormalizeRequest(request);
    if (AnyWord(n, {"timer", "timers", "alarm", "reminder"})) return std::nullopt;
    const std::tm t = clock_.local(clock_.now());

    const bool asksTime =
        HasPhrase(n, "time is it") ||
        OneOf(n, {"time", "the time", "what's the time", "what is the time", "tell me the time", "current time",
                  "what's the current time", "what is the current time", "do you have the time", "got the time",
                  "what time", "what's the time now", "what is the time now"});
    if (asksTime) {
        if (HasPhrase(n, "time is it in")) return std::format("I only know the time here. It's {}.", SpokenTime(t));
        return std::format("It's {}.", SpokenTime(t));
    }

    const bool asksDate = !AnyWord(n, {"of", "when", "was", "did", "born"}) &&
                          (HasPhrase(n, "the date") || HasPhrase(n, "today's date") || HasPhrase(n, "what day is it") ||
                           HasPhrase(n, "what day is today") || HasPhrase(n, "which day is it") ||
                           OneOf(n, {"date", "what's today", "what is today", "what day", "what's the day"}));
    if (asksDate) return std::format("Today is {}.", SpokenDate(t));

    if (HasPhrase(n, "what year is it")) return std::format("It's {}.", t.tm_year + 1900);
    if (HasPhrase(n, "what month is it")) return std::format("It's {}.", kMonths[static_cast<std::size_t>(t.tm_mon % 12)]);
    return std::nullopt;
}

// --- timers ----------------------------------------------------------------

std::optional<std::chrono::seconds> ParseDuration(std::string_view normalizedText) {
    std::string text{normalizedText};
    std::ranges::replace(text, '-', ' ');
    const auto t = Words(text);

    double total = 0;
    bool found = false;
    for (std::size_t i = 0; i < t.size();) {
        auto num = NumberAt(t, i);
        if (!num) {
            if (found && t[i] == "and") {
                ++i;
                continue;
            }
            if (found) break;
            ++i;
            continue;
        }
        std::size_t j = num->next;
        double v = num->value;
        if (AndAHalf(t, j)) {
            v += 0.5;
            j += 3;
        }
        auto unit = UnitAt(t, j);
        if (!unit) {
            if (found) break;
            ++i;
            continue;
        }
        ++j;
        if (AndAHalf(t, j)) {
            v += 0.5;
            j += 3;
        }
        total += v * *unit;
        found = true;
        i = j;
    }
    if (!found || total < 1) return std::nullopt;
    return std::chrono::seconds{std::llround(total)};
}

std::string FormatDuration(std::chrono::seconds d) {
    const long long total = d.count();
    const long long h = total / 3600, m = total % 3600 / 60, s = total % 60;
    std::vector<std::string> parts;
    if (h > 0) parts.push_back(Plural(h, "hour"));
    if (m > 0) parts.push_back(Plural(m, "minute"));
    if (s > 0 || parts.empty()) parts.push_back(Plural(s, "second"));
    if (parts.size() == 1) return parts[0];
    std::string out;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) out += i + 1 == parts.size() ? " and " : ", ";
        out += parts[i];
    }
    return out;
}

std::size_t TimerSkill::Pending() const {
    std::scoped_lock lock{mutex_};
    return timers_.size();
}

std::optional<std::string> TimerSkill::Handle(std::string_view request) {
    const std::string n = NormalizeRequest(request);
    const bool timerWord = AnyWord(n, {"timer", "timers", "countdown", "alarm", "alarms"});
    const bool reminderWord = AnyWord(n, {"reminder", "reminders"});
    const bool remindMe = n.starts_with("remind me");
    const auto now = clock_.now();
    std::scoped_lock lock{mutex_};

    if ((timerWord || reminderWord) && AnyWord(n, {"cancel", "stop", "delete", "clear", "remove", "off"})) {
        if (timers_.empty()) return "You don't have any timers running.";
        const auto count = timers_.size();
        timers_.clear();
        return count == 1 ? "Okay, I've cancelled your timer." : std::format("Okay, I've cancelled all {} timers.", count);
    }

    const bool asksRemaining =
        ((timerWord || reminderWord) && (AnyPhrase(n, {"how long", "how much", "left", "remaining", "check"}))) ||
        n.starts_with("how much time is left") || n.starts_with("how long is left") || n.starts_with("how long left") ||
        n == "time left";
    if (asksRemaining) {
        if (timers_.empty()) return "You don't have any timers running.";
        const auto next = std::ranges::min_element(timers_, {}, &Timer::due);
        const auto left = std::chrono::ceil<std::chrono::seconds>(next->due - now);
        const std::string what = !next->isReminder      ? std::format("Your timer for {}", FormatDuration(next->length))
                                 : next->reminder.empty() ? std::string{"Your reminder"}
                                                          : std::format("Your reminder to {}", next->reminder);
        std::string out = std::format("{} has {} left.", what, FormatDuration(std::max(left, std::chrono::seconds{0})));
        if (timers_.size() > 1) out = std::format("You have {} timers. The next one: {}", timers_.size(), out);
        return out;
    }

    if (!timerWord && !remindMe) return std::nullopt;
    const auto length = ParseDuration(n);
    if (!length) {
        if (remindMe) return "When should I remind you? Say, for example, remind me in ten minutes to check the oven.";
        if (HasWord(n, "alarm")) return "I can only set timers for a length of time, such as a timer for ten minutes.";
        if (AnyWord(n, {"set", "start", "make", "create", "new"})) {
            return "How long should the timer be? Say, for example, set a timer for ten minutes.";
        }
        return std::nullopt;  // "what is a timer", etc.
    }
    if (*length > std::chrono::hours{24}) return "I can set timers for up to 24 hours.";

    std::string reminder;
    if (remindMe) {
        std::string rest = n.substr(std::string_view{"remind me"}.size());
        if (auto to = rest.find(" to "); to != std::string::npos) {
            reminder = rest.substr(to + 4);
            // "remind me to call Sam in 10 minutes": drop the trailing time.
            if (auto in = reminder.rfind(" in "); in != std::string::npos && ParseDuration(reminder.substr(in))) {
                reminder.erase(in);
            }
            // "remind me in 10 minutes to call Sam" leaves nothing to strip.
        }
        reminder = PersonSwap(reminder);
    }
    timers_.push_back(Timer{.due = now + *length, .length = *length, .reminder = reminder, .isReminder = remindMe});
    if (remindMe && !reminder.empty()) {
        return std::format("Okay, I'll remind you to {} in {}.", reminder, FormatDuration(*length));
    }
    if (remindMe) return std::format("Okay, I'll remind you in {}.", FormatDuration(*length));
    return std::format("Okay, a timer for {}, starting now.", FormatDuration(*length));
}

std::vector<std::string> TimerSkill::Poll() {
    const auto now = clock_.now();
    std::vector<std::string> out;
    std::scoped_lock lock{mutex_};
    std::ranges::sort(timers_, {}, &Timer::due);
    while (!timers_.empty() && timers_.front().due <= now) {
        const Timer& t = timers_.front();
        out.push_back(!t.isReminder        ? std::format("Your timer for {} is done.", FormatDuration(t.length))
                      : t.reminder.empty() ? std::string{"Here's your reminder."}
                                           : std::format("Here's your reminder to {}.", t.reminder));
        timers_.erase(timers_.begin());
    }
    return out;
}

// --- open ------------------------------------------------------------------

std::optional<std::string> OpenSkill::Handle(std::string_view request) {
    auto action = ActionRouter{}.Match(request);
    if (!action) return std::nullopt;
    return Perform(*action);
}

}  // namespace hc
