#include "skills/CalendarSkill.hpp"

#include "Actions.hpp"
#include "Config.hpp"
#include "SpokenText.hpp"
#include "Utterance.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <format>
#include <map>
#include <set>

namespace hc {
namespace {

using nlohmann::json;
namespace chr = std::chrono;

HC_REGISTER_SKILL({.name = "calendar",
                   .description = "\"what's on today\", \"what's my next meeting\" (Google Calendar or iCal links)",
                   .summary = "read your calendar",
                   .group = "Everyday",
                   .priority = 47,
                   .make = [](const SkillContext& c) {
                       return std::make_unique<CalendarSkill>(OAuthToken{*OAuthFor(c.config, "google"), c.web},
                                                              SettingList(c.config, "calendar.ics-url"), c.web, c.clock);
                   }});

HC_REGISTER_SKILL({.name = "email",
                   .description = "\"any new email\", \"read my latest email\", \"emails from ...\" (Gmail)",
                   .summary = "check your email",
                   .group = "Everyday",
                   .priority = 48,
                   .make = [](const SkillContext& c) {
                       return std::make_unique<EmailSkill>(OAuthToken{*OAuthFor(c.config, "google"), c.web}, c.web);
                   }});

constexpr std::int64_t kDay = 1440;
constexpr std::array<std::string_view, 7> kWeekdays{"sunday", "monday", "tuesday", "wednesday", "thursday", "friday",
                                                    "saturday"};
constexpr std::array<std::string_view, 7> kWeekdaySpoken{"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday",
                                                         "Friday", "Saturday"};

std::int64_t DaysFromCivil(int y, unsigned m, unsigned d) {
    return chr::sys_days{chr::year{y} / chr::month{m} / chr::day{d}}.time_since_epoch().count();
}

chr::year_month_day CivilFromDays(std::int64_t days) { return chr::year_month_day{chr::sys_days{chr::days{days}}}; }

/// 0 = Sunday.
int WeekdayOfDays(std::int64_t days) { return static_cast<int>(chr::weekday{chr::sys_days{chr::days{days}}}.c_encoding()); }

int Num(std::string_view s) {
    int v = 0;
    std::from_chars(s.data(), s.data() + s.size(), v);
    return v;
}

std::string Unescape(std::string_view s) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            const char c = s[++i];
            out.push_back(c == 'n' || c == 'N' ? ' ' : c);
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

struct IcsTime {
    std::int64_t minutes = 0;  // local (or UTC when utc)
    bool utc = false;
    bool date = false;
    bool ok = false;
};

/// "20261129T090000Z", "20261129T090000", "20261129".
IcsTime ParseIcsTime(std::string_view v) {
    IcsTime t;
    if (v.size() < 8) return t;
    const std::int64_t days = DaysFromCivil(Num(v.substr(0, 4)), static_cast<unsigned>(Num(v.substr(4, 2))),
                                            static_cast<unsigned>(Num(v.substr(6, 2))));
    t.minutes = days * kDay;
    if (v.size() >= 13 && v[8] == 'T') {
        t.minutes += Num(v.substr(9, 2)) * 60 + Num(v.substr(11, 2));
        t.utc = v.ends_with('Z');
    } else {
        t.date = true;
    }
    t.ok = true;
    return t;
}

}  // namespace

std::int64_t LocalMinutes(const std::tm& t) {
    return DaysFromCivil(t.tm_year + 1900, static_cast<unsigned>(t.tm_mon + 1), static_cast<unsigned>(t.tm_mday)) * kDay +
           t.tm_hour * 60 + t.tm_min;
}

std::vector<CalEvent> ParseIcs(std::string_view ics, std::int64_t from, std::int64_t to,
                               const std::function<std::int64_t(std::int64_t)>& toLocal) {
    // Unfold: a line starting with a space or tab continues the one before.
    std::vector<std::string> lines;
    for (std::size_t pos = 0; pos < ics.size();) {
        auto nl = ics.find('\n', pos);
        if (nl == std::string_view::npos) nl = ics.size();
        std::string line{ics.substr(pos, nl - pos)};
        pos = nl + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty() && (line[0] == ' ' || line[0] == '\t') && !lines.empty()) lines.back() += line.substr(1);
        else lines.push_back(std::move(line));
    }
    struct Raw {
        std::string uid, summary, rrule;
        IcsTime start;
        std::vector<IcsTime> exdates;
        bool overrideOf = false;  // has RECURRENCE-ID
        IcsTime recurrenceId;
        bool cancelled = false;
    };
    std::vector<Raw> raws;
    Raw* cur = nullptr;
    for (const auto& line : lines) {
        if (line == "BEGIN:VEVENT") {
            raws.emplace_back();
            cur = &raws.back();
            continue;
        }
        if (line == "END:VEVENT") {
            cur = nullptr;
            continue;
        }
        if (!cur) continue;
        const auto colon = line.find(':');
        if (colon == std::string::npos) continue;
        const std::string head = line.substr(0, colon);
        const std::string value = line.substr(colon + 1);
        const std::string name = head.substr(0, head.find(';'));
        if (name == "SUMMARY") cur->summary = Unescape(value);
        else if (name == "UID") cur->uid = value;
        else if (name == "DTSTART") cur->start = ParseIcsTime(value);
        else if (name == "RRULE") cur->rrule = value;
        else if (name == "STATUS") cur->cancelled = value == "CANCELLED";
        else if (name == "RECURRENCE-ID") {
            cur->overrideOf = true;
            cur->recurrenceId = ParseIcsTime(value);
        } else if (name == "EXDATE") {
            for (std::size_t p = 0; p <= value.size();) {
                auto comma = value.find(',', p);
                if (comma == std::string::npos) comma = value.size();
                cur->exdates.push_back(ParseIcsTime(value.substr(p, comma - p)));
                p = comma + 1;
            }
        }
    }
    auto local = [&](const IcsTime& t) { return t.utc ? toLocal(t.minutes) : t.minutes; };
    // Occurrences replaced by an override, per UID.
    std::map<std::string, std::set<std::int64_t>> replaced;
    for (const auto& r : raws) {
        if (r.overrideOf && r.recurrenceId.ok) replaced[r.uid].insert(local(r.recurrenceId));
    }
    std::vector<CalEvent> out;
    auto emit = [&](const Raw& r, std::int64_t start) {
        if (start < from || start >= to) return;
        out.push_back(CalEvent{.title = r.summary.empty() ? "an untitled event" : r.summary, .start = start,
                               .allDay = r.start.date});
    };
    for (const auto& r : raws) {
        if (!r.start.ok || r.cancelled) continue;
        const std::int64_t s = local(r.start);
        if (r.rrule.empty() || r.overrideOf) {
            emit(r, s);
            continue;
        }
        std::map<std::string, std::string> rule;
        for (std::size_t p = 0; p <= r.rrule.size();) {
            auto semi = r.rrule.find(';', p);
            if (semi == std::string::npos) semi = r.rrule.size();
            const std::string part = r.rrule.substr(p, semi - p);
            if (const auto eq = part.find('='); eq != std::string::npos) rule[part.substr(0, eq)] = part.substr(eq + 1);
            p = semi + 1;
        }
        const std::string freq = rule["FREQ"];
        const int interval = std::max(1, rule.contains("INTERVAL") ? Num(rule["INTERVAL"]) : 1);
        const int count = rule.contains("COUNT") ? Num(rule["COUNT"]) : -1;
        std::int64_t until = std::numeric_limits<std::int64_t>::max();
        if (rule.contains("UNTIL")) {
            const IcsTime u = ParseIcsTime(rule["UNTIL"]);
            if (u.ok) until = local(u) + (u.date ? kDay - 1 : 0);
        }
        std::set<std::int64_t> skip;
        for (const auto& x : r.exdates) {
            if (x.ok) skip.insert(local(x));
        }
        if (auto it = replaced.find(r.uid); it != replaced.end()) skip.insert(it->second.begin(), it->second.end());
        std::vector<int> byday;  // 0 = Sunday
        if (rule.contains("BYDAY")) {
            static constexpr std::array<std::string_view, 7> kCodes{"SU", "MO", "TU", "WE", "TH", "FR", "SA"};
            const std::string& b = rule["BYDAY"];
            for (std::size_t p = 0; p <= b.size();) {
                auto comma = b.find(',', p);
                if (comma == std::string::npos) comma = b.size();
                const std::string code = b.substr(p, comma - p);
                for (int d = 0; d < 7; ++d) {
                    if (code.ends_with(kCodes[static_cast<std::size_t>(d)])) byday.push_back(d);
                }
                p = comma + 1;
            }
        }
        const std::int64_t timeOfDay = ((s % kDay) + kDay) % kDay;
        const std::int64_t firstDay = (s - timeOfDay) / kDay;
        const auto ymd = CivilFromDays(firstDay);
        int emitted = 0;
        auto occur = [&](std::int64_t start) -> bool {  // false: stop
            if (start > until || start >= to) return false;
            if (count >= 0 && emitted >= count) return false;
            ++emitted;
            if (!skip.contains(start)) emit(r, start);
            return true;
        };
        constexpr int kMaxSteps = 40000;
        if (freq == "DAILY") {
            for (int k = 0; k < kMaxSteps; ++k) {
                if (!occur(s + static_cast<std::int64_t>(k) * interval * kDay)) break;
            }
        } else if (freq == "WEEKLY") {
            if (byday.empty()) byday.push_back(WeekdayOfDays(firstDay));
            std::ranges::sort(byday, {}, [](int d) { return (d + 6) % 7; });  // weeks start on Monday
            const std::int64_t weekStart = firstDay - (WeekdayOfDays(firstDay) + 6) % 7;
            bool going = true;
            for (int k = 0; k < kMaxSteps && going; ++k) {
                for (int d : byday) {
                    const std::int64_t day = weekStart + static_cast<std::int64_t>(k) * interval * 7 + (d + 6) % 7;
                    if (day < firstDay) continue;
                    if (!occur(day * kDay + timeOfDay)) {
                        going = false;
                        break;
                    }
                }
            }
        } else if (freq == "MONTHLY" || freq == "YEARLY") {
            const int stepMonths = freq == "MONTHLY" ? interval : 12 * interval;
            for (int k = 0; k < kMaxSteps; ++k) {
                const auto ym = chr::year_month{ymd.year(), ymd.month()} + chr::months{static_cast<long>(k) * stepMonths};
                const chr::year_month_day d{ym.year(), ym.month(), ymd.day()};
                if (!d.ok()) continue;  // the 31st in a short month
                const std::int64_t day = chr::sys_days{d}.time_since_epoch().count();
                if (!occur(day * kDay + timeOfDay)) break;
            }
        } else {
            emit(r, s);
        }
    }
    std::ranges::sort(out, {}, &CalEvent::start);
    return out;
}

