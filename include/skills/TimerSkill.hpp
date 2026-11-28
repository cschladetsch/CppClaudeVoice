#pragma once

#include "Skill.hpp"

#include <chrono>
#include <mutex>

namespace hc {

/// "set a timer for 5 minutes", "remind me in 10 minutes to call Sam",
/// "how much time is left", "cancel the timer".
class TimerSkill final : public ISkill {
public:
    explicit TimerSkill(ClockSource clock) : clock_(std::move(clock)) {}
    std::string_view Name() const override { return "timer"; }
    std::optional<std::string> Handle(std::string_view request) override;
    std::vector<std::string> Poll() override;
    [[nodiscard]] std::size_t Pending() const;

private:
    struct Timer {
        std::chrono::system_clock::time_point due;
        std::chrono::seconds length;
        std::string reminder;  // what to remind about ("" = unspecified)
        bool isReminder = false;
    };
    ClockSource clock_;
    mutable std::mutex mutex_;
    std::vector<Timer> timers_;
};

/// "5 minutes", "an hour and a half", "ninety seconds", "2 hours 10 minutes".
/// Searches the whole text for the first duration; nullopt if none.
std::optional<std::chrono::seconds> ParseDuration(std::string_view normalizedText);
/// "1 hour and 5 minutes", "30 seconds".
std::string FormatDuration(std::chrono::seconds d);

}  // namespace hc
