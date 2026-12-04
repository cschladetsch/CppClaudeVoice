#include "skills/AlarmSkill.hpp"

#include "Utterance.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <charconv>
#include <format>

namespace hc {
namespace {

HC_REGISTER_SKILL({.name = "alarm",
                   .description = "alarms and reminders at a time: \"set an alarm for 7 am\", \"remind me at 5 pm to ...\"",
                   .summary = "set alarms and reminders",
                   .group = "Everyday",
                   .priority = 29,
                   .make = [](const SkillContext& c) {
                       return std::make_unique<AlarmSkill>(SystemDesktop(), c.clock, StateFileFor(c.config, "alarms.json"));
                   }});

std::optional<int> Int(const std::vector<std::string>& w, std::size_t i) {
    if (i >= w.size()) return std::nullopt;
    if (auto n = ParseNumberAt(w, i); n && n->next == i + 1 && n->value == static_cast<int>(n->value) && n->value >= 0) {
        if (w[i] == "a" || w[i] == "an") return std::nullopt;
        return static_cast<int>(n->value);
    }
    return std::nullopt;
}

bool At(const std::vector<std::string>& w, std::size_t i, std::string_view s) { return i < w.size() && w[i] == s; }

bool IsAm(std::string_view s) { return OneOf(s, {"am", "a.m", "a.m."}); }
bool IsPm(std::string_view s) { return OneOf(s, {"pm", "p.m", "p.m."}); }

bool IsUnit(std::string_view s) {
    return OneOf(s, {"minute", "minutes", "min", "mins", "hour", "hours", "second", "seconds", "hr", "hrs", "secs", "sec"});
}

std::string PersonSwap(std::string_view text) {
    std::string out;
    for (const auto& w : SplitWords(text)) {
        std::string_view r = w;
        if (w == "my") r = "your";
        else if (w == "me" || w == "i") r = "you";
        else if (w == "mine") r = "yours";
        else if (w == "myself") r = "yourself";
        if (!out.empty()) out += ' ';
        out += r;
    }
    return out;
}

std::string JoinWords(const std::vector<std::string>& w, std::size_t b, std::size_t e) {
    std::string s;
    for (std::size_t i = b; i < e && i < w.size(); ++i) s += (s.empty() ? "" : " ") + w[i];
    return s;
}

}  // namespace

std::string SpokenClock(int hour, int minute) {
    const int h12 = hour % 12 == 0 ? 12 : hour % 12;
    const std::string_view ampm = hour < 12 ? "AM" : "PM";
    if (minute == 0) return std::format("{} {}", h12, ampm);
    return std::format("{}:{:02} {}", h12, minute, ampm);
}

std::optional<ClockTime> ParseClockTime(const std::vector<std::string>& w, std::size_t from) {
    for (std::size_t i = from; i < w.size(); ++i) {
        ClockTime t;
        t.begin = i;
        std::size_t j = i;
        bool found = false;
        if (OneOf(w[i], {"noon", "midday"})) {
            t.hour = 12;
            j = i + 1;
            found = true;
        } else if (w[i] == "midnight") {
            t.hour = 0;
            j = i + 1;
            found = true;
        } else if (OneOf(w[i], {"half", "quarter"}) || (Int(w, i) && (At(w, i + 1, "past") || At(w, i + 1, "to")) &&
                                                         !(At(w, i + 1, "to") && At(w, i + 2, "the")))) {
            // "half past 5", "quarter to 6", "10 past 7", "20 to 9"
            int mins = w[i] == "half" ? 30 : w[i] == "quarter" ? 15 : *Int(w, i);
            std::size_t k = i + 1;
            if (At(w, k, "minutes")) ++k;
            const bool past = At(w, k, "past") || At(w, k, "after");
            const bool to = At(w, k, "to") || At(w, k, "before");
            auto h = Int(w, k + 1);
            if ((past || to) && h && *h >= 1 && *h <= 12 && mins < 60 && !(w[i] == "half" && to)) {
                t.hour = to ? (*h + 11) % 12 : *h % 12;
                t.minute = to ? 60 - mins : mins;
                t.ambiguous = true;
                j = k + 2;
                found = true;
            }
        } else if (auto h = Int(w, i)) {
            // "7", "7 30", "17 45", "7 o'clock", "730"
            int hour = *h, minute = 0;
            j = i + 1;
            if (hour >= 100 && hour <= 2359 && hour % 100 < 60) {  // "730", "1545"
                minute = hour % 100;
                hour /= 100;
            } else if (auto m = Int(w, j); m && *m < 60 && !IsUnit(j + 1 < w.size() ? w[j + 1] : "")) {
                minute = *m;
                ++j;
            } else if (At(w, j, "oh") || At(w, j, "o")) {  // "7 oh 5"
                if (auto m2 = Int(w, j + 1); m2 && *m2 < 10) {
                    minute = *m2;
                    j += 2;
                }
            }
            if (At(w, j, "o'clock") || At(w, j, "oclock")) ++j;
            if (hour <= 23 && !(j < w.size() && IsUnit(w[j]))) {
                t.hour = hour;
                t.minute = minute;
                t.ambiguous = hour >= 1 && hour <= 12;
                found = true;
            }
        }
        if (!found) continue;

        // AM/PM and day words.
        if (j < w.size() && (IsAm(w[j]) || IsPm(w[j]))) {
            const bool pm = IsPm(w[j]);
            if (t.hour > 12) return std::nullopt;  // "17 pm"
            t.hour = t.hour % 12 + (pm ? 12 : 0);
            t.ambiguous = false;
            ++j;
        } else if (At(w, j, "in") && At(w, j + 1, "the") &&
                   (At(w, j + 2, "morning") || At(w, j + 2, "afternoon") || At(w, j + 2, "evening"))) {
            if (At(w, j + 2, "morning")) t.hour %= 12;
            else if (t.hour < 12) t.hour += 12;
            t.ambiguous = false;
            j += 3;
        } else if (At(w, j, "tonight") || (At(w, j, "at") && At(w, j + 1, "night")) || At(w, j, "this")) {
            if (At(w, j, "this") && (At(w, j + 1, "evening") || At(w, j + 1, "afternoon"))) {
                if (t.hour < 12) t.hour += 12;
                t.ambiguous = false;
                j += 2;
            } else if (!At(w, j, "this")) {
                if (t.hour < 12 && t.hour >= 5) t.hour += 12;  // "8 tonight", but "1 at night" is 1 AM
                t.ambiguous = false;
                j += At(w, j, "tonight") ? 1 : 2;
            }
        }
        if (At(w, j, "tomorrow")) {
            t.tomorrow = true;
            ++j;
        }
        if (std::find(w.begin(), w.end(), "tomorrow") != w.end()) t.tomorrow = true;
        t.end = j;
        return t;
    }
    return std::nullopt;
}

std::chrono::system_clock::time_point NextOccurrence(const ClockTime& t, std::chrono::system_clock::time_point now,
                                                     const std::tm& local) {
    using namespace std::chrono;
    const int nowSec = local.tm_hour * 3600 + local.tm_min * 60 + local.tm_sec;
    auto until = [&](int hour) {
        int delta = hour * 3600 + t.minute * 60 - nowSec;
        if (delta <= 0) delta += 86400;
        return delta;
    };
    int delta = until(t.hour);
    if (t.ambiguous) delta = std::min(delta, until((t.hour + 12) % 24));  // whichever comes first
    if (t.tomorrow) {
        // The first occurrence after midnight; a bare "7" tomorrow means 7 AM.
        const int hour = t.ambiguous ? t.hour % 12 : t.hour;
        delta = (86400 - nowSec) + hour * 3600 + t.minute * 60;
    }
    return now + seconds{delta};
}

AlarmSkill::AlarmSkill(std::shared_ptr<Desktop> desktop, ClockSource clock, StateFile state)
    : desktop_(std::move(desktop)), clock_(std::move(clock)), state_(std::move(state)) {
    const auto saved = state_.Load();
    if (!saved.is_array()) return;
    const auto now = clock_.now();
    for (const auto& a : saved) {
        if (!a.is_object() || !a.contains("due")) continue;
        Alarm alarm{.due = std::chrono::system_clock::time_point{std::chrono::seconds{a.value("due", std::int64_t{0})}},
                    .hour = a.value("hour", 0),
                    .minute = a.value("minute", 0),
                    .reminder = a.value("reminder", "")};
        if (now - alarm.due > std::chrono::hours{12}) continue;
        alarms_.push_back(std::move(alarm));
    }
    if (!alarms_.empty()) spdlog::info("alarms: {} carried over from last time", alarms_.size());
}

void AlarmSkill::Save() const {
    if (!state_.Enabled()) return;
    nlohmann::json out = nlohmann::json::array();
    for (const auto& a : alarms_) {
        out.push_back({{"due", std::chrono::duration_cast<std::chrono::seconds>(a.due.time_since_epoch()).count()},
                       {"hour", a.hour},
                       {"minute", a.minute},
                       {"reminder", a.reminder}});
    }
    state_.Save(out);
}

std::size_t AlarmSkill::Pending() const {
    std::scoped_lock lock{mutex_};
    return alarms_.size();
}

std::optional<std::string> AlarmSkill::Handle(std::string_view request) {
    const std::string n = NormalizeRequest(request);
    const auto w = SplitWords(n);
    const bool mentionsAlarm = AnyWord(n, {"alarm", "alarms"});
    const bool mentionsReminder = AnyWord(n, {"reminder", "reminders"});

    // Listing and cancelling.
    if ((mentionsAlarm || mentionsReminder) &&
        AnyPhrase(n, {"what alarms", "what reminders", "list my", "do i have", "any alarms", "any reminders",
                      "my alarms", "my reminders", "which alarms"}) &&
        !AnyWord(n, {"cancel", "delete", "remove", "clear", "turn", "set"})) {
        std::scoped_lock lock{mutex_};
        if (alarms_.empty()) return "You have no alarms or reminders set.";
        std::string out = alarms_.size() == 1 ? "You have one: " : std::format("You have {}: ", alarms_.size());
        auto sorted = alarms_;
        std::ranges::sort(sorted, {}, &Alarm::due);
        for (std::size_t i = 0; i < sorted.size(); ++i) {
            const auto& a = sorted[i];
            if (i > 0) out += i + 1 == sorted.size() ? " and " : ", ";
            out += a.reminder.empty() ? std::format("an alarm at {}", SpokenClock(a.hour, a.minute))
                                      : std::format("{} at {}", a.reminder, SpokenClock(a.hour, a.minute));
        }
        return out + ".";
    }
    if ((mentionsAlarm || mentionsReminder) && AnyWord(n, {"cancel", "delete", "remove", "clear", "stop"}) &&
        !HasWord(n, "timer")) {
        std::scoped_lock lock{mutex_};
        const auto before = alarms_.size();
        std::erase_if(alarms_, [&](const Alarm& a) {
            return (mentionsAlarm && a.reminder.empty()) || (mentionsReminder && !a.reminder.empty());
        });
        const auto removed = before - alarms_.size();
        if (removed > 0) Save();
        if (removed == 0) return mentionsAlarm ? "You don't have any alarms set." : "You don't have any reminders set.";
        return removed == 1 ? std::string{"Okay, cancelled it."} : std::format("Okay, cancelled {} of them.", removed);
    }

    // Setting one.
    const bool alarm = mentionsAlarm || HasPhrase(n, "wake me") || HasPhrase(n, "wake me up");
    const bool remind = HasPhrase(n, "remind me");
    if (!alarm && !remind) return std::nullopt;
    if (!AnyWord(n, {"at", "for", "by"}) && !AnyPhrase(n, {"wake me"})) return std::nullopt;

    // The time comes after "at"/"for" (or "wake me up"): "remind me at 5 pm to ...", "... to call Sam at 5".
    std::optional<ClockTime> time;
    for (std::size_t i = 0; i < w.size() && !time; ++i) {
        if (OneOf(w[i], {"at", "for", "by", "up"}) || (i > 0 && w[i - 1] == "me" && w[i] == "up")) {
            auto t = ParseClockTime(w, i + 1);
            if (t && t->begin == i + 1) time = t;
        }
    }
    if (!time) return std::nullopt;  // "remind me in 10 minutes" is the timer's

    std::string reminder;
    if (remind) {
        // Everything except "remind me", the time and its "at": "to call mum".
        std::vector<std::string> rest;
        for (std::size_t i = 0; i < w.size(); ++i) {
            if (i + 1 == time->begin && OneOf(w[i], {"at", "for", "by"})) continue;
            if (i >= time->begin && i < time->end) continue;
            if (w[i] == "tomorrow") continue;
            rest.push_back(w[i]);
        }
        std::string text = JoinWords(rest, 0, rest.size());
        for (std::string_view lead : {"set a reminder to remind me ", "set a reminder ", "remind me ", "please "}) {
            if (auto at = text.find(lead); at != std::string::npos) text.erase(0, at + lead.size());
        }
        for (std::string_view lead : {"that i need to ", "that i have to ", "that ", "to ", "about "}) {
            if (text.starts_with(lead)) {
                text.erase(0, lead.size());
                break;
            }
        }
        reminder = PersonSwap(text);
    }

    const auto now = clock_.now();
    const std::tm local = clock_.local(now);
    const auto due = NextOccurrence(*time, now, local);
    const std::tm dueLocal = clock_.local(due);
    Alarm a{.due = due, .hour = dueLocal.tm_hour, .minute = dueLocal.tm_min, .reminder = reminder};
    {
        std::scoped_lock lock{mutex_};
        alarms_.push_back(a);
        Save();
    }
    const bool tomorrow = dueLocal.tm_yday != local.tm_yday;
    const std::string when = std::format("{}{}", SpokenClock(a.hour, a.minute), tomorrow ? " tomorrow" : "");
    if (reminder.empty() && remind) return std::format("Okay, I'll remind you at {}.", when);
    if (remind) return std::format("Okay, I'll remind you to {} at {}.", reminder, when);
    return std::format("Okay, alarm set for {}.", when);
}

std::vector<std::string> AlarmSkill::Poll() {
    std::vector<Alarm> due;
    {
        std::scoped_lock lock{mutex_};
        const auto now = clock_.now();
        for (auto it = alarms_.begin(); it != alarms_.end();) {
            if (it->due <= now) {
                due.push_back(*it);
                it = alarms_.erase(it);
            } else {
                ++it;
            }
        }
        if (!due.empty()) Save();
    }
    std::vector<std::string> lines;
    for (const auto& a : due) {
        const std::string time = SpokenClock(a.hour, a.minute);
        std::string line = a.reminder.empty() ? std::format("It's {}. This is your alarm.", time)
                                              : std::format("It's {}. Reminder: {}.", time, a.reminder);
        if (auto ok = desktop_->Notify(a.reminder.empty() ? "Alarm" : "Reminder",
                                       a.reminder.empty() ? std::format("It's {}.", time) : a.reminder);
            !ok) {
            spdlog::debug("notification: {}", ok.error());
        }
        lines.push_back(std::move(line));
    }
    return lines;
}

}  // namespace hc