std::optional<CalendarQuery> ParseCalendarQuery(std::string_view request, int todayWeekday) {
    std::string n = NormalizeRequest(request);
    while (!n.empty() && (n.back() == '?' || n.back() == '.')) n.pop_back();
    const bool calendarWord = AnyWord(n, {"calendar", "schedule", "agenda", "diary", "meetings", "meeting",
                                          "appointments", "appointment", "events", "event"});
    const bool whatsOn = n.starts_with("what's on ") || n.starts_with("what is on ") || n.starts_with("what have i got") ||
                         n.starts_with("what've i got") || n.starts_with("what do i have") || n.starts_with("am i busy") ||
                         n.starts_with("am i free") || n.starts_with("do i have anything");
    if (!calendarWord && !whatsOn) return std::nullopt;
    if (AnyWord(n, {"tv", "television", "telly", "netflix", "cinema", "movies", "radio", "spotify", "youtube"})) {
        return std::nullopt;
    }
    CalendarQuery q;
    if (AnyPhrase(n, {"next meeting", "next event", "next appointment", "what's next", "what is next", "next thing",
                      "my next", "what's coming up", "coming up next"})) {
        q.kind = CalendarQuery::Kind::Next;
        return q;
    }
    q.dayName = "today";
    if (HasWord(n, "tomorrow")) {
        q.dayOffset = 1;
        q.dayName = "tomorrow";
    } else {
        for (int d = 0; d < 7; ++d) {
            if (HasWord(n, kWeekdays[static_cast<std::size_t>(d)])) {
                q.dayOffset = (d - todayWeekday + 7) % 7;
                q.dayName = q.dayOffset == 0 ? "today" : std::format("on {}", kWeekdaySpoken[static_cast<std::size_t>(d)]);
                if (q.dayOffset == 1) q.dayName = "tomorrow";
            }
        }
    }
    // "what's on" with no day and no calendar word is too vague ("what's on the menu").
    if (!calendarWord && q.dayOffset == 0 && !AnyWord(n, {"today", "tonight", "this"})) {
        bool named = false;
        for (auto d : kWeekdays) named = named || HasWord(n, d);
        if (!named) return std::nullopt;
    }
    return q;
}

