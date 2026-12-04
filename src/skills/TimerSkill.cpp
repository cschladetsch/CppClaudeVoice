#include "skills/TimerSkill.hpp"

#include <spdlog/spdlog.h>

#include "Utterance.hpp"

#include <algorithm>
#include <cmath>
#include <format>

namespace hc {
namespace {

HC_REGISTER_SKILL({.name = "timer",
                   .description = "timers and reminders: \"set a timer for 5 minutes\", \"remind me in 10 minutes to ...\"",
                   .summary = "set timers",
                   .group = "Everyday",
                   .priority = 30,
                   .make = [](const SkillContext& c) {
                       return std::make_unique<TimerSkill>(c.clock, StateFileFor(c.config, "timers.json"));
                   }});

bool At(const std::vector<std::string>& t, std::size_t i, std::string_view w) { return i < t.size() && t[i] == w; }

std::string Plural(long long n, std::string_view unit) {
    return std::format("{} {}{}", n, unit, n == 1 ? "" : "s");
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
    for (const auto& w : SplitWords(text)) {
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

std::optional<std::chrono::seconds> ParseDuration(std::string_view normalizedText) {
    std::string text{normalizedText};
    std::ranges::replace(text, '-', ' ');
    const auto t = SplitWords(text);

    double total = 0;
    bool found = false;
    for (std::size_t i = 0; i < t.size();) {
        auto num = ParseNumberAt(t, i);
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

namespace {

std::int64_t ToEpoch(std::chrono::system_clock::time_point t) {
    return std::chrono::duration_cast<std::chrono::seconds>(t.time_since_epoch()).count();
}
std::chrono::system_clock::time_point FromEpoch(std::int64_t s) {
    return std::chrono::system_clock::time_point{std::chrono::seconds{s}};
}
constexpr std::chrono::hours kStale{12};

}  // namespace

TimerSkill::TimerSkill(ClockSource clock, StateFile state) : clock_(std::move(clock)), state_(std::move(state)) {
    const auto saved = state_.Load();
    if (!saved.is_array()) return;
    const auto now = clock_.now();
    for (const auto& t : saved) {
        if (!t.is_object() || !t.contains("due")) continue;
        Timer timer{.due = FromEpoch(t.value("due", std::int64_t{0})),
                    .length = std::chrono::seconds{t.value("length", std::int64_t{0})},
                    .reminder = t.value("reminder", ""),
                    .isReminder = t.value("isReminder", false)};
        if (now - timer.due > kStale) continue;
        timers_.push_back(std::move(timer));
    }
    if (!timers_.empty()) spdlog::info("timers: {} carried over from last time", timers_.size());
}

void TimerSkill::Save() const {
    if (!state_.Enabled()) return;
    nlohmann::json out = nlohmann::json::array();
    for (const auto& t : timers_) {
        out.push_back({{"due", ToEpoch(t.due)},
                       {"length", t.length.count()},
                       {"reminder", t.reminder},
                       {"isReminder", t.isReminder}});
    }
    state_.Save(out);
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
        Save();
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
    Save();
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
    if (!out.empty()) Save();
    return out;
}

}  // namespace hc
