#pragma once

#include <chrono>
#include <ctime>
#include <expected>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hc {

struct Config;

/// Something the assistant answers or does itself, before (and instead of)
/// asking the LLM: the time, the weather, timers, opening things. Local
/// models such as deepseek-r1 have no tool calling, so requests are matched
/// here with plain pattern rules, Alexa style, and only what no skill claims
/// goes to the model.
class Skill {
public:
    virtual ~Skill() = default;
    [[nodiscard]] virtual std::string_view Name() const = 0;
    /// nullopt: not for this skill. Otherwise the sentence to speak.
    [[nodiscard]] virtual std::optional<std::string> Handle(std::string_view request) = 0;
    /// Things to announce now without being asked (a timer going off).
    /// Called from the listening loop, possibly on another thread.
    [[nodiscard]] virtual std::vector<std::string> Poll() { return {}; }
};

class SkillSet {
public:
    SkillSet() = default;
    SkillSet(SkillSet&&) = default;
    SkillSet& operator=(SkillSet&&) = default;

    void Add(std::unique_ptr<Skill> skill);
    /// First skill that claims the request answers it.
    [[nodiscard]] std::optional<std::string> Handle(std::string_view request);
    [[nodiscard]] std::vector<std::string> Poll();
    [[nodiscard]] std::size_t Size() const { return skills_.size(); }

private:
    std::vector<std::unique_ptr<Skill>> skills_;
};

/// Text fetcher used by skills that need the network (swapped out in tests).
using FetchFn = std::function<std::expected<std::string, std::string>(const std::string& url)>;
FetchFn DefaultFetch();

/// Wall clock plus local-time conversion (both swapped out in tests).
struct ClockSource {
    std::function<std::chrono::system_clock::time_point()> now;
    std::function<std::tm(std::chrono::system_clock::time_point)> local;
    static ClockSource System();
};

/// The built-in skills, most specific first: help, timers, time and date,
/// weather, then opening apps, folders and websites.
SkillSet MakeDefaultSkills(const Config& config, FetchFn fetch = DefaultFetch(),
                           ClockSource clock = ClockSource::System());

// ---------------------------------------------------------------------------
// Individual skills (exposed for tests)

/// "what can you do", "help".
class HelpSkill final : public Skill {
public:
    std::string_view Name() const override { return "help"; }
    std::optional<std::string> Handle(std::string_view request) override;
};

/// "what time is it", "what's the date", "what day is it".
class ClockSkill final : public Skill {
public:
    explicit ClockSkill(ClockSource clock) : clock_(std::move(clock)) {}
    std::string_view Name() const override { return "clock"; }
    std::optional<std::string> Handle(std::string_view request) override;

private:
    ClockSource clock_;
};

/// "set a timer for 5 minutes", "remind me in 10 minutes to call Sam",
/// "how much time is left", "cancel the timer".
class TimerSkill final : public Skill {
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

/// Opens allowlisted apps, folders and websites, and runs web searches
/// (see Actions.hpp).
class OpenSkill final : public Skill {
public:
    std::string_view Name() const override { return "open"; }
    std::optional<std::string> Handle(std::string_view request) override;
};

/// "5 minutes", "an hour and a half", "ninety seconds", "2 hours 10 minutes".
/// Searches the whole text for the first duration; nullopt if none.
std::optional<std::chrono::seconds> ParseDuration(std::string_view normalizedText);
/// "1 hour and 5 minutes", "30 seconds".
std::string FormatDuration(std::chrono::seconds d);

}  // namespace hc