CalendarSkill::CalendarSkill(OAuthToken google, std::vector<std::string> icsUrls, WebFn web, ClockSource clock)
    : google_(std::move(google)), icsUrls_(std::move(icsUrls)), web_(std::move(web)), clock_(std::move(clock)) {}

std::int64_t CalendarSkill::ToLocal(std::int64_t utcMinutes) const {
    return LocalMinutes(clock_.local(chr::system_clock::time_point{chr::minutes{utcMinutes}}));
}

std::expected<std::vector<CalEvent>, std::string> CalendarSkill::Events(std::int64_t from, std::int64_t to) {
    std::vector<CalEvent> all;
    std::string lastError;
    for (const auto& url : icsUrls_) {
        std::string u = url;
        if (u.starts_with("webcal://")) u = "https://" + u.substr(9);
        auto r = web_(WebRequest{.method = "GET", .url = u, .headers = {}, .body = {}});
        if (!r || r->status != 200) {
            lastError = r ? std::format("HTTP {}", r->status) : r.error();
            spdlog::warn("calendar {}: {}", u.substr(0, 40), lastError);
            continue;
        }
        auto events = ParseIcs(r->body, from, to, [this](std::int64_t m) { return ToLocal(m); });
        all.insert(all.end(), events.begin(), events.end());
    }
    if (google_.Configured()) {
        auto token = google_.Get();
        if (!token) {
            lastError = token.error();
        } else {
            const auto now = clock_.now();
            auto iso = [](chr::system_clock::time_point tp) {
                return std::format("{:%Y-%m-%dT%H:%M:%S}Z", chr::floor<chr::seconds>(tp));
            };
            const std::string url = std::format(
                "https://www.googleapis.com/calendar/v3/calendars/primary/events?singleEvents=true&orderBy=startTime"
                "&maxResults=100&timeMin={}&timeMax={}",
                UrlEncode(iso(now - chr::hours{36})), UrlEncode(iso(now + chr::days{9})));
            auto r = web_(WebRequest{.method = "GET", .url = url, .headers = {{"Authorization", "Bearer " + *token}}, .body = {}});
            if (!r || r->status != 200) {
                lastError = r ? std::format("Google Calendar HTTP {}", r->status) : r.error();
            } else if (const auto j = json::parse(r->body, nullptr, false); !j.is_discarded() && j.contains("items")) {
                for (const auto& item : j["items"]) {
                    if (item.value("status", std::string{}) == "cancelled" || !item.contains("start")) continue;
                    const auto& st = item["start"];
                    CalEvent e;
                    e.title = item.value("summary", std::string{"an untitled event"});
                    if (st.contains("dateTime")) {
                        // 2026-11-29T09:00:00+11:00 / ...Z
                        const std::string dt = st["dateTime"].get<std::string>();
                        if (dt.size() < 19) continue;
                        std::int64_t m = DaysFromCivil(Num(dt.substr(0, 4)), static_cast<unsigned>(Num(dt.substr(5, 2))),
                                                       static_cast<unsigned>(Num(dt.substr(8, 2)))) * kDay +
                                         Num(dt.substr(11, 2)) * 60 + Num(dt.substr(14, 2));
                        const auto sign = dt.find_first_of("+-", 19);
                        if (sign != std::string::npos && dt.size() >= sign + 6) {
                            const int off = Num(dt.substr(sign + 1, 2)) * 60 + Num(dt.substr(sign + 4, 2));
                            m += dt[sign] == '+' ? -off : off;  // to UTC
                        }
                        e.start = ToLocal(m);
                    } else if (st.contains("date")) {
                        const std::string d = st["date"].get<std::string>();
                        if (d.size() < 10) continue;
                        e.start = DaysFromCivil(Num(d.substr(0, 4)), static_cast<unsigned>(Num(d.substr(5, 2))),
                                                static_cast<unsigned>(Num(d.substr(8, 2)))) * kDay;
                        e.allDay = true;
                    } else {
                        continue;
                    }
                    if (e.start >= from && e.start < to) all.push_back(std::move(e));
                }
            }
        }
    }
    if (all.empty() && !lastError.empty() && (icsUrls_.size() + (google_.Configured() ? 1 : 0)) == 1) {
        return std::unexpected(lastError);
    }
    std::ranges::sort(all, {}, &CalEvent::start);
    return all;
}

