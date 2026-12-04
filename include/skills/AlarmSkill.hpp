#pragma once

#include "Desktop.hpp"
#include "Skill.hpp"
#include "StateFile.hpp"

#include <chrono>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

namespace hc {

/// Alarms and reminders at a time of day (TimerSkill does "in 10 minutes"):
/// "set an alarm for 7 am", "wake me up at 6:30", "remind me at 5 pm to call
/// Mum", "remind me to take the bins out at 8 tonight", "what alarms do I
/// have", "cancel my alarms". When one is due it is spoken and shown as a
/// Windows notification.
class AlarmSkill final : public ISkill {
public:
    /// Alarms in state survive a restart; one missed while the app was off
    /// goes off when it starts, unless it's over 12 hours stale.
    AlarmSkill(std::shared_ptr<Desktop> desktop, ClockSource clock, StateFile state = {});
    std::string_view Name() const override { return "alarm"; }
    std::optional<std::string> Handle(std::string_view request) override;
    std::vector<std::string> Poll() override;
    [[nodiscard]] std::size_t Pending() const;

private:
    struct Alarm {
        std::chrono::system_clock::time_point due;
        int hour;
        int minute;
        std::string reminder;  // "" for a plain alarm
    };
    void Save() const;  // with mutex_ held

    std::shared_ptr<Desktop> desktop_;
    ClockSource clock_;
    StateFile state_;
    mutable std::mutex mutex_;
    std::vector<Alarm> alarms_;
};

/// A time of day in normalized text: "7 am", "6 30", "17 45", "half past 5",
/// "quarter to 6 pm", "noon", "midnight", "8 tonight". hour is 0..23 when
/// the meaning is clear; ambiguous says "7" could be 7 AM or 7 PM.
struct ClockTime {
    int hour = 0;
    int minute = 0;
    bool ambiguous = false;
    bool tomorrow = false;
    std::size_t begin = 0;  // word range the time was read from
    std::size_t end = 0;
};
std::optional<ClockTime> ParseClockTime(const std::vector<std::string>& words, std::size_t from = 0);

/// When a time of day next comes round, from `now` (local time `local`).
std::chrono::system_clock::time_point NextOccurrence(const ClockTime& t, std::chrono::system_clock::time_point now,
                                                     const std::tm& local);

/// "7 AM", "6:30 PM", "12 PM".
std::string SpokenClock(int hour, int minute);

}  // namespace hc
