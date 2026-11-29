#pragma once

#include "Skill.hpp"

#include <chrono>
#include <expected>
#include <functional>
#include <thread>

namespace hc {

/// "sleep", "go to sleep", "put the computer to sleep": says so, then puts
/// the PC to sleep (not hibernate) once the reply has been spoken.
class SleepSkill final : public ISkill {
public:
    using SuspendFn = std::function<std::expected<void, std::string>()>;

    /// delay: time for the reply to be spoken before the PC sleeps.
    SleepSkill(SuspendFn suspend, std::chrono::milliseconds delay);
    ~SleepSkill() override;
    std::string_view Name() const override { return "sleep"; }
    std::optional<std::string> Handle(std::string_view request) override;

    /// Waits for a pending sleep (tests).
    void Wait();

private:
    SuspendFn suspend_;
    std::chrono::milliseconds delay_;
    std::jthread pending_;
};

/// Is this a request to put the computer to sleep?
bool IsSleepRequest(std::string_view normalizedRequest);

/// The platform's sleep: SetSuspendState on Windows, pmset / systemctl elsewhere.
std::expected<void, std::string> SuspendComputer();

}  // namespace hc