std::string CalendarSkill::Describe(std::vector<CalEvent> events, std::string_view dayName) {
    std::ranges::stable_sort(events, [](const CalEvent& a, const CalEvent& b) {
        return a.allDay != b.allDay ? a.allDay : a.start < b.start;
    });
    if (events.empty()) return std::format("Nothing on your calendar {}.", dayName);
    std::vector<std::string> parts;
    for (const auto& e : events) {
        if (e.allDay) {
            parts.push_back(std::format("{}, all day", e.title));
        } else {
            const auto tod = ((e.start % kDay) + kDay) % kDay;
            parts.push_back(std::format("{} at {}", e.title, SpokenClockTime(static_cast<int>(tod / 60), static_cast<int>(tod % 60))));
        }
    }
    std::string when{dayName};
    if (!when.empty()) when[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(when[0])));
    if (events.size() == 1) return std::format("{} you have {}.", when, parts[0]);
    if (events.size() > 8) {
        const std::size_t total = parts.size();
        parts.resize(8);
        return std::format("You have {} things {}. The first are {}.", total, dayName, JoinAnd(parts));
    }
    return std::format("You have {} things {}: {}.", events.size(), dayName, JoinAnd(parts));
}

std::optional<std::string> CalendarSkill::Handle(std::string_view request) {
    const std::tm nowTm = clock_.local(clock_.now());
    const auto q = ParseCalendarQuery(request, nowTm.tm_wday);
    if (!q) return std::nullopt;
    if (icsUrls_.empty() && !google_.Configured()) {
        return "Your calendar isn't set up. Add a calendar link under calendar in hey-computer.json, or run "
               "hey-computer --login google.";
    }
    const std::int64_t now = LocalMinutes(nowTm);
    const std::int64_t today = now - now % kDay;
    if (q->kind == CalendarQuery::Kind::Next) {
        auto events = Events(now, today + 8 * kDay);
        if (!events) return "Sorry, I couldn't read your calendar.";
        for (const auto& e : *events) {
            if (e.allDay) continue;
            const std::int64_t day = (e.start - today) / kDay;
            const auto tod = e.start % kDay;
            const std::string at = SpokenClockTime(static_cast<int>(tod / 60), static_cast<int>(tod % 60));
            const std::string when = day == 0   ? "today"
                                     : day == 1 ? "tomorrow"
                                                : std::format("on {}", kWeekdaySpoken[static_cast<std::size_t>(
                                                                           WeekdayOfDays(e.start / kDay))]);
            return std::format("Your next event is {}, {} at {}.", e.title, when, at);
        }
        return "Nothing coming up on your calendar this week.";
    }
    const std::int64_t from = today + q->dayOffset * kDay;
    // Today: only what's still to come.
    auto events = Events(q->dayOffset == 0 ? from : from, from + kDay);
    if (!events) return "Sorry, I couldn't read your calendar.";
    if (q->dayOffset == 0) {
        std::erase_if(*events, [&](const CalEvent& e) { return !e.allDay && e.start < now - 30; });
        if (events->empty()) return "Nothing else on your calendar today.";
    }
    return Describe(std::move(*events), q->dayName);
}

