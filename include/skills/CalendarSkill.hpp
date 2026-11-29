#pragma once

#include "OAuth.hpp"
#include "Skill.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <ctime>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hc {

/// A calendar entry in local wall-clock time.
struct CalEvent {
    std::string title;
    std::int64_t start = 0;  // minutes since 1970-01-01 00:00, local time
    bool allDay = false;
};

/// Local civil minutes for a broken-down local time.
std::int64_t LocalMinutes(const std::tm& t);

/// Events in an iCalendar file whose start falls in [from, to) (local
/// minutes), with simple repeats (RRULE daily/weekly/monthly/yearly,
/// INTERVAL, COUNT, UNTIL, weekly BYDAY, EXDATE). UTC times are turned
/// into local ones with toLocal (minutes since the epoch, UTC -> local).
std::vector<CalEvent> ParseIcs(std::string_view ics, std::int64_t from, std::int64_t to,
                               const std::function<std::int64_t(std::int64_t utcMinutes)>& toLocal);

struct CalendarQuery {
    enum class Kind { Day, Next };
    Kind kind = Kind::Day;
    int dayOffset = 0;  // Day: 0 today, 1 tomorrow, ...
    std::string dayName;  // "today", "tomorrow", "on Friday"
};
std::optional<CalendarQuery> ParseCalendarQuery(std::string_view request, int todayWeekday);

/// "what's on today", "what's on my calendar tomorrow", "what's my next
/// meeting": Google Calendar (after hey-computer --login google) and/or any
/// calendars published as iCal links (calendar.ics-url, '|'-separated):
/// Google's secret address, Outlook's published calendar, iCloud's.
class CalendarSkill final : public ISkill {
public:
    CalendarSkill(OAuthToken google, std::vector<std::string> icsUrls, WebFn web, ClockSource clock);
    std::string_view Name() const override { return "calendar"; }
    std::optional<std::string> Handle(std::string_view request) override;

    /// "You have 2 things today: stand-up at 9 AM and gym at 6 PM."
    static std::string Describe(std::vector<CalEvent> events, std::string_view dayName);

private:
    std::expected<std::vector<CalEvent>, std::string> Events(std::int64_t from, std::int64_t to);
    std::int64_t ToLocal(std::int64_t utcMinutes) const;

    OAuthToken google_;
    std::vector<std::string> icsUrls_;
    WebFn web_;
    ClockSource clock_;
};

struct EmailSummary {
    std::string from;     // "Sam Smith"
    std::string subject;
    std::string snippet;
};

/// "do I have any new email", "read my latest email", "any emails from
/// GitHub": unread mail in the Gmail inbox (after hey-computer --login google).
class EmailSkill final : public ISkill {
public:
    EmailSkill(OAuthToken google, WebFn web) : google_(std::move(google)), web_(std::move(web)) {}
    std::string_view Name() const override { return "email"; }
    std::optional<std::string> Handle(std::string_view request) override;

    /// "Sam Smith <sam@example.com>" -> "Sam Smith"; "sam@example.com" -> "sam".
    static std::string SenderName(std::string_view from);

private:
    std::expected<nlohmann::json, std::string> Gmail(const std::string& path);
    OAuthToken google_;
    WebFn web_;
};

}  // namespace hc
