#include "skills/ClockSkill.hpp"

#include "Utterance.hpp"

#include <array>
#include <format>

namespace hc {
namespace {

HC_REGISTER_SKILL({.name = "clock",
                   .description = "\"what time is it\", \"what's the date\"",
                   .summary = "tell you the time and the date",
                   .group = "Everyday",
                   .priority = 40,
                   .make = [](const SkillContext& c) { return std::make_unique<ClockSkill>(c.clock); }});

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

}  // namespace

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

}  // namespace hc