// --- email ------------------------------------------------------------------

std::string EmailSkill::SenderName(std::string_view from) {
    std::string f{from};
    if (const auto lt = f.find('<'); lt != std::string::npos && lt > 0) {
        f.resize(lt);
    } else if (const auto at = f.find('@'); at != std::string::npos) {
        f = f.substr(f.find('<') == std::string::npos ? 0 : f.find('<') + 1);
        f.resize(f.find('@'));
    }
    std::erase(f, '"');
    while (!f.empty() && f.back() == ' ') f.pop_back();
    while (!f.empty() && f.front() == ' ') f.erase(0, 1);
    return f;
}

std::expected<json, std::string> EmailSkill::Gmail(const std::string& path) {
    auto token = google_.Get();
    if (!token) return std::unexpected(token.error());
    auto r = web_(WebRequest{.method = "GET", .url = "https://gmail.googleapis.com/gmail/v1/users/me/" + path,
                             .headers = {{"Authorization", "Bearer " + *token}}, .body = {}});
    if (!r) return std::unexpected(r.error());
    if (r->status != 200) return std::unexpected(std::format("Gmail HTTP {}", r->status));
    auto j = json::parse(r->body, nullptr, false);
    if (j.is_discarded()) return std::unexpected("Gmail: bad JSON");
    return j;
}

std::optional<std::string> EmailSkill::Handle(std::string_view request) {
    std::string n = NormalizeRequest(request);
    while (!n.empty() && (n.back() == '?' || n.back() == '.')) n.pop_back();
    if (!AnyWord(n, {"email", "emails", "e-mail", "e-mails", "mail", "inbox", "gmail", "messages"})) return std::nullopt;
    if (AnyWord(n, {"send", "write", "reply", "compose", "draft", "forward", "delete", "what's", "what"}) &&
        !AnyPhrase(n, {"what's in my inbox", "what is in my inbox", "what's new in my inbox", "what emails",
                       "what new emails"})) {
        return std::nullopt;  // the assistant doesn't send mail; questions about email go to the LLM
    }
    if (HasWord(n, "messages") && !AnyWord(n, {"email", "emails", "inbox", "gmail"})) return std::nullopt;
    const bool check = AnyWord(n, {"any", "have", "check", "read", "new", "unread", "latest", "last", "recent", "inbox",
                                   "got", "from", "what's", "what"});
    if (!check) return std::nullopt;
    if (!google_.Configured()) {
        return "Email isn't set up. Add Google app keys to hey-computer.json and run hey-computer --login google.";
    }
    const bool latest = AnyPhrase(n, {"latest email", "last email", "most recent email", "newest email", "latest mail",
                                      "last mail"});
    std::string sender;
    if (const auto from = n.find(" from "); from != std::string::npos) sender = n.substr(from + 6);
    std::string q = latest ? "in:inbox" : "in:inbox is:unread";
    if (!sender.empty()) q = std::format("in:inbox newer_than:14d from:({})", sender);
    auto list = Gmail(std::format("messages?maxResults={}&q={}", latest ? 1 : 5, UrlEncode(q)));
    if (!list) {
        spdlog::warn("email: {}", list.error());
        return "Sorry, I couldn't check your email.";
    }
    const int estimate = list->value("resultSizeEstimate", 0);
    std::vector<EmailSummary> mails;
    if (list->contains("messages")) {
        for (const auto& m : (*list)["messages"]) {
            auto msg = Gmail(std::format("messages/{}?format=metadata&metadataHeaders=From&metadataHeaders=Subject",
                                         m.value("id", std::string{})));
            if (!msg) continue;
            EmailSummary s;
            s.snippet = DecodeEntities(msg->value("snippet", std::string{}));
            if (msg->contains("payload") && (*msg)["payload"].contains("headers")) {
                for (const auto& h : (*msg)["payload"]["headers"]) {
                    const std::string name = h.value("name", std::string{});
                    if (name == "From") s.from = SenderName(h.value("value", std::string{}));
                    else if (name == "Subject") s.subject = h.value("value", std::string{});
                }
            }
            mails.push_back(std::move(s));
        }
    }
    if (mails.empty()) {
        if (!sender.empty()) return std::format("No recent email from {}.", sender);
        return latest ? "Your inbox is empty." : "No new email.";
    }
    if (latest) {
        const auto& m = mails.front();
        std::string out = std::format("Your latest email is from {}, about {}.", m.from, m.subject.empty() ? "nothing in particular" : m.subject);
        if (!m.snippet.empty()) out += " It starts: " + m.snippet;
        return out;
    }
    std::string out;
    if (!sender.empty()) {
        out = mails.size() == 1 ? std::format("One recent email from {}.", sender)
                                : std::format("{} recent emails from {}.", mails.size(), sender);
    } else {
        const int total = std::max(estimate, static_cast<int>(mails.size()));
        out = total == 1 ? "You have one new email." : std::format("You have {} new emails.", total);
    }
    for (const auto& m : mails) {
        out += std::format(" From {}: {}.", m.from.empty() ? "someone" : m.from, m.subject.empty() ? "no subject" : m.subject);
    }
    return out;
}

}  // namespace hc
